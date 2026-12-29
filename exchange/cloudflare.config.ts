import { bindings, defineConfig, exports } from "cf/config";
import * as entrypoint from "./src/index.ts" with { type: "cf-worker" };

export default defineConfig({
	worker: {
		name: "blooddesk-exchange",
		compatibilityDate: "2026-12-16",
		entrypoint,
		// EXCHANGE in src/code.blood. Released versions look for it there, so it has to stay.
		domains: ["exchange.blooddesk.app"],
		// No second way in, around the rules of that domain.
		workersDev: false,
		previewUrls: false,
		// Nothing here may record who asked for what. `enabled` alone would only stand for the logs.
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
			// Enough for every room that one source or network may have in src/index.ts: per minute, a
			// host asks 30 times and a visitor 20 times.
			SOURCE_LIMIT: bindings.rateLimit({
				namespace: "4780",
				simple: { limit: 1200, period: 60 },
			}),
			NETWORK_LIMIT: bindings.rateLimit({
				namespace: "4781",
				simple: { limit: 12_000, period: 60 },
			}),
		},
	},
});
