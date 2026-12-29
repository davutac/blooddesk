/**
 * Introduces two computers that share a one-time code. The host leaves a sealed invitation, the
 * visitor a sealed reply, and then they connect to each other directly.
 *
 * Nobody sends the code here. The name of a room and the keys of the messages both come from it
 * through Argon2id in src/code.blood, so this can neither read a message nor write a valid one.
 */
import { DurableObject, env, exports } from "cloudflare:workers";

import type { Origin } from "./address.ts";
import { originOf } from "./address.ts";

/**
 * The one Durable Object that keeps every room, so that the bill does not grow with the number of
 * codes, and limits count the whole world. A code in use asks about once a second, and an object
 * answers hundreds of times as many.
 */
const OBJECT = "rooms";
/** What every request starts with: the room, and then who asks. */
const ROOM = 32;
const TOKEN = 32;
const MESSAGE = 512;
/** Invitations last five minutes. Leave some room for clocks and a connection in progress. */
const LIFETIME_MS = 330_000;
/** A host looks every two seconds. One that has not for this long is gone. */
const SILENCE_MS = 60_000;
/** Together they take a small part of the object's memory. */
const ROOMS = 20_000;
/** Nobody can take all of them. Several people may share an address, or live in one network. */
const ROOMS_PER_SOURCE = 20;
const ROOMS_PER_NETWORK = 200;
/**
 * What those outside of a room may ask per minute. A visit takes about four, with both sides at one
 * address. For someone who guesses it is hopeless: there are a trillion codes, for five minutes each.
 */
const STRANGE_PER_SOURCE = 60;
const STRANGE_PER_NETWORK = 600;
const MINUTE_MS = 60_000;

const VERBS = ["open", "join", "reply", "poll", "close"] as const;
type Verb = (typeof VERBS)[number];

interface Answer {
	status: number;
	body?: ArrayBuffer | undefined;
}

interface Question {
	verb: Verb;
	room: string;
	token: Uint8Array;
	message: ArrayBuffer;
	origin: Origin;
}

interface Room {
	ends: number;
	/** When the host asked last. */
	seen: number;
	origin: Origin;
	host: Uint8Array;
	invite: ArrayBuffer;
	visitor?: Uint8Array;
	reply?: ArrayBuffer;
}

/** Takes as long for a token that is almost right as for any other. */
function same(a: Uint8Array | undefined, b: Uint8Array): boolean {
	return a !== undefined && crypto.subtle.timingSafeEqual(a, b);
}

/**
 * Keeps rooms in memory only. Never use `ctx.storage` here: Cloudflare can restore what was in it for
 * 30 days, even after it was deleted. If the object restarts, a host that still waits for a reply opens
 * its room again.
 */
export class Rooms extends DurableObject {
	private readonly rooms = new Map<string, Room>();
	/** How much strangers have asked in this minute, by source and by network. */
	private readonly strange = new Map<string, number>();
	private minute = 0;

	/** Repeating a request whose answer got lost has the same result. */
	ask({ verb, room: id, token, message, origin }: Question): Answer {
		const now = Date.now();
		this.sweep(now);
		const room = this.rooms.get(id);
		const isHost = same(room?.host, token);
		const isVisitor = same(room?.visitor, token);
		// Whoever is in a room proves it with a token. All others may be guessing, and once they are too
		// fast, they do not even hear whether they were right.
		if (!isHost && !isVisitor && !this.allows(origin, now)) {
			return { status: 429 };
		}
		if (verb === "open") {
			if (room) {
				return { status: isHost ? 200 : 409 };
			}
			if (!this.hasSpace(origin)) {
				return { status: 503 };
			}
			this.rooms.set(id, {
				ends: now + LIFETIME_MS,
				seen: now,
				origin,
				host: token,
				invite: message,
			});
			return { status: 200 };
		}
		if (!room) {
			return { status: 404 };
		}
		if (verb === "join" || verb === "reply") {
			// The first visitor to reply has the code. It works only once.
			if (room.visitor && !isVisitor) {
				return { status: 409 };
			}
			if (verb === "join") {
				return { status: 200, body: room.invite };
			}
			room.visitor ??= token;
			room.reply ??= message;
			return { status: 200 };
		}
		// As if there were no room. After a restart, this is how a visitor hears that the reply is lost.
		if (!isHost && !isVisitor) {
			return { status: 404 };
		}
		if (verb === "close") {
			this.rooms.delete(id);
			return { status: 200 };
		}
		if (!isHost) {
			return { status: 200 };
		}
		room.seen = now;
		return { status: 200, body: room.reply };
	}

