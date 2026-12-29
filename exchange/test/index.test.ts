import { env, exports, withEnv } from "cloudflare:workers";
import { evictDurableObject, reset, runInDurableObject } from "cloudflare:test";
import { afterEach, beforeEach, expect, it, vi } from "vite-plus/test";

import worker from "../src/index.ts";

const HOST = "h".repeat(32);
const ANN = "a".repeat(32);
const EVE = "e".repeat(32);
const TYPE = { "Content-Type": "application/octet-stream" };
/** In the middle of a minute, so that none ends within a test by itself. */
const START = 1_800_000_030_000;

const clock = vi.spyOn(Date, "now");
beforeEach(() => {
	clock.mockReturnValue(START);
});
afterEach(async () => {
	await reset();
});

async function ask(
	room: string,
	verb: string,
	body: string,
	from = "192.0.2.1",
): Promise<[number, string]> {
	const response = await exports.default.fetch(`https://example.com/v1/${verb}`, {
		method: "POST",
		headers: { ...TYPE, "CF-Connecting-IP": from },
		body: `${room}${body}`,
	});
	return [response.status, new TextDecoder().decode(await response.arrayBuffer())];
}

function name(): string {
	return crypto.randomUUID().replaceAll("-", "");
}

/** One of the many addresses of the same connection. */
function at(i: number): string {
	return `2001:db8:1:2::${i.toString(16)}`;
}

async function send(url: string, init: RequestInit): Promise<number> {
	return (await exports.default.fetch(url, init)).status;
}

it("passes one invitation and one reply between two computers", async () => {
	const room = name();
	expect(await ask(room, "join", ANN)).toEqual([404, ""]);
	expect(await ask(room, "open", `${HOST}invitation`)).toEqual([200, ""]);
	expect(await ask(room, "poll", HOST)).toEqual([200, ""]);
	expect(await ask(room, "join", ANN)).toEqual([200, "invitation"]);
	expect(await ask(room, "reply", `${ANN}reply`)).toEqual([200, ""]);
	expect(await ask(room, "poll", HOST)).toEqual([200, "reply"]);
	expect(await ask(room, "poll", ANN)).toEqual([200, ""]);
	expect(await ask(room, "close", HOST)).toEqual([200, ""]);
	expect(await ask(room, "poll", ANN)).toEqual([404, ""]);
});

it("repeats an answer that got lost and keeps everyone else out", async () => {
	const room = name();
	expect(await ask(room, "open", `${HOST}one`)).toEqual([200, ""]);
	expect(await ask(room, "open", `${HOST}one`)).toEqual([200, ""]);
	expect(await ask(room, "open", `${EVE}two`)).toEqual([409, ""]);
	expect(await ask(room, "reply", `${ANN}reply`)).toEqual([200, ""]);
	expect(await ask(room, "reply", `${ANN}reply`)).toEqual([200, ""]);
	expect(await ask(room, "join", EVE)).toEqual([409, ""]);
	expect(await ask(room, "reply", `${EVE}other`)).toEqual([409, ""]);
	expect(await ask(room, "poll", EVE)).toEqual([404, ""]);
	expect(await ask(room, "close", EVE)).toEqual([404, ""]);
	expect(await ask(room, "poll", HOST)).toEqual([200, "reply"]);
	// Either of the two may end it.
	expect(await ask(room, "close", ANN)).toEqual([200, ""]);
	expect(await ask(room, "poll", HOST)).toEqual([404, ""]);
});

it("forgets a room when its time is over or its host is gone", async () => {
	const [kept, left] = [name(), name()];
	await ask(left, "open", `${HOST}left`);
	await ask(kept, "open", `${HOST}kept`);
	for (let passed = 50_000; passed < 330_000; passed += 50_000) {
		clock.mockReturnValue(START + passed);
		expect(await ask(kept, "poll", HOST)).toEqual([200, ""]);
		// A visitor does not keep it open.
		expect(await ask(left, "join", ANN)).toEqual(passed < 60_000 ? [200, "left"] : [404, ""]);
	}
	clock.mockReturnValue(START + 330_000);
	expect(await ask(kept, "poll", HOST)).toEqual([404, ""]);
	// Someone else may have the same code by then.
	expect(await ask(kept, "open", `${EVE}new`)).toEqual([200, ""]);
});

