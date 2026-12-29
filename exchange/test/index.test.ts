import { exports } from "cloudflare:workers";
import { evictDurableObject, runInDurableObject } from "cloudflare:test";
import { afterEach, expect, it, vi } from "vite-plus/test";

const HOST = "h".repeat(32);
const ANN = "a".repeat(32);
const EVE = "e".repeat(32);

afterEach(() => vi.restoreAllMocks());

async function ask(
	room: string,
	verb: string,
	body: string,
	method = "POST",
): Promise<[number, string]> {
	const init = method === "GET" ? { method } : { method, body: `${room}${body}` };
	const response = await exports.default.fetch(`https://example.com/v1/${verb}`, init);
	return [response.status, await response.text()];
}

it("passes one invitation and one reply between two computers", async () => {
	const room = "1".repeat(32);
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
	const room = "2".repeat(32);
	expect(await ask(room, "open", `${HOST}one`)).toEqual([200, ""]);
	expect(await ask(room, "open", `${HOST}one`)).toEqual([200, ""]);
	expect(await ask(room, "open", `${EVE}two`)).toEqual([409, ""]);
	expect(await ask(room, "reply", `${ANN}reply`)).toEqual([200, ""]);
	expect(await ask(room, "reply", `${ANN}reply`)).toEqual([200, ""]);
	expect(await ask(room, "join", EVE)).toEqual([409, ""]);
	expect(await ask(room, "reply", `${EVE}other`)).toEqual([409, ""]);
	expect(await ask(room, "poll", EVE)).toEqual([403, ""]);
	expect(await ask(room, "close", EVE)).toEqual([403, ""]);
	expect(await ask(room, "poll", HOST)).toEqual([200, "reply"]);
	// Either of the two may end it.
	expect(await ask(room, "close", ANN)).toEqual([200, ""]);
	expect(await ask(room, "poll", HOST)).toEqual([404, ""]);
});

it("forgets a room after its time, and only that one", async () => {
	const [old, fresh] = ["3".repeat(32), "5".repeat(32)];
	const start = Date.now();
	await ask(old, "open", `${HOST}old`);
	const clock = vi.spyOn(Date, "now").mockReturnValue(start + 200_000);
	await ask(fresh, "open", `${HOST}fresh`);
	expect(await ask(old, "join", ANN)).toEqual([200, "old"]);
	clock.mockReturnValue(start + 400_000);
	expect(await ask(fresh, "join", ANN)).toEqual([200, "fresh"]);
	expect(await ask(old, "join", ANN)).toEqual([404, ""]);
	// Someone else may have the same code by then.
	expect(await ask(old, "open", `${EVE}new`)).toEqual([200, ""]);
});

it("keeps every room in the memory of one object, and stores nothing", async () => {
	const ids = Array.from({ length: 50 }, () => crypto.randomUUID().replaceAll("-", ""));
	for (const id of ids) {
		expect(await ask(id, "open", `${HOST}x`)).toEqual([200, ""]);
		expect(await ask(id, "reply", `${ANN}y`)).toEqual([200, ""]);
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
	for (const id of ids) {
		expect(await ask(id, "poll", HOST)).toEqual([404, ""]);
	}
});

it("turns down what is not a request of BloodDesk", async () => {
	const room = "4".repeat(32);
	expect((await ask(room, "list", HOST))[0]).toBe(400);
	expect((await ask(room, "open", "", "GET"))[0]).toBe(405);
	expect((await ask(room, "open", HOST))[0]).toBe(400);
	expect((await ask(room, "poll", "short"))[0]).toBe(400);
	expect((await ask(room, "poll", `${HOST}x`))[0]).toBe(400);
	expect((await ask(room, "open", HOST + "x".repeat(513)))[0]).toBe(400);
	expect((await ask(room, "open", HOST + "x".repeat(512)))[0]).toBe(200);
});
