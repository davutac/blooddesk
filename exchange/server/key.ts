/** The owner's key. The server does nothing for those who do not know it, and nobody ever sends it here. */
import { createHmac, timingSafeEqual } from "node:crypto";

/** How long a proof is. */
export const PROOF = 32;
/** Anyone who sees a proof can try keys on it, so a short one is no use. The app takes the same ones. */
const KEY = /^[!-~]{16,128}$/u;

export function isKey(text: string): boolean {
	return KEY.test(text);
}

/** What shows that whoever says `said` knows `key`. */
export function prove(key: string, ...said: Array<Uint8Array | string>): Buffer {
	const mac = createHmac("sha256", key);
	for (const part of said) {
		mac.update(part);
	}
	return mac.digest();
}

export function isProven(
	key: string,
	proof: Uint8Array,
	...said: Array<Uint8Array | string>
): boolean {
	return proof.length === PROOF && timingSafeEqual(prove(key, ...said), proof);
}
