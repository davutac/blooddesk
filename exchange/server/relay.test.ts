import { createSocket } from "node:dgram";
import type { Socket } from "node:dgram";
import { once } from "node:events";
import { afterEach, beforeEach, expect, it, vi } from "vite-plus/test";

import { JOIN, JOINED, REFUSED, Relay } from "./relay.ts";
import { carry, serve } from "./server.ts";

const HOST = { address: "192.0.2.1", port: 40_000 };
const ANN = { address: "198.51.100.7", port: 50_000 };
const EVE = { address: "203.0.113.9", port: 60_000 };
const PICTURE = Buffer.alloc(1200, 7);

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

/** What the relay says to the question alone: a cookie, or the byte at the end. */
function ask(relay: Relay, who: Who, name: Buffer, cookie: Buffer): Buffer {
	const answer = relay.take(Buffer.concat([JOIN, name, cookie]), who.address, who.port);
	expect(answer).toMatchObject(who);
	expect(answer?.data.subarray(0, 8)).toEqual(JOIN);
	return Buffer.from(answer?.data.subarray(8) ?? []);
}

function join(relay: Relay, who: Who, name: Buffer): number | undefined {
	return ask(relay, who, name, ask(relay, who, name, Buffer.alloc(16)))[0];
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
	const relay = new Relay();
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
	const relay = new Relay();
	const cookie = ask(relay, HOST, secret("a"), Buffer.alloc(16));
	expect(cookie.length).toBe(16);
	expect(ask(relay, ANN, secret("a"), cookie).length).toBe(16);
	expect(ask(new Relay(), HOST, secret("a"), cookie).length).toBe(16);
	vi.advanceTimersByTime(60_000);
	expect(ask(relay, HOST, secret("a"), cookie)).toEqual(Buffer.of(JOINED));
	vi.advanceTimersByTime(60_000);
	expect(ask(relay, HOST, secret("a"), cookie).length).toBe(16);
});

it("leaves a visit alone while it lasts, and lets a new port take the place of a silent one", () => {
	const relay = new Relay();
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
	const relay = new Relay();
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
	const relay = new Relay();
	const results = Array.from({ length: 11 }, (_, i) =>
		join(relay, { ...HOST, port: 40_000 + i }, Buffer.alloc(32, i)),
	);
	expect(results).toEqual([...Array.from({ length: 10 }, () => JOINED), REFUSED]);
	expect(join(relay, { ...HOST, address: "192.0.2.2" }, secret("z"))).toBe(JOINED);
});

it("carries as much as there is, or as much as the owner allows", () => {
	expect(carried(new Relay(), 100_000)).toBe(120_000_000);
	const relay = new Relay(8);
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
	expect(carried(new Relay(0.01), 1000)).toBe(PICTURE.length);
});

it("survives a packet from port 0, which nobody can answer", () => {
	const stun = Buffer.from("000100002112a442000102030405060708090a0b", "hex");
	const relay = new Relay();
	expect(carry(stun, ANN.address, ANN.port, relay)).toMatchObject(ANN);
	for (const data of [stun, Buffer.concat([JOIN, secret("a"), Buffer.alloc(16)]), PICTURE]) {
		expect(carry(data, ANN.address, 0, relay)).toBeUndefined();
	}
});

it("works next to STUN on one port, and only where there is a relay", async () => {
	vi.useRealTimers();
	const stun = Buffer.from("000100002112a442000102030405060708090a0b", "hex");
	for (const relay of [new Relay(), undefined]) {
		const server = await serve(0, 0, relay);
		const [a, b] = [await open(), await open()];
		const say = async (socket: Socket, data: Buffer, hears = socket): Promise<Buffer> => {
			const heard = once(hears, "message");
			socket.send(data, server.stunPort, "127.0.0.1");
			const [answer]: Array<unknown> = await heard;
			return Buffer.isBuffer(answer) ? answer : Buffer.alloc(0);
		};
		expect((await say(a, stun)).includes(Buffer.from("c0bd0000", "hex"))).toBe(relay !== undefined);
		if (relay) {
			for (const socket of [a, b]) {
				const cookie = await say(socket, Buffer.concat([JOIN, secret("a"), Buffer.alloc(16)]));
				await say(socket, Buffer.concat([JOIN, secret("a"), cookie.subarray(8)]));
			}
			expect(await say(a, PICTURE, b)).toEqual(PICTURE);
			// Asking for one's address does not go to the other side.
			expect((await say(b, stun)).readUInt16BE(0)).toBe(0x01_01);
		}
		a.close();
		b.close();
		await server.stop();
	}
});
