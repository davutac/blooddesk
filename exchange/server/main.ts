import { isKey } from "./key.ts";
import { serve } from "./server.ts";

/** What an app has to know to use any of this. */
const key = process.env["SERVER_KEY"]?.trim() ?? "";
if (!isKey(key)) {
	console.error("SERVER_KEY has to be 16 to 128 letters, digits or signs, without spaces.");
	process.exit(1);
}

/** Megabits a second for all relayed visits together. Empty for no cap, 0 to relay none. */
const cap = process.env["RELAY_MBIT"]?.trim() || "Infinity";
const mbit = Number(cap);
if (Number.isNaN(mbit) || mbit < 0) {
	console.error(`RELAY_MBIT has to be a number from 0, not "${cap}".`);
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

const { port, stunPort } = await serve(wanted, 3478, key, mbit, plain);
const carries = mbit === Infinity ? "without a cap" : `up to ${mbit} Mbit/s`;
console.log(`The exchange listens on ${port}, and for STUN on ${stunPort}/udp.`);
console.log(plain ? "It answers without HTTPS." : "It needs a proxy that speaks HTTPS.");
console.log(mbit > 0 ? `It relays visits ${carries}.` : "It relays no visits.");
