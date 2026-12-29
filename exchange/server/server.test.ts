import { createSocket } from "node:dgram";
import { once } from "node:events";
import { request } from "node:http";
import { connect } from "node:net";
import { afterEach, beforeEach, expect, it, vi } from "vite-plus/test";

import { Counter, RoomList } from "../src/rooms.ts";
import { prove } from "./key.ts";
import type { Running } from "./server.ts";
import { serve } from "./server.ts";
import { answerStun } from "./stun.ts";

const KEY = "0123456789abcdef";
const HOST = "h".repeat(32);
const ANN = "a".repeat(32);
const EVE = "e".repeat(32);

let server: Running;
beforeEach(async () => {
	// It counts anew every minute, which must not begin in the middle of a test.
	vi.useFakeTimers({ now: 1_800_000_000_000, toFake: ["Date"] });
	server = await serve(0, 0, KEY);
});
afterEach(async () => {
	vi.useRealTimers();
	await server.stop();
});

interface Asked {
	from?: string;
	headers?: Record<string, string>;
	method?: string;
	/** What comes before the room. */
	proof?: Buffer;
}

function proofOf(verb: string, said: string, key = KEY): Buffer {
	return prove(key, `bd exchange /v1/${verb}\n`, said);
}

/** As the proxy passes it on. */
async function ask(
	room: string,
	verb: string,
	body: string,
	{
		from = "192.0.2.1",
		headers = {},
		method = "POST",
		proof = proofOf(verb, room + body),
	}: Asked = {},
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
	asking.end(method === "GET" ? undefined : Buffer.concat([proof, Buffer.from(room + body)]));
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
	expect((await ask(room, "open", `${HOST}x`, { method: "PUT" }))[0]).toBe(405);
	expect((await ask(room, "list", HOST))[0]).toBe(400);
	expect((await ask(room, "poll", "short"))[0]).toBe(400);
	expect((await ask(room, "open", HOST + "x".repeat(513)))[0]).toBe(400);
	expect((await ask(room, "open", HOST + "x".repeat(100_000)))[0]).toBe(403);
	await expect(
		ask(room, "open", `${HOST}x`, { headers: { Host: "not a host" } }),
	).rejects.toThrow();
	expect((await ask(room, "open", HOST + "x".repeat(512)))[0]).toBe(200);
});

