/**
 * Carries a visit between two computers that cannot reach each other directly. Both name the same secret,
 * which only they can work out, and from then on each gets what the other one sends. All of that is
 * encrypted from one computer to the other.
 *
 * Either sends JOIN, the secret, a cookie and a proof that it knows the owner's key. A cookie that is not
 * right is answered with one that is, so nobody can have packets sent to an address that is not theirs. The
 * proof covers the cookie, so whoever sees it cannot use it from anywhere else. No answer is longer than its
 * question.
 */
import { createHmac, randomBytes, timingSafeEqual } from "node:crypto";

import { originOf } from "../src/address.ts";

export const JOIN = Buffer.from("bd relay");
const SECRET = 32;
const COOKIE = 16;
const PROOF = 32;
const QUESTION = JOIN.length + SECRET + COOKIE + PROOF;
const MINUTE_MS = 60_000;
/** What `bd.relay` knows as the last byte of an answer. */
export const REFUSED = 0;
export const JOINED = 1;
export const WRONG_KEY = 2;

/** Anyone who sees a proof can try keys on it, so a short one is no use. The app takes the same ones. */
const KEY = /^[!-~]{16,128}$/u;

export function isKey(text: string): boolean {
	return KEY.test(text);
}

/** What shows that whoever sent `question`, which is all that comes before it, knows `key`. */
export function prove(key: string, question: Buffer): Buffer {
	return createHmac("sha256", key).update(question).digest();
}

/** Both computers say something every few seconds, before a visit and during it. */
const SILENCE_MS = 30_000;
/** After this long without a word, someone else may take the place. */
const STALE_MS = 10_000;
/** Computers, each of them on one side of a visit. Several people may share an address. */
const ENDS = 1000;
const ENDS_PER_SOURCE = 10;
const ENDS_PER_NETWORK = 100;
/** With a cap, how much of a second may come at once: a picture is many packets. */
const BURST_MS = 250;
/** Room for one packet, however low the cap. */
const PACKET = 2048;
/** What IP and UDP add to each, so that empty ones are not free. */
const OVERHEAD = 28;
/** One Mbit/s, in bytes per millisecond. */
const MBIT = 125;

interface End {
	address: string;
	port: number;
	secret: string;
	seen: number;
	other?: End | undefined;
}

export interface Packet {
	data: Buffer;
	address: string;
	port: number;
}

export class Relay {
	private readonly ends = new Map<string, End>();
	/** The one or two that have named a secret. */
	private readonly visits = new Map<string, Array<End>>();
	private readonly key: string;
	private readonly cookies = randomBytes(32);
	/** In bytes per millisecond. */
	private readonly cap: number;
	private readonly burst: number;
	private budget: number;
	private filled = Date.now();

	/** Only for those who know `key`. Together they get `mbit` megabits a second, or as much as there is. */
	constructor(key: string, mbit = Infinity) {
		this.key = key;
		this.cap = mbit * MBIT;
		this.burst = Math.max(this.cap * BURST_MS, PACKET);
		this.budget = this.burst;
	}

	/** What to send because of `data`, if anything. */
	take(data: Buffer, address: string, port: number): Packet | undefined {
		const now = Date.now();
		if (data.length === QUESTION && data.subarray(0, JOIN.length).equals(JOIN)) {
			return { data: this.join(data, address, port, now), address, port };
		}
		const end = this.ends.get(`${address}:${port}`);
		if (!end) {
			return undefined;
		}
		end.seen = now;
		if (!end.other || !this.affords(data.length + OVERHEAD, now)) {
			return undefined;
		}
		return { data, address: end.other.address, port: end.other.port };
	}

	/** Forgets those who have left. */
	sweep(): void {
		const now = Date.now();
		for (const end of this.ends.values()) {
			if (end.seen + SILENCE_MS <= now) {
				this.remove(end);
			}
		}
	}

	private join(data: Buffer, address: string, port: number, now: number): Buffer {
		const cookie = data.subarray(JOIN.length + SECRET, -PROOF);
		const minute = Math.floor(now / MINUTE_MS);
		const cookies = [minute, minute - 1].map((m) => this.cookieFor(m, address, port));
		if (!cookies.some((right) => timingSafeEqual(right, cookie))) {
			return Buffer.concat([JOIN, ...cookies.slice(0, 1)]);
		}
		const proof = prove(this.key, data.subarray(0, -PROOF));
		if (!timingSafeEqual(proof, data.subarray(-PROOF))) {
			return Buffer.concat([JOIN, Buffer.of(WRONG_KEY)]);
		}
		const secret = data.toString("hex", JOIN.length, JOIN.length + SECRET);
		const isIn = this.admit(secret, address, port, now);
		return Buffer.concat([JOIN, Buffer.of(isIn ? JOINED : REFUSED)]);
	}

	private cookieFor(minute: number, address: string, port: number): Buffer {
		const mac = createHmac("sha256", this.cookies).update(`${minute} ${address}:${port}`);
		return mac.digest().subarray(0, COOKIE);
	}

	private admit(secret: string, address: string, port: number, now: number): boolean {
		const known = this.ends.get(`${address}:${port}`);
		if (known?.secret === secret) {
			known.seen = now;
			return true;
		}
		const isStale = (end: End): boolean => end.seen + STALE_MS <= now;
		// A host that is being visited through here cannot be in a second visit: nobody could tell the
		// packets apart. The first one goes on undisturbed.
		if (known?.other && !isStale(known) && !isStale(known.other)) {
			return false;
		}
		const present = this.visits.get(secret) ?? [];
		// Their router may have given them another port.
		const gone = present.length === 2 ? present.find(isStale) : undefined;
		if (present.length === 2 && !gone) {
			return false;
		}
		if (!this.hasSpace(address)) {
			return false;
		}
		for (const end of [known, gone]) {
			if (end) {
				this.remove(end);
			}
		}
		const end: End = { address, port, secret, seen: now };
		const [other] = this.visits.get(secret) ?? [];
		if (other) {
			end.other = other;
			other.other = end;
		}
		this.visits.set(secret, other ? [other, end] : [end]);
		this.ends.set(`${address}:${port}`, end);
		return true;
	}

	private remove(end: End): void {
		this.ends.delete(`${end.address}:${end.port}`);
		if (end.other) {
			end.other.other = undefined;
			this.visits.set(end.secret, [end.other]);
		} else {
			this.visits.delete(end.secret);
		}
	}

	private hasSpace(address: string): boolean {
		const { source, network } = originOf(address);
		const origins = Array.from(this.ends.values(), (end) => originOf(end.address));
		return (
			origins.length < ENDS &&
			origins.filter((other) => other.source === source).length < ENDS_PER_SOURCE &&
			origins.filter((other) => other.network === network).length < ENDS_PER_NETWORK
		);
	}

	/** BloodDesk notices what gets lost here, and sends less. */
	private affords(bytes: number, now: number): boolean {
		if (this.cap === Infinity) {
			return true;
		}
		const gained = Math.max(0, now - this.filled) * this.cap;
		this.budget = Math.min(this.budget + gained, this.burst);
		this.filled = now;
		if (this.budget < bytes) {
			return false;
		}
		this.budget -= bytes;
		return true;
	}
}
