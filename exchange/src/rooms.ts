/**
 * The rooms where two computers that share a one-time code leave a message for each other, and the limits
 * for everyone who asks. src/index.ts keeps them at Cloudflare, server/ on any other computer.
 */
import type { Origin } from "./address.ts";

/** Invitations last five minutes. Leave some room for clocks and a connection in progress. */
const LIFETIME_MS = 330_000;
/** A host looks every two seconds. One that has not for this long is gone. */
const SILENCE_MS = 60_000;
/** Together they take a small part of the memory. */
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
/** How many sources and networks to count in a minute, which takes about 50 MB. */
const COUNTED = 500_000;
/** Going through all rooms takes a while, so not for every question. */
const SWEEP_MS = 1000;

export const VERBS = ["open", "join", "reply", "poll", "close"] as const;
export type Verb = (typeof VERBS)[number];

export interface Answer {
	status: number;
	body?: ArrayBuffer | undefined;
}

export interface Question {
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

/** Counts in memory who has asked how often in this minute. */
export class Counter {
	private readonly counts = new Map<string, number>();
	private readonly perSource: number;
	private readonly perNetwork: number;
	private minute = 0;

	constructor(perSource: number, perNetwork: number) {
		this.perSource = perSource;
		this.perNetwork = perNetwork;
	}

	/** Counts one more, and answers whether that was not too many. */
	allows({ source, network }: Origin): boolean {
		this.sweep();
		// A network may have more sources than there is memory for, so one that is over its limit adds no
		// more. In a flood from everywhere, those who were here before it go on.
		const isFull = this.counts.size >= COUNTED && !this.counts.has(`source ${source}`);
		if (isFull || (this.counts.get(`network ${network}`) ?? 0) >= this.perNetwork) {
			return false;
		}
		const isWithin = (limit: number, key: string): boolean => {
			const count = (this.counts.get(key) ?? 0) + 1;
			this.counts.set(key, count);
			return count <= limit;
		};
		// One that is over its own limit does not use up that of its neighbours.
		return (
			isWithin(this.perSource, `source ${source}`) &&
			isWithin(this.perNetwork, `network ${network}`)
		);
	}

	/** Forgets who asked in a minute that is over. */
	sweep(): void {
		const minute = Math.floor(Date.now() / MINUTE_MS);
		if (minute !== this.minute) {
			this.minute = minute;
			this.counts.clear();
		}
	}
}

/** A number of places, of which no source and no network can take all. */
export class Places {
	private readonly taken = new Map<string, number>();
	private readonly limits: Record<"all" | "source" | "network", number>;

	constructor(all: number, source: number, network: number) {
		this.limits = { all, source, network };
	}

	/** Takes one, if there is one left. */
	take(origin: Origin): boolean {
		const wanted = this.of(origin);
		if (wanted.some(([key, limit]) => (this.taken.get(key) ?? 0) >= limit)) {
			return false;
		}
		for (const [key] of wanted) {
			this.taken.set(key, (this.taken.get(key) ?? 0) + 1);
		}
		return true;
	}

	/** Gives back one that was taken. */
	leave(origin: Origin): void {
		for (const [key] of this.of(origin)) {
			const left = (this.taken.get(key) ?? 0) - 1;
			if (left > 0) {
				this.taken.set(key, left);
			} else {
				this.taken.delete(key);
			}
		}
	}

	private of({ source, network }: Origin): Array<[string, number]> {
		return [
			["all", this.limits.all],
			[`source ${source}`, this.limits.source],
			[`network ${network}`, this.limits.network],
		];
	}
}

/** Keeps rooms in memory only. After a restart, a host that still waits for a reply opens its room again. */
export class RoomList {
	private readonly rooms = new Map<string, Room>();
	private readonly places = new Places(ROOMS, ROOMS_PER_SOURCE, ROOMS_PER_NETWORK);
	private swept = 0;
	private readonly strangers = new Counter(STRANGE_PER_SOURCE, STRANGE_PER_NETWORK);
	private readonly isEqual: (a: Uint8Array, b: Uint8Array) => boolean;

	/** `isEqual` has to take as long for a token that is almost right as for any other. */
	constructor(isEqual: (a: Uint8Array, b: Uint8Array) => boolean) {
		this.isEqual = isEqual;
	}

	/** Repeating a request whose answer got lost has the same result. */
	ask({ verb, room: id, token, message, origin }: Question): Answer {
		const now = Date.now();
		if (Math.abs(now - this.swept) >= SWEEP_MS) {
			this.sweep();
		}
		this.removeIfOver(id, now);
		const room = this.rooms.get(id);
		const isHost = this.isOf(room?.host, token);
		const isVisitor = this.isOf(room?.visitor, token);
		// Whoever is in a room proves it with a token. All others may be guessing, and once they are too
		// fast, they do not even hear whether they were right.
		if (!isHost && !isVisitor && !this.strangers.allows(origin)) {
			return { status: 429 };
		}
		if (verb === "open") {
			if (room) {
				return { status: isHost ? 200 : 409 };
			}
			if (!this.places.take(origin)) {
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
			this.remove(id);
			return { status: 200 };
		}
		if (!isHost) {
			return { status: 200 };
		}
		room.seen = now;
		return { status: 200, body: room.reply };
	}

	/** Forgets the rooms whose time is over or whose host is gone. */
	sweep(): void {
		this.swept = Date.now();
		this.strangers.sweep();
		for (const id of this.rooms.keys()) {
			this.removeIfOver(id, this.swept);
		}
	}

	private removeIfOver(id: string, now: number): void {
		const room = this.rooms.get(id);
		if (room && (room.ends <= now || room.seen + SILENCE_MS <= now)) {
			this.remove(id);
		}
	}

	private remove(id: string): void {
		const room = this.rooms.get(id);
		if (room) {
			this.rooms.delete(id);
			this.places.leave(room.origin);
		}
	}

	private isOf(owner: Uint8Array | undefined, token: Uint8Array): boolean {
		return owner !== undefined && this.isEqual(owner, token);
	}
}
