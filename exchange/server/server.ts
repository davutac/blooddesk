/**
 * The exchange on a computer of one's own, with what stun.cloudflare.com does for ours. It expects a
 * reverse proxy in front of it that speaks HTTPS and says who asks. It never logs who that was.
 */
import { timingSafeEqual } from "node:crypto";
import { createSocket } from "node:dgram";
import { once } from "node:events";
import type { IncomingMessage } from "node:http";
import { createServer } from "node:http";
import type { AddressInfo } from "node:net";

import type { Keeper } from "../src/request.ts";
import { LONGEST, respond } from "../src/request.ts";
import { Counter, RoomList } from "../src/rooms.ts";
import type { Packet, Relay } from "./relay.ts";
import { answerStun } from "./stun.ts";

/** What SOURCE_LIMIT and NETWORK_LIMIT are in cloudflare.config.ts. */
const PER_SOURCE = 1200;
const PER_NETWORK = 12_000;
/** A request is one small packet. */
const TIMEOUT_MS = 10_000;
const SWEEP_MS = 5000;
/** Room for the many packets of one picture. The system may give less. */
const BUFFER = 4 * 1024 * 1024;

export interface Running {
	port: number;
	stunPort: number;
	stop: () => Promise<void>;
}

/** The last one of a list, which the proxy itself has added. Whatever is before that, anyone can claim. */
function lastOf(request: IncomingMessage, header: string): string | undefined {
	return [request.headers[header] ?? []].flat().join(",").split(",").at(-1)?.trim();
}

/** Who asks. IPv4 may come in the form it has on a socket for both. Without a proxy, a header is only a claim. */
function addressOf(request: IncomingMessage, plain: boolean): string {
	const claimed = plain ? undefined : lastOf(request, "x-forwarded-for");
	const address = claimed || (request.socket.remoteAddress ?? "");
	return address.replace(/^::ffff:(?=\d+\.)/iu, "");
}

/** The start of the body, enough to see when it is too long. */
async function readStart(request: IncomingMessage): Promise<Buffer<ArrayBuffer>> {
	const chunks: Array<Buffer> = [];
	let length = 0;
	const all: AsyncIterable<Buffer> = request.iterator({ destroyOnReturn: false });
	for await (const chunk of all) {
		chunks.push(chunk);
		length += chunk.length;
		if (length > LONGEST) {
			break;
		}
	}
	// Whoever sends more has to get rid of it before they listen to the answer.
	request.resume();
	return Buffer.concat(chunks);
}

async function toRequest(request: IncomingMessage): Promise<Request> {
	const { method = "GET", headers, url = "/" } = request;
	const scheme = lastOf(request, "x-forwarded-proto") === "https" ? "https" : "http";
	const body = await readStart(request);
	return new Request(`${scheme}://${headers.host ?? "unknown"}${url}`, {
		method,
		headers: { "Content-Type": headers["content-type"] ?? "" },
		...(method !== "GET" && method !== "HEAD" && { body }),
	});
}

/** A packet that does not get out is lost, like any may be. Nothing of that kind may end the server. */
function ignore(): void {}

/** What to send because of a packet, if anything. */
export function carry(
	data: Buffer,
	address: string,
	port: number,
	relay?: Relay,
): Packet | undefined {
	// Anyone can make up a packet from port 0, but nothing can be sent there.
	if (port === 0) {
		return undefined;
	}
	const answer = answerStun(data, address, port, relay !== undefined);
	return answer ? { data: answer, address, port } : relay?.take(data, address, port);
}

/**
 * Port 0 takes any that is free. Without a `relay`, it only introduces computers. With `plain`, computers
 * ask it directly and without HTTPS, and not through a proxy.
 */
export async function serve(
	port: number,
	stunPort: number,
	relay?: Relay,
	plain = false,
): Promise<Running> {
	const rooms = new RoomList(timingSafeEqual);
	const all = new Counter(PER_SOURCE, PER_NETWORK);
	const keeper: Keeper = {
		admits: (origin) => all.allows(origin),
		ask: (question) => rooms.ask(question),
		plain,
	};

	const http = createServer({ requestTimeout: TIMEOUT_MS }, (request, response) => {
		const answer = async (): Promise<void> => {
			const answered = await respond(await toRequest(request), addressOf(request, plain), keeper);
			response.writeHead(answered.status, Object.fromEntries(answered.headers));
			response.end(new Uint8Array(await answered.arrayBuffer()));
		};
		answer().catch(() => {
			// Not even a request, or whoever asked is gone.
			response.destroy();
		});
	});
	http.on("error", ignore);
	http.listen(port);

	const stun = createSocket({ type: "udp4", recvBufferSize: BUFFER, sendBufferSize: BUFFER });
	stun.on("error", ignore);
	stun.on("message", (message, { address, port: from }) => {
		const next = carry(message, address, from, relay);
		if (next) {
			stun.send(next.data, next.port, next.address, ignore);
		}
	});
	// Nobody may ask for days, and it should not remember them for that long.
	const sweeping = setInterval(() => {
		relay?.sweep();
		rooms.sweep();
		all.sweep();
	}, SWEEP_MS);
	stun.bind(stunPort);

	await Promise.all([once(http, "listening"), once(stun, "listening")]);
	return {
		// oxlint-disable-next-line typescript/no-unsafe-type-assertion -- It listens on a port, not a pipe.
		port: (http.address() as AddressInfo).port,
		stunPort: stun.address().port,
		stop: async () => {
			clearInterval(sweeping);
			stun.close();
			http.close();
			http.closeAllConnections();
			await once(http, "close");
		},
	};
}
