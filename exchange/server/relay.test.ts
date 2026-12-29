import { createSocket } from "node:dgram";
import type { Socket } from "node:dgram";
import { once } from "node:events";
import { afterEach, beforeEach, expect, it, vi } from "vite-plus/test";

import { isKey, prove } from "./key.ts";
import { JOIN, JOINED, REFUSED, Relay, WRONG_KEY } from "./relay.ts";
import { carry, serve } from "./server.ts";

const HOST = { address: "192.0.2.1", port: 40_000 };
const ANN = { address: "198.51.100.7", port: 50_000 };
const EVE = { address: "203.0.113.9", port: 60_000 };
const PICTURE = Buffer.alloc(1200, 7);
const KEY = "the key of the owner";
const NO_COOKIE = Buffer.alloc(16);
const HEADER = Buffer.from("000100242112a442000102030405060708090a0b", "hex");
const STUN = Buffer.concat([HEADER, Buffer.from("001c0020", "hex"), prove(KEY, HEADER)]);

type Who = typeof HOST;

beforeEach(() => {
	vi.useFakeTimers({ now: 1_800_000_000_000 });
});
afterEach(() => {
	vi.useRealTimers();
});

function secret(letter: string): Buffer {
	return Buffer.alloc(32, letter);
}

function question(name: Buffer, cookie: Buffer, key = KEY): Buffer {
	const start = Buffer.concat([JOIN, name, cookie]);
	return Buffer.concat([start, prove(key, start)]);
}

/** What the relay says to the question alone: a cookie, or the byte at the end. */
function ask(relay: Relay, who: Who, name: Buffer, cookie: Buffer, key = KEY): Buffer {
	const answer = relay.take(question(name, cookie, key), who.address, who.port);
	expect(answer).toMatchObject(who);
	expect(answer?.data.subarray(0, 8)).toEqual(JOIN);
	return Buffer.from(answer?.data.subarray(8) ?? []);
}

function join(relay: Relay, who: Who, name: Buffer, key = KEY): number | undefined {
	return ask(relay, who, name, ask(relay, who, name, NO_COOKIE, key), key)[0];
}

async function open(): Promise<Socket> {
	const socket = createSocket("udp4");
	socket.bind(0, "127.0.0.1");
	await once(socket, "listening");
	return socket;
}

function carried(relay: Relay, packets: number): number {
	join(relay, HOST, secret("a"));
	join(relay, ANN, secret("a"));
	const sent = Array.from({ length: packets }, () => relay.take(PICTURE, HOST.address, HOST.port));
	return sent.filter(Boolean).length * PICTURE.length;
}

it("gives each of the two what the other one sends, and nobody else anything", () => {
	const relay = new Relay(KEY);
	expect(relay.take(PICTURE, HOST.address, HOST.port)).toBeUndefined();
	expect(join(relay, HOST, secret("a"))).toBe(JOINED);
	expect(relay.take(PICTURE, HOST.address, HOST.port)).toBeUndefined();
	expect(join(relay, ANN, secret("a"))).toBe(JOINED);
	expect(relay.take(PICTURE, HOST.address, HOST.port)).toEqual({ data: PICTURE, ...ANN });
	expect(relay.take(PICTURE, ANN.address, ANN.port)).toEqual({ data: PICTURE, ...HOST });
	expect(join(relay, EVE, secret("a"))).toBe(REFUSED);
	expect(join(relay, EVE, secret("b"))).toBe(JOINED);
	expect(relay.take(PICTURE, EVE.address, EVE.port)).toBeUndefined();
	expect(relay.take(PICTURE, ANN.address, ANN.port + 1)).toBeUndefined();
});

it("wants proof that an address is one's own", () => {
	const relay = new Relay(KEY);
	const cookie = ask(relay, HOST, secret("a"), NO_COOKIE);
	expect(cookie.length).toBe(16);
	expect(ask(relay, ANN, secret("a"), cookie).length).toBe(16);
	expect(ask(new Relay(KEY), HOST, secret("a"), cookie).length).toBe(16);
	vi.advanceTimersByTime(60_000);
	expect(ask(relay, HOST, secret("a"), cookie)).toEqual(Buffer.of(JOINED));
	vi.advanceTimersByTime(60_000);
	expect(ask(relay, HOST, secret("a"), cookie).length).toBe(16);
});

it("only carries for those who know the key, and shows it to nobody", () => {
	const relay = new Relay(KEY);
	expect(join(relay, HOST, secret("a"))).toBe(JOINED);
	expect(join(relay, EVE, secret("a"), "a key that is wrong")).toBe(WRONG_KEY);
	expect(relay.take(PICTURE, HOST.address, HOST.port)).toBeUndefined();
	expect(relay.take(PICTURE, EVE.address, EVE.port)).toBeUndefined();
	// What Ann sends is of no use to someone who sees it: not elsewhere, for another visit, or later.
	const cookie = ask(relay, ANN, secret("a"), NO_COOKIE);
	const seen = question(secret("a"), cookie);
	expect(seen.includes(KEY)).toBe(false);
	expect(relay.take(seen, EVE.address, EVE.port)?.data.length).toBe(24);
	const other = Buffer.concat([JOIN, secret("b"), seen.subarray(40)]);
	expect(relay.take(other, ANN.address, ANN.port)?.data.at(-1)).toBe(WRONG_KEY);
	vi.advanceTimersByTime(120_000);
	expect(relay.take(seen, ANN.address, ANN.port)?.data.length).toBe(24);
	// Nor is a question without a proof.
	expect(relay.take(seen.subarray(0, -32), ANN.address, ANN.port)).toBeUndefined();
});

