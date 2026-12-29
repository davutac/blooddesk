/** Tells a computer which address and port its router shows to others (RFC 8489). */
import { isProven, PROOF } from "./key.ts";

const HEADER = 20;
/** One with a single attribute. */
const REQUEST = 0x00_01_00_24;
const MESSAGE_INTEGRITY_SHA256 = 0x00_1c_00_20;
const SIGNED = HEADER + 4;
const SUCCESS = 0x01_01;
const COOKIE = 0x21_12_a4_42;
/** Ours, from the range for everyone, and without a value: this server also carries visits. */
const RELAYS = 0xc0_bd_00_00;
const XOR_MAPPED_ADDRESS = 0x00_20_00_08;
const IPV4 = 1;

/**
 * What to answer to `request` from an IPv4 address, if anything. The only attribute BloodDesk sends is the
 * proof that it knows `key`. The answer is always shorter, so it is of no use for a flood.
 */
export function answerStun(
	request: Buffer,
	address: string,
	port: number,
	key: string,
	relays: boolean,
): Buffer | undefined {
	if (
		request.length !== SIGNED + PROOF ||
		request.readUInt32BE(0) !== REQUEST ||
		request.readUInt32BE(4) !== COOKIE ||
		request.readUInt32BE(HEADER) !== MESSAGE_INTEGRITY_SHA256 ||
		!isProven(key, request.subarray(SIGNED), request.subarray(0, HEADER))
	) {
		return undefined;
	}
	const start = HEADER + (relays ? 4 : 0);
	const answer = Buffer.alloc(start + 12);
	answer.writeUInt16BE(SUCCESS, 0);
	answer.writeUInt16BE(answer.length - HEADER, 2);
	request.copy(answer, 4, 4, HEADER);
	if (relays) {
		answer.writeUInt32BE(RELAYS, HEADER);
	}
	answer.writeUInt32BE(XOR_MAPPED_ADDRESS, start);
	answer.writeUInt16BE(IPV4, start + 4);
	answer.writeUInt16BE(port ^ (COOKIE >>> 16), start + 6);
	for (const [i, part] of address.split(".").entries()) {
		answer.writeUInt8(Number(part) ^ request.readUInt8(4 + i), start + 8 + i);
	}
	return answer;
}