it("keeps every room in the memory of one object, and stores nothing", async () => {
	const ids = Array.from({ length: 50 }, name);
	for (const [i, id] of ids.entries()) {
		expect(await ask(id, "open", `${HOST}x`, `198.51.${i}.1`)).toEqual([200, ""]);
		expect(await ask(id, "reply", `${ANN}y`, `198.51.${i}.2`)).toEqual([200, ""]);
	}
	const rooms = exports.Rooms.getByName("rooms");
	const stored = await runInDurableObject(rooms, async (_, { storage }) => [
		(await storage.list()).size,
		await storage.getAlarm(),
		storage.sql.exec("SELECT name FROM sqlite_master WHERE substr(name, 1, 4) <> '_cf_'").toArray(),
	]);
	expect(stored).toEqual([0, null, []]);
	expect(await ask(ids[0], "poll", HOST)).toEqual([200, "y"]);
	await evictDurableObject(rooms);
	for (const [i, id] of ids.entries()) {
		expect(await ask(id, "poll", HOST, `198.51.${i}.1`)).toEqual([404, ""]);
	}
});

it("tells a visitor when a restart lost the reply, and the code works again", async () => {
	const room = name();
	expect(await ask(room, "open", `${HOST}invitation`)).toEqual([200, ""]);
	expect(await ask(room, "reply", `${ANN}reply`)).toEqual([200, ""]);
	await evictDurableObject(exports.Rooms.getByName("rooms"));
	expect(await ask(room, "poll", HOST)).toEqual([404, ""]);
	expect(await ask(room, "open", `${HOST}invitation`)).toEqual([200, ""]);
	expect(await ask(room, "poll", ANN)).toEqual([404, ""]);
	expect(await ask(room, "poll", HOST)).toEqual([200, ""]);
	expect(await ask(room, "join", EVE)).toEqual([200, "invitation"]);
});

it("lets nobody guess codes quickly, and does not disturb those who have one", async () => {
	const room = name();
	expect(await ask(room, "open", `${HOST}invitation`, at(0))).toEqual([200, ""]);
	for (let i = 1; i < 60; i++) {
		expect(await ask(name(), "join", EVE, at(i))).toEqual([404, ""]);
	}
	// Another address of the same connection does not help, nor does the right code or another way in.
	expect(await ask(room, "join", EVE, at(60))).toEqual([429, ""]);
	expect(await ask(room, "open", `${EVE}x`, at(61))).toEqual([429, ""]);
	expect(await ask(room, "poll", EVE, at(62))).toEqual([429, ""]);
	expect(await ask(room, "poll", HOST, at(63))).toEqual([200, ""]);
	expect(await ask(room, "join", ANN, "2001:db8:1:3::1")).toEqual([200, "invitation"]);
	clock.mockReturnValue(START + 60_000 - 1);
	expect(await ask(room, "join", ANN, at(64))).toEqual([200, "invitation"]);
});

it("lets no network guess with all its addresses", async () => {
	for (let i = 0; i < 600; i++) {
		expect(await ask(name(), "join", EVE, `203.0.113.${i % 250}`)).toEqual([404, ""]);
	}
	expect(await ask(name(), "join", EVE, "203.0.113.251")).toEqual([429, ""]);
	expect(await ask(name(), "join", EVE, "203.0.114.1")).toEqual([404, ""]);
});

