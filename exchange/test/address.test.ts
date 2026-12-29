import { expect, it } from "vite-plus/test";

import { originOf } from "../src/address.ts";

it("counts one connection as one, whatever address it picks", () => {
	expect(originOf("203.0.113.7")).toEqual({ source: "203.0.113.7", network: "203.0.113" });
	const home = { source: "2001:db8:12:34", network: "2001:db8:12" };
	for (const address of [
		"2001:db8:12:34::1",
		"2001:db8:12:34:ffff:1:2:3",
		"2001:0DB8:0012:0034::",
		"2001:db8:12:34:0:0:0:9",
	]) {
		expect(originOf(address)).toEqual(home);
	}
	expect(originOf("2001:db8:12:35::1")).toEqual({ ...home, source: "2001:db8:12:35" });
	expect(originOf("2a06:98c0:3600::103").source).toBe("2a06:98c0:3600:0");
	expect(originOf("2001::4:5:6:7:8").source).toBe("2001:0:0:4");
	expect(originOf("::1").source).toBe("0:0:0:0");
	expect(originOf("2001:db8::").source).toBe("2001:db8:0:0");
	expect(originOf("")).toEqual({ source: "", network: "" });
});
