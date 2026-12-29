/**
 * Introduces two computers that share a one-time code. The host leaves a sealed invitation, the
 * visitor a sealed reply, and then they connect to each other directly.
 *
 * Nobody sends the code here. The name of a room and the keys of the messages both come from it
 * through Argon2id in src/code.blood, so this can neither read a message nor write a valid one.
 */
import { DurableObject, env, exports } from "cloudflare:workers";

/**
 * The one Durable Object that keeps every room, so that the bill does not grow with the number of
 * codes. A code in use asks about once a second, and an object answers hundreds of times as many.
 */
const OBJECT = "rooms";
/** What every request starts with: the room, and then who asks. */
const ROOM = 32;
const TOKEN = 32;
const MESSAGE = 512;
/** Invitations last five minutes. Leave some room for clocks and a connection in progress. */
const LIFETIME_MS = 330_000;
/** Far more than one object can serve. Together they take a small part of its memory. */
const ROOMS = 10_000;

const VERBS = ["open", "join", "reply", "poll", "close"] as const;
type Verb = (typeof VERBS)[number];

interface Answer {
	status: number;
	body?: ArrayBuffer | undefined;
}

interface Room {
	ends: number;
	host: string;
	invite: ArrayBuffer;
	visitor?: string;
	reply?: ArrayBuffer;
}

/**
 * Keeps rooms in memory only. Never use `ctx.storage` here: Cloudflare can restore what was in it for
 * 30 days, even after it was deleted. If the object restarts, the host opens its room again.
 */
export class Rooms extends DurableObject {
	/** All last equally long, so the first one always ends first. */
	private readonly rooms = new Map<string, Room>();

	/** What `token` wants in room `id`. Repeating a request whose answer got lost has the same result. */
	ask(id: string, verb: Verb, token: string, message: ArrayBuffer): Answer {
		const now = Date.now();
		for (const [old, { ends }] of this.rooms) {
			if (ends > now) {
				break;
			}
			this.rooms.delete(old);
		}
		const room = this.rooms.get(id);
		if (verb === "open") {
			if (room) {
				return { status: room.host === token ? 200 : 409 };
			}
			if (this.rooms.size >= ROOMS) {
				return { status: 503 };
			}
			this.rooms.set(id, { ends: now + LIFETIME_MS, host: token, invite: message });
			return { status: 200 };
		}
		if (!room) {
			return { status: 404 };
		}
		if (verb === "join" || verb === "reply") {
			// The first visitor to reply has the code. It works only once.
			if (room.visitor !== undefined && room.visitor !== token) {
				return { status: 409 };
			}
			if (verb === "join") {
				return { status: 200, body: room.invite };
			}
			if (room.visitor === undefined) {
				room.visitor = token;
				room.reply = message;
			}
			return { status: 200 };
		}
		if (token !== room.host && token !== room.visitor) {
			return { status: 403 };
		}
		if (verb === "close") {
			this.rooms.delete(id);
			return { status: 200 };
		}
		return { status: 200, body: token === room.host ? room.reply : undefined };
	}
}

/** The whole body, or nothing if there is none or it has more than `max` bytes. */
async function read(request: Request, max: number): Promise<Uint8Array | undefined> {
	const reader = request.body?.getReader({ mode: "byob" });
	const got = await reader?.readAtLeast(max + 1, new Uint8Array(max + 1));
	return got?.value && got.value.length <= max ? got.value : undefined;
}

export default {
	async fetch(request): Promise<Response> {
		// The room is not in here, because addresses end up in logs, next to who asked.
		const { pathname } = new URL(request.url);
		const verb = VERBS.find((v) => pathname === `/v1/${v}`);
		if (!verb) {
			return new Response(null, { status: 400 });
		}
		if (request.method !== "POST") {
			return new Response(null, { status: 405 });
		}
		const { success } = await env.LIMIT.limit({
			key: request.headers.get("CF-Connecting-IP") ?? "",
		});
		if (!success) {
			return new Response(null, { status: 429 });
		}
		const body = await read(request, ROOM + TOKEN + MESSAGE);
		if (!body || body.length < ROOM + TOKEN) {
			return new Response(null, { status: 400 });
		}
		const hasMessage = body.length > ROOM + TOKEN;
		if (hasMessage !== (verb === "open" || verb === "reply")) {
			return new Response(null, { status: 400 });
		}
		const answer = await exports.Rooms.getByName(OBJECT).ask(
			body.slice(0, ROOM).toHex(),
			verb,
			body.slice(ROOM, ROOM + TOKEN).toHex(),
			body.slice(ROOM + TOKEN).buffer,
		);
		return new Response(answer.body ?? null, {
			status: answer.status,
			headers: { "Cache-Control": "no-store" },
		});
	},
} satisfies ExportedHandler;