	/** Forgets the rooms whose time is over or whose host is gone. */
	private sweep(now: number): void {
		for (const [id, { ends, seen }] of this.rooms) {
			if (ends <= now || seen + SILENCE_MS <= now) {
				this.rooms.delete(id);
			}
		}
	}

	private hasSpace({ source, network }: Origin): boolean {
		const origins = Array.from(this.rooms.values(), ({ origin }) => origin);
		return (
			origins.length < ROOMS &&
			origins.filter((other) => other.source === source).length < ROOMS_PER_SOURCE &&
			origins.filter((other) => other.network === network).length < ROOMS_PER_NETWORK
		);
	}

	/** Counts a question of a stranger, and answers whether that was not too many. */
	private allows({ source, network }: Origin, now: number): boolean {
		const minute = Math.floor(now / MINUTE_MS);
		if (minute !== this.minute) {
			this.minute = minute;
			this.strange.clear();
		}
		const isWithin = (limit: number, key: string): boolean => {
			const count = (this.strange.get(key) ?? 0) + 1;
			this.strange.set(key, count);
			return count <= limit;
		};
		// One that is over its own limit does not use up that of its neighbours.
		return (
			isWithin(STRANGE_PER_SOURCE, `source ${source}`) &&
			isWithin(STRANGE_PER_NETWORK, `network ${network}`)
		);
	}
}

/** The whole body, or nothing if there is none or it has more than `max` bytes. */
async function read(request: Request, max: number): Promise<Uint8Array | undefined> {
	const reader = request.body?.getReader({ mode: "byob" });
	const got = await reader?.readAtLeast(max + 1, new Uint8Array(max + 1));
	return got?.value && got.value.length <= max ? got.value : undefined;
}

async function answer(request: Request): Promise<Answer> {
	// The room is not in here, because addresses end up in logs, next to who asked.
	const { protocol, hostname, pathname } = new URL(request.url);
	const verb = VERBS.find((v) => pathname === `/v1/${v}`);
	if (!verb) {
		return { status: 400 };
	}
	if (request.method !== "POST") {
		return { status: 405 };
	}
	// Only over HTTPS, except for trying it out on this computer.
	if (protocol !== "https:" && hostname !== "localhost") {
		return { status: 403 };
	}
	// A web page cannot send this type without asking first, and gets no for an answer. So nobody can
	// have the browsers of others do it.
	if (request.headers.get("Content-Type") !== "application/octet-stream") {
		return { status: 415 };
	}
	const origin = originOf(request.headers.get("CF-Connecting-IP") ?? "");
	// These are quick but rough, and every location of Cloudflare counts for itself. They keep floods
	// away from the object, which has the exact limits. One after the other, so that a source that is
	// over its own limit does not use up that of its neighbours.
	if (
		!(await env.SOURCE_LIMIT.limit({ key: origin.source })).success ||
		!(await env.NETWORK_LIMIT.limit({ key: origin.network })).success
	) {
		return { status: 429 };
	}
	const body = await read(request, ROOM + TOKEN + MESSAGE);
	if (!body || body.length < ROOM + TOKEN) {
		return { status: 400 };
	}
	const hasMessage = body.length > ROOM + TOKEN;
	if (hasMessage !== (verb === "open" || verb === "reply")) {
		return { status: 400 };
	}
	return await exports.Rooms.getByName(OBJECT).ask({
		verb,
		room: body.slice(0, ROOM).toHex(),
		token: body.slice(ROOM, ROOM + TOKEN),
		message: body.slice(ROOM + TOKEN).buffer,
		origin,
	});
}

export default {
	async fetch(request): Promise<Response> {
		// The object may be restarting, or have too much to do.
		const { status, body } = await answer(request).catch((): Answer => ({ status: 503 }));
		return new Response(body ?? null, {
			status,
			headers: {
				"Cache-Control": "no-store",
				"Content-Type": "application/octet-stream",
				"Strict-Transport-Security": "max-age=31536000",
				"X-Content-Type-Options": "nosniff",
			},
		});
	},
} satisfies ExportedHandler;
