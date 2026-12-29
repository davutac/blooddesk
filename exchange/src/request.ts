/** What a request has to look like, and what goes back, wherever the rooms are. */
import type { Origin } from "./address.ts";
import { originOf } from "./address.ts";
import type { Answer, Question } from "./rooms.ts";
import { VERBS } from "./rooms.ts";

/** What every request starts with: the room, and then who asks. */
const ROOM = 32;
const TOKEN = 32;
const MESSAGE = 512;
export const LONGEST = ROOM + TOKEN + MESSAGE;

/** What keeps the rooms. */
export interface Keeper {
	/** Keeps floods away from the rooms, which have limits of their own. */
	admits: (origin: Origin) => boolean | Promise<boolean>;
	ask: (question: Question) => Answer | Promise<Answer>;
	/** Whether it may be asked without HTTPS. Only for a server whose owner wants that. */
	plain?: boolean;
}

/** The whole body, or nothing if there is none or it has more than `max` bytes. */
async function read(request: Request, max: number): Promise<Uint8Array | undefined> {
	if (!request.body) {
		return undefined;
	}
	const all = new Uint8Array(max);
	let length = 0;
	const chunks: AsyncIterable<Uint8Array> = request.body;
	for await (const chunk of chunks) {
		if (length + chunk.length > max) {
			return undefined;
		}
		all.set(chunk, length);
		length += chunk.length;
	}
	return all.subarray(0, length);
}

async function answer(request: Request, address: string, keeper: Keeper): Promise<Answer> {
	// The room is not in here, because addresses end up in logs, next to who asked.
	const { protocol, hostname, pathname } = new URL(request.url);
	const verb = VERBS.find((v) => pathname === `/v1/${v}`);
	if (!verb) {
		return { status: 400 };
	}
	if (request.method !== "POST") {
		return { status: 405 };
	}
	// Only over HTTPS, except for trying it out on this computer, or if its owner says otherwise.
	if (protocol !== "https:" && hostname !== "localhost" && !keeper.plain) {
		return { status: 403 };
	}
	// A web page cannot send this type without asking first, and gets no for an answer. So nobody can
	// have the browsers of others do it.
	if (request.headers.get("Content-Type") !== "application/octet-stream") {
		return { status: 415 };
	}
	const origin = originOf(address);
	if (!(await keeper.admits(origin))) {
		return { status: 429 };
	}
	const body = await read(request, LONGEST);
	if (!body || body.length < ROOM + TOKEN) {
		return { status: 400 };
	}
	const hasMessage = body.length > ROOM + TOKEN;
	if (hasMessage !== (verb === "open" || verb === "reply")) {
		return { status: 400 };
	}
	return await keeper.ask({
		verb,
		room: body.slice(0, ROOM).toHex(),
		token: body.slice(ROOM, ROOM + TOKEN),
		message: body.slice(ROOM + TOKEN).buffer,
		origin,
	});
}

/** `address` is who asks. */
export async function respond(
	request: Request,
	address: string,
	keeper: Keeper,
): Promise<Response> {
	// The rooms may be restarting, or have too much to do.
	const { status, body } = await answer(request, address, keeper).catch((): Answer => ({
		status: 503,
	}));
	return new Response(body ?? null, {
		status,
		headers: {
			"Cache-Control": "no-store",
			"Content-Type": "application/octet-stream",
			"Strict-Transport-Security": "max-age=31536000",
			"X-Content-Type-Options": "nosniff",
		},
	});
}
