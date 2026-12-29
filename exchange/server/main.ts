import { Relay } from "./relay.ts";
import { serve } from "./server.ts";

/** Megabits a second for all relayed visits together. Empty for no cap, and 0 for no relay. */
const cap = process.env["RELAY_MBIT"]?.trim() || "Infinity";
const mbit = Number(cap);
if (Number.isNaN(mbit) || mbit < 0) {
	console.error(`RELAY_MBIT has to be a number, not "${cap}".`);
	process.exit(1);
}

/** Another port, if something else on the computer has the usual one. */
const wanted = Number(process.env["PORT"]?.trim() || "8787");
if (!Number.isInteger(wanted) || wanted < 1 || wanted > 65_535) {
	console.error(`PORT has to be a port, not "${process.env["PORT"]}".`);
	process.exit(1);
}
/** Computers ask it directly, without HTTPS and a proxy. */
const plain = process.env["PLAIN_HTTP"]?.trim() === "1";

const relay = mbit === 0 ? undefined : new Relay(mbit);
const { port, stunPort } = await serve(wanted, 3478, relay, plain);
const carries = mbit === Infinity ? "without a cap" : `up to ${mbit} Mbit/s`;
console.log(`The exchange listens on ${port}, and for STUN on ${stunPort}/udp.`);
console.log(plain ? "It answers without HTTPS." : "It needs a proxy that speaks HTTPS.");
console.log(relay ? `It relays visits ${carries}.` : "It does not relay visits.");
