import { cloudflareTest } from "@cloudflare/vitest-plugin";
import { defineConfig } from "vite-plus";

const ON_NODE = "server/server.test.ts";

export default defineConfig({
	test: {
		projects: [
			{
				plugins: [cloudflareTest({ config: true })],
				test: { name: "cloudflare", include: ["test/*.test.ts"] },
			},
			{ test: { name: "node", include: [ON_NODE] } },
		],
	},
});