it("lets nobody take all the rooms", async () => {
	const mine = Array.from({ length: 20 }, name);
	for (const room of mine) {
		expect(await ask(room, "open", `${HOST}x`)).toEqual([200, ""]);
	}
	expect(await ask(name(), "open", `${HOST}x`)).toEqual([503, ""]);
	expect(await ask(name(), "open", `${HOST}x`, "192.0.2.2")).toEqual([200, ""]);
	expect(await ask(mine[0], "close", HOST)).toEqual([200, ""]);
	expect(await ask(name(), "open", `${HOST}x`)).toEqual([200, ""]);
	// With those 21, this network has all it gets.
	for (let i = 0; i < 179; i++) {
		expect(await ask(name(), "open", `${HOST}x`, `192.0.2.${10 + (i % 100)}`)).toEqual([200, ""]);
	}
	expect(await ask(name(), "open", `${HOST}x`, "192.0.2.3")).toEqual([503, ""]);
	expect(await ask(name(), "open", `${HOST}x`, "192.0.3.3")).toEqual([200, ""]);
});

it("stops a flood before it reaches the rooms", async () => {
	// It counts anew every minute, which must not begin in the middle of this. It goes by the real time,
	// and `Date.now` stands still here.
	const left = 60_000 - (new Date().getTime() % 60_000);
	if (left < 10_000) {
		await new Promise((resolve) => {
			setTimeout(resolve, left);
		});
	}
	const room = name();
	expect(await ask(room, "open", `${HOST}x`, "192.0.2.77")).toEqual([200, ""]);
	const poll = async (count: number): Promise<Set<number>> => {
		const all = Array.from({ length: count }, () => ask(room, "poll", HOST, "192.0.2.77"));
		return new Set((await Promise.all(all)).map(([status]) => status));
	};
	// 20 hosts and their visitors at one address, for a minute.
	expect(await poll(1000)).toEqual(new Set([200]));
	expect(await poll(1000)).toEqual(new Set([200, 429]));
	expect(await ask(room, "poll", HOST, "192.0.2.78")).toEqual([200, ""]);
}, 30_000);

it("does not count a flood of one source against its neighbours", async () => {
	const counted: Array<string> = [];
	const limit = (name: string, success: boolean): RateLimit => ({
		limit: async ({ key }) => {
			counted.push(`${name} ${key}`);
			return { success };
		},
	});
	const limits = { SOURCE_LIMIT: limit("source", false), NETWORK_LIMIT: limit("network", true) };
	const request = new Request<unknown, IncomingRequestCfProperties>("https://example.com/v1/poll", {
		method: "POST",
		headers: { ...TYPE, "CF-Connecting-IP": "192.0.2.1" },
		body: `${name()}${HOST}`,
	});
	const poll = async (): Promise<number> => (await worker.fetch(request)).status;
	expect(await withEnv({ ...env, ...limits }, poll)).toBe(429);
	expect(counted).toEqual(["source 192.0.2.1"]);
});

it("turns down what is not a request of BloodDesk", async () => {
	const room = name();
	const good = { method: "POST", headers: TYPE, body: `${room}${HOST}x` };
	expect(await send("http://example.com/v1/open", good)).toBe(403);
	expect(await send("http://localhost.example.com/v1/open", good)).toBe(403);
	expect(await send("https://example.com/v1/open", { method: "GET", headers: TYPE })).toBe(405);
	expect(await send("https://example.com/v1/open", { method: "OPTIONS" })).toBe(405);
	expect(await send("https://example.com/v1/open", { method: "POST", body: good.body })).toBe(415);
	expect(await send("https://example.com/v1/", good)).toBe(400);
	expect((await ask(room, "list", HOST))[0]).toBe(400);
	expect((await ask(room, "open", HOST))[0]).toBe(400);
	expect((await ask(room, "poll", "short"))[0]).toBe(400);
	expect((await ask(room, "poll", `${HOST}x`))[0]).toBe(400);
	expect((await ask(room, "open", HOST + "x".repeat(513)))[0]).toBe(400);
	expect((await ask(room, "open", HOST + "x".repeat(512)))[0]).toBe(200);
	const response = await exports.default.fetch("https://example.com/v1/open", good);
	expect(response.headers.get("Access-Control-Allow-Origin")).toBeNull();
	expect(response.headers.get("Cache-Control")).toBe("no-store");
	expect(response.headers.get("Strict-Transport-Security")).toBe("max-age=31536000");
});