it("does nothing for those who do not know the key, and shows it to nobody", async () => {
	const room = name();
	const said = `${room}${HOST}x`;
	const right = proofOf("open", said);
	// What src/code_tests.blood expects of the app.
	expect(proofOf("join", "r".repeat(32) + "t".repeat(32)).toString("hex")).toBe(
		"f7b008116e6675b4c6adcebd0d00e599eadc4f5d0f63b3bc774c8674cfc82931",
	);
	for (const proof of [
		Buffer.alloc(0),
		Buffer.alloc(32),
		proofOf("open", said, "another key than that"),
		// Of someone else's request, for another verb, room or message.
		proofOf("poll", said),
		proofOf("open", `${name()}${HOST}x`),
		proofOf("open", `${said}y`),
		Buffer.concat([right, Buffer.alloc(1)]),
	]) {
		expect(await ask(room, "open", `${HOST}x`, { proof })).toEqual([403, ""]);
	}
	expect((await ask(room, "open", "", { method: "GET" }))[0]).toBe(403);
	// Nor do they use up anything of those who do.
	for (let i = 0; i < 1300; i++) {
		expect((await ask(room, "join", ANN, { proof: Buffer.alloc(32) }))[0]).toBe(403);
	}
	expect(await ask(room, "join", ANN)).toEqual([404, ""]);
	expect(await ask(room, "open", `${HOST}x`, { proof: right })).toEqual([200, ""]);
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
	const plain = await serve(0, 0, KEY, Infinity, true);
	const answered: Array<number> = [];
	for (let i = 0; i < 61; i++) {
		const said = name() + EVE;
		const body = Buffer.concat([proofOf("join", said), Buffer.from(said)]);
		const response = await fetch(`http://127.0.0.1:${plain.port}/v1/join`, {
			method: "POST",
			headers: {
				"Content-Type": "application/octet-stream",
				"X-Forwarded-For": `198.51.${i}.7`,
			},
			body,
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

it("lets nobody keep all the connections open", async () => {
	const plain = await serve(0, 0, KEY, Infinity, true);
	const join = async (): Promise<boolean> => {
		const socket = connect(plain.port, "127.0.0.1").resume();
		const said = once(socket, "data").then(() => true);
		socket.write("GET / HTTP/1.1\r\nHost: x\r\n\r\nPOST / HTTP/1.1\r\n");
		// Turned away with a reset, or without a word.
		return await Promise.race([said, once(socket, "close").then(() => false)]).catch(() => false);
	};
	// One after the other, because the system drops some of so many at once before the server sees them.
	const answered: Array<boolean> = [];
	for (let i = 0; i < 210; i++) {
		answered.push(await join());
	}
	expect(answered.filter(Boolean)).toHaveLength(200);
	await plain.stop();
});

it("counts no more than there is memory for, and forgets nobody because of that", () => {
	const counter = new Counter(2, 3);
	const from = (source: string, network: string): boolean => counter.allows({ source, network });
	expect(from("known", "home")).toBe(true);
	// One network with any number of addresses.
	for (let i = 0; i < 1000; i++) {
		expect(from(`${i}`, "big")).toBe(i < 3);
	}
	expect(counter).toMatchObject({ counts: { size: 2 + 4 } });
	for (let i = 0; i < 300_000; i++) {
		from(`many ${i}`, `many ${i}`);
	}
	expect(from("new", "elsewhere")).toBe(false);
	expect(from("known", "home")).toBe(true);
	expect(from("known", "home")).toBe(false);
	vi.advanceTimersByTime(60_000);
	expect(from("new", "elsewhere")).toBe(true);
});

/** The header of a question for one's address with the proof that goes with it. */
function signed(header: string, key = KEY): Buffer {
	const start = Buffer.from(header, "hex");
	return Buffer.concat([start, Buffer.from("001c0020", "hex"), prove(key, start)]);
}

it("tells a computer its own address if it knows the key, and says nothing to anything else", async () => {
	const socket = createSocket("udp4");
	socket.bind(0, "127.0.0.1");
	await once(socket, "listening");
	const question = signed("000100242112a442000102030405060708090a0b");
	// What src/stun_tests.blood expects of the app.
	expect(question.toString("hex", 20)).toBe(
		"001c0020c89acfc116127c533a110c28dbcf214658a116ce767a17be28ddeb6b268ec3cd",
	);
	socket.send(Buffer.from("nonsense"), server.stunPort, "127.0.0.1");
	socket.send(question.subarray(0, 20), server.stunPort, "127.0.0.1");
	socket.send(question, server.stunPort, "127.0.0.1");
	const [answer] = await once(socket, "message");
	expect(answer).toEqual(answerStun(question, "127.0.0.1", socket.address().port, KEY, true));
	socket.close();
	// The address and the answer of the example in RFC 5769, section 2.2.
	const header = "000100242112a442b7e7a701bc34d686fa87dfae";
	const example = signed(header);
	expect(answerStun(example, "192.0.2.1", 32_853, KEY, false)?.toString("hex")).toBe(
		"0101000c2112a442b7e7a701bc34d686fa87dfae002000080001a147e112a643",
	);
	const longest = answerStun(example, "192.0.2.1", 32_853, KEY, true);
	expect(longest?.toString("hex")).toBe(
		"010100102112a442b7e7a701bc34d686fa87dfaec0bd0000002000080001a147e112a643",
	);
	expect(longest?.length).toBeLessThan(example.length);
	const changed = Buffer.from(example);
	changed.writeUInt8(0, 19);
	for (const other of [
		Buffer.alloc(0),
		example.subarray(0, 20),
		example.subarray(0, -1),
		Buffer.concat([example, Buffer.alloc(4)]),
		// What anyone may ask of a public server.
		Buffer.from("000100002112a442b7e7a701bc34d686fa87dfae", "hex"),
		signed(header.replace("0001", "0101")),
		signed(header, "another key than that"),
		changed,
	]) {
		expect(answerStun(other, "192.0.2.1", 1, KEY, true)).toBeUndefined();
	}
});

it("remembers nobody for long, even if nobody asks again", () => {
	const rooms = new RoomList(() => true);
	const token = Buffer.from(HOST);
	const origin = { source: "a", network: "b" };
	rooms.ask({ verb: "open", room: "r", token, message: new ArrayBuffer(1), origin });
	const nothing = {
		rooms: new Map(),
		places: { taken: new Map() },
		strangers: { counts: new Map() },
	};
	expect(rooms).not.toMatchObject(nothing);
	vi.advanceTimersByTime(86_400_000);
	rooms.sweep();
	expect(rooms).toMatchObject(nothing);
});