it("takes no key that could be guessed or typed in two ways", () => {
	for (const key of [
		"",
		"x".repeat(15),
		"x".repeat(129),
		"a key with spaces",
		"ein schl\u00fcssel-1234",
	]) {
		expect(isKey(key)).toBe(false);
	}
	for (const key of ["0123456789abcdef", "~".repeat(128)]) {
		expect(isKey(key)).toBe(true);
	}
});

it("leaves a visit alone while it lasts, and lets a new port take the place of a silent one", () => {
	const relay = new Relay(KEY);
	join(relay, HOST, secret("a"));
	join(relay, ANN, secret("a"));
	expect(join(relay, HOST, secret("b"))).toBe(REFUSED);
	expect(relay.take(PICTURE, ANN.address, ANN.port)).toMatchObject(HOST);
	const moved = { ...ANN, port: 51_000 };
	expect(join(relay, moved, secret("a"))).toBe(REFUSED);
	vi.advanceTimersByTime(10_000);
	relay.take(PICTURE, HOST.address, HOST.port);
	expect(join(relay, moved, secret("a"))).toBe(JOINED);
	expect(relay.take(PICTURE, HOST.address, HOST.port)).toMatchObject(moved);
	expect(relay.take(PICTURE, ANN.address, ANN.port)).toBeUndefined();
	// She has left, so the host may be in another one.
	vi.advanceTimersByTime(10_000);
	expect(join(relay, HOST, secret("b"))).toBe(JOINED);
	expect(relay.take(PICTURE, moved.address, moved.port)).toBeUndefined();
});

it("forgets those who have left", () => {
	const relay = new Relay(KEY);
	join(relay, HOST, secret("a"));
	join(relay, ANN, secret("a"));
	vi.advanceTimersByTime(20_000);
	relay.take(PICTURE, HOST.address, HOST.port);
	vi.advanceTimersByTime(10_000);
	relay.sweep();
	expect(relay.take(PICTURE, HOST.address, HOST.port)).toBeUndefined();
	expect(join(relay, EVE, secret("a"))).toBe(JOINED);
	expect(relay.take(PICTURE, HOST.address, HOST.port)).toMatchObject(EVE);
});

it("lets nobody take all the room", () => {
	const relay = new Relay(KEY);
	const results = Array.from({ length: 11 }, (_, i) =>
		join(relay, { ...HOST, port: 40_000 + i }, Buffer.alloc(32, i)),
	);
	expect(results).toEqual([...Array.from({ length: 10 }, () => JOINED), REFUSED]);
	expect(join(relay, { ...HOST, address: "192.0.2.2" }, secret("z"))).toBe(JOINED);
});

it("carries as much as there is, or as much as the owner allows", () => {
	expect(carried(new Relay(KEY), 100_000)).toBe(120_000_000);
	const relay = new Relay(KEY, 8);
	// A megabyte a second, a quarter of it at once, with what IP and UDP add.
	expect(carried(relay, 1000)).toBe(243_600);
	vi.advanceTimersByTime(100);
	expect(carried(relay, 1000)).toBeGreaterThan(96_000);
	vi.advanceTimersByTime(5000);
	expect(carried(relay, 1000)).toBe(243_600);
	// Empty packets do not get around it, and even the lowest cap lets one through.
	const empty = Array.from({ length: 1000 }, () =>
		relay.take(Buffer.alloc(0), HOST.address, HOST.port),
	);
	expect(empty.filter(Boolean).length).toBe(25);
	expect(carried(new Relay(KEY, 0.01), 1000)).toBe(PICTURE.length);
});

it("survives a packet from port 0, which nobody can answer", () => {
	const relay = new Relay(KEY);
	expect(carry(STUN, ANN.address, ANN.port, KEY, relay)).toMatchObject(ANN);
	for (const data of [STUN, question(secret("a"), NO_COOKIE), PICTURE]) {
		expect(carry(data, ANN.address, 0, KEY, relay)).toBeUndefined();
	}
});

it("works next to STUN on one port, unless the owner wants no relay", async () => {
	vi.useRealTimers();
	for (const mbit of [Infinity, 0]) {
		const server = await serve(0, 0, KEY, mbit);
		const [a, b] = [await open(), await open()];
		const say = async (socket: Socket, data: Buffer, hears = socket): Promise<Buffer> => {
			const heard = once(hears, "message");
			socket.send(data, server.stunPort, "127.0.0.1");
			const [answer]: Array<unknown> = await heard;
			return Buffer.isBuffer(answer) ? answer : Buffer.alloc(0);
		};
		expect((await say(a, STUN)).includes(Buffer.from("c0bd0000", "hex"))).toBe(mbit > 0);
		if (mbit > 0) {
			for (const socket of [a, b]) {
				const cookie = await say(socket, question(secret("a"), NO_COOKIE));
				await say(socket, question(secret("a"), cookie.subarray(8)));
			}
			expect(await say(a, PICTURE, b)).toEqual(PICTURE);
			// Asking for one's address does not go to the other side.
			expect((await say(b, STUN)).readUInt16BE(0)).toBe(0x01_01);
		}
		a.close();
		b.close();
		await server.stop();
	}
});
