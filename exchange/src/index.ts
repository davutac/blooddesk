/**
 * Introduces two computers that share a one-time code. The host leaves a sealed invitation, the
 * visitor a sealed reply, and then they connect to each other directly.
 *
 * Nobody sends the code here. The name of a room and the keys of the messages both come from it
 * through Argon2id in src/code.blood, so this can neither read a message nor write a valid one.
 */
import { DurableObject, env, exports } from "cloudflare:workers";

import type { Keeper } from "./request.ts";
import { respond } from "./request.ts";
import type { Answer, Question } from "./rooms.ts";
import { RoomList } from "./rooms.ts";

/**
 * The one Durable Object that keeps every room, so that the bill does not grow with the number of
 * codes, and limits count the whole world. A code in use asks about once a second, and an object
 * answers hundreds of times as many.
 */
const OBJECT = "rooms";

/**
 * Never use `ctx.storage` here: Cloudflare can restore what was in it for 30 days, even after it was
 * deleted.
 */
export class Rooms extends DurableObject {
	private readonly rooms = new RoomList((a, b) => crypto.subtle.timingSafeEqual(a, b));

	ask(question: Question): Answer {
		return this.rooms.ask(question);
	}
}

const keeper: Keeper = {
	// These are quick but rough, and every location of Cloudflare counts for itself. The object has the
	// exact limits. One after the other, so that a source that is over its own limit does not use up that
	// of its neighbours.
	admits: async ({ source, network }) =>
		(await env.SOURCE_LIMIT.limit({ key: source })).success &&
		(await env.NETWORK_LIMIT.limit({ key: network })).success,
	ask: async (question) => await exports.Rooms.getByName(OBJECT).ask(question),
};

export default {
	async fetch(request): Promise<Response> {
		return await respond(request, request.headers.get("CF-Connecting-IP") ?? "", keeper);
	},
} satisfies ExportedHandler;
