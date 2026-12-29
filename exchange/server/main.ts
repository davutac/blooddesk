import { Relay } from "./relay.ts";
import { serve } from "./server.ts";

/** Megabits a second for all relayed visits together. Empty for no cap, and 0 for no relay. */
const cap = process.env["RELAY_MBIT"]?.trim() || "Infinity";
const mbit = Number(cap);
if (Number.isNaN(mbit) || mbit < 0) {
	console.error(`RELAY_MBIT has to be a number, not "${cap}".`);
	process.exit(1);
}

const relay = mbit === 0 ? undefined : new Relay(mbit);
const { port, stunPort } = await serve(8787, 3478, relay);
const carries = mbit === Infinity ? "without a cap" : `up to ${mbit} Mbit/s`;
console.log(`The exchange listens on ${port}, and for STUN on ${stunPort}/udp.`);
console.log(relay ? `It relays visits ${carries}.` : "It does not relay visits.");
