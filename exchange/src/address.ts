/** Who asks, as far as the limits care. */
export interface Origin {
	/** One IPv4 address, or an IPv6 /64: a single connection has all of it. */
	source: string;
	/** The neighbourhood: an IPv4 /24, or an IPv6 /48, which one customer may have to themselves. */
	network: string;
}

export function originOf(address: string): Origin {
	if (!address.includes(":")) {
		return { source: address, network: address.split(".").slice(0, 3).join(".") };
	}
	// `::` stands for as many zeros as are missing.
	const [head = [], tail = []] = address.split("::").map((part) => part.split(":").filter(Boolean));
	const zeros = Array.from({ length: Math.max(0, 8 - head.length - tail.length) }, () => "0");
	const groups = [...head, ...zeros, ...tail].map((group) =>
		Number.parseInt(group, 16).toString(16),
	);
	return { source: groups.slice(0, 4).join(":"), network: groups.slice(0, 3).join(":") };
}
