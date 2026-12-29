import { bindings, defineConfig, exports } from "cf/config";
import * as entrypoint from "./src/index.ts" with { type: "cf-worker" };

export default defineConfig({
	worker: {
		name: "blooddesk-exchange",
		compatibilityDate: "2026-12-16",
		entrypoint,
		// EXCHANGE in src/code.blood. Released versions look for it there, so it has to stay.
		domains: ["exchange.blooddesk.app"],
		// Nothing may record who asked for what. `enabled` alone would only stand for the logs.
		observability: {
			logs: { enabled: false },
			traces: { enabled: false },
			issues: { enabled: false },
		},
		logpush: false,
		exports: {
			// New objects need a kind of storage, but Rooms never puts anything in it.
			Rooms: exports.durableObject({ storage: "sqlite" }),
		},
		env: {
			// One computer asks about once every two seconds. Several may share an address.
			LIMIT: bindings.rateLimit({ namespace: "4780", simple: { limit: 300, period: 60 } }),
		},
	},
});
