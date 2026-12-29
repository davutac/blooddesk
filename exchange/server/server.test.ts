import { createSocket } from "node:dgram";
import { once } from "node:events";
import { request } from "node:http";
import { afterEach, beforeEach, expect, it, vi } from "vite-plus/test";

import { RoomList } from "../src/rooms.ts";
import type { Running } from "./server.ts";
import { serve } from "./server.ts";
import { answerStun } from "./stun.ts";

const HOST = "h".repeat(32);
const ANN = "a".repeat(32);
const EVE = "e".repeat(32);

let server: Running;
beforeEach(async () => {
	// It counts anew every minute, which must not begin in the middle of a test.
	vi.useFakeTimers({ now: 1_800_000_000_000, toFake: ["Date"] });
	server = await serve(0, 0);
});
afterEach(async () => {
	vi.useRealTimers();
	await server.stop();
});

interface Asked {
	from?: string;
	headers?: Record<string, string>;
	method?: string;
}

/** As the proxy passes it on. */
async function ask(
	room: string,
	verb: string,
	body: string,
	{ from = "192.0.2.1", headers = {}, method = "POST" }: Asked = {},
): Promise<[number, string]> {
	const asking = request({
		port: server.port,
		path: `/v1/${verb}`,
		method,
		headers: {
			Host: "desk.example.com",
			"Content-Type": "application/octet-stream",
			"X-Forwarded-For": from,
			"X-Forwarded-Proto": "https",
			...headers,
		},
	});
	asking.end(method === "GET" ? undefined : `${room}${body}`);
	const [response] = await once(asking, "response");
	let text = "";
	for await (const chunk of response) {
		text += String(chunk);
	}
	return [response.statusCode, text];
}

function name(): string {
	return crypto.randomUUID().replaceAll("-", "");
}

it("introduces two computers like the one at Cloudflare", async () => {
	const room = name();
	expect(await ask(room, "join", ANN)).toEqual([404, ""]);
	expect(await ask(room, "open", `${HOST}invitation`)).toEqual([200, ""]);
	expect(await ask(room, "join", ANN)).toEqual([200, "invitation"]);
	expect(await ask(room, "reply", `${ANN}reply`)).toEqual([200, ""]);
	expect(await ask(room, "join", EVE)).toEqual([409, ""]);
	expect(await ask(room, "poll", HOST)).toEqual([200, "reply"]);
	expect(await ask(room, "close", HOST)).toEqual([200, ""]);
	expect(await ask(room, "poll", ANN)).toEqual([404, ""]);
});

it("turns down what is not a request of BloodDesk, and goes on", async () => {
	const room = name();
	const plain = { headers: { "X-Forwarded-Proto": "http" } };
	expect((await ask(room, "open", `${HOST}x`, plain))[0]).toBe(403);
	expect(
		(await ask(room, "open", `${HOST}x`, { headers: { "Content-Type": "text/plain" } }))[0],
	).toBe(415);
	expect((await ask(room, "open", "", { method: "GET" }))[0]).toBe(405);
	expect((await ask(room, "list", HOST))[0]).toBe(400);
	expect((await ask(room, "poll", "short"))[0]).toBe(400);
	expect((await ask(room, "open", HOST + "x".repeat(513)))[0]).toBe(400);
	expect((await ask(room, "open", HOST + "x".repeat(100_000)))[0]).toBe(400);
	await expect(
		ask(room, "open", `${HOST}x`, { headers: { Host: "not a host" } }),
	).rejects.toThrow();
	expect((await ask(room, "open", HOST + "x".repeat(512)))[0]).toBe(200);
});

it("limits whoever the proxy says is asking, whatever they claim themselves", async () => {
	for (let i = 0; i < 60; i++) {
		expect((await ask(name(), "join", EVE, { from: `10.0.0.${i}, 198.51.100.7` }))[0]).toBe(404);
	}
	expect((await ask(name(), "join", EVE, { from: "10.0.0.99, 198.51.100.7" }))[0]).toBe(429);
	expect((await ask(name(), "join", EVE, { from: "::ffff:198.51.100.7" }))[0]).toBe(429);
	expect((await ask(name(), "join", EVE, { from: "::ffff:198.51.101.7" }))[0]).toBe(404);
});

it("answers without HTTPS only if its owner wants that, and then believes no header", async () => {
	const plain = await serve(0, 0, undefined, true);
	const answered: Array<number> = [];
	for (let i = 0; i < 61; i++) {
		const response = await fetch(`http://127.0.0.1:${plain.port}/v1/join`, {
			method: "POST",
			headers: {
				"Content-Type": "application/octet-stream",
				"X-Forwarded-For": `198.51.${i}.7`,
			},
			body: name() + EVE,
		});
		answered.push(response.status);
	}
	await plain.stop();
	expect(answered).toEqual([...Array.from({ length: 60 }, () => 404), 429]);
});

it("stops a flood, even of someone who has a room", async () => {
	const room = name();
	expect((await ask(room, "open", `${HOST}x`))[0]).toBe(200);
	const seen = new Set<number>();
	for (let i = 0; i < 1300; i++) {
		seen.add((await ask(room, "poll", HOST))[0]);
	}
	expect(seen).toEqual(new Set([200, 429]));
	expect((await ask(room, "poll", HOST, { from: "192.0.2.2" }))[0]).toBe(200);
});

it("tells a computer its own address, and says nothing to anything else", async () => {
	const socket = createSocket("udp4");
	socket.bind(0, "127.0.0.1");
	await once(socket, "listening");
	const question = Buffer.from("000100002112a442000102030405060708090a0b", "hex");
	socket.send(Buffer.from("nonsense"), server.stunPort, "127.0.0.1");
	socket.send(question, server.stunPort, "127.0.0.1");
	const [answer] = await once(socket, "message");
	expect(answer).toEqual(answerStun(question, "127.0.0.1", socket.address().port, false));
	socket.close();
	// The example of RFC 5769, section 2.2.
	const example = Buffer.from("000100002112a442b7e7a701bc34d686fa87dfae", "hex");
	expect(answerStun(example, "192.0.2.1", 32_853, false)?.toString("hex")).toBe(
		"0101000c2112a442b7e7a701bc34d686fa87dfae002000080001a147e112a643",
	);
	expect(answerStun(example, "192.0.2.1", 32_853, true)?.toString("hex")).toBe(
		"010100102112a442b7e7a701bc34d686fa87dfaec0bd0000002000080001a147e112a643",
	);
	for (const other of [
		"",
		"000100002112a442",
		"0101" + example.toString("hex", 2),
		example.toString("hex") + "00000000",
	]) {
		expect(answerStun(Buffer.from(other, "hex"), "192.0.2.1", 1, true)).toBeUndefined();
	}
});

it("remembers nobody for long, even if nobody asks again", () => {
	const rooms = new RoomList(() => true);
	const token = Buffer.from(HOST);
	const origin = { source: "a", network: "b" };
	rooms.ask({ verb: "open", room: "r", token, message: new ArrayBuffer(1), origin });
	const nothing = { rooms: new Map(), strangers: { counts: new Map() } };
	expect(rooms).not.toMatchObject(nothing);
	vi.advanceTimersByTime(86_400_000);
	rooms.sweep();
	expect(rooms).toMatchObject(nothing);
});
