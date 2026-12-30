import type { IncomingMessage, ServerResponse } from "node:http";
import type { Plugin } from "vite";
import { liveIndexPage } from "./livelinks.ts";
import { makeScenarioServer, parseScenario, SCENARIOS, SLOW_MS } from "./scenarios.ts";
import type { MockServer } from "./server.ts";

export const DEV_TOKEN = "dev";

export interface MockPluginOptions {
  nodes: number;
  sizeSpread: number;
  scanMs: number;
  rootPath: string;
  /** The scenario of the token "dev". */
  scenario: string;
}

/**
 * Serves the mock API under /api/ on the Vite dev server. Not part of the build. The token picks a
 * scenario (mock/scenarios.ts): each token has its own server, made at its first request.
 * GET /__mock/scenarios lists them; POST /__mock/reset starts every scenario again.
 */
export function mockApi(options: MockPluginOptions): Plugin {
  const servers = new Map<string, { server: MockServer; slow: boolean }>();
  const serverFor = (token: string | undefined) => {
    const key = token && parseScenario(token) ? token : DEV_TOKEN;
    let entry = servers.get(key);
    if (!entry) {
      const parsed = key === DEV_TOKEN ? parseScenario(options.scenario) : parseScenario(key)!;
      if (!parsed) throw new Error(`MOCK_SCENARIO: no scenario '${options.scenario}'`);
      const server = makeScenarioServer(
        parsed.name,
        {
          token: key,
          rootPath: options.rootPath,
          nodes: options.nodes,
          sizeSpread: options.sizeSpread,
          scanMs: options.scanMs,
          onReveal: (path) => console.log(`[mock] reveal in Finder: ${path}`),
        },
        parsed.speed,
      );
      entry = { server, slow: parsed.slow };
      servers.set(key, entry);
    }
    return entry;
  };
  return {
    name: "maior-mock-api",
    apply: "serve",
    configureServer(dev) {
      dev.middlewares.use((req: IncomingMessage, res: ServerResponse, next: () => void) => {
        if (req.url === "/__mock/scenarios") {
          res.setHeader("Content-Type", "application/json");
          return res.end(JSON.stringify(Object.fromEntries(Object.entries(SCENARIOS).map(([k, v]) => [k, v.description]))));
        }
        if (req.url === "/__mock/reset" && req.method === "POST") {
          servers.clear();
          res.statusCode = 204;
          return res.end();
        }
        // The live map: ready links, and a link that starts its scenario again.
        if (req.url === "/__mock/livemap") {
          res.setHeader("Content-Type", "text/html; charset=utf-8");
          return res.end(liveIndexPage());
        }
        if (req.url?.startsWith("/__mock/restart?")) {
          const to = new URL(req.url, "http://mock").searchParams.get("to") ?? "/";
          const page = new URL(to, "http://mock");
          const token = page.searchParams.get("token");
          if (token) servers.delete(token);
          res.statusCode = 302;
          res.setHeader("Location", page.pathname + page.search);
          return res.end();
        }
        if (!req.url?.startsWith("/api/")) return next();
        const headers: Record<string, string | undefined> = {};
        for (const [key, value] of Object.entries(req.headers)) headers[key] = Array.isArray(value) ? value[0] : value;
        const { server, slow } = serverFor(headers["x-maior-token"]);
        const answer = () => {
          const result = server.handle({ method: req.method ?? "GET", url: req.url!, headers });
          if (result.status === 0) return req.socket.destroy();
          res.statusCode = result.status;
          if (result.body === undefined) return res.end();
          res.setHeader("Content-Type", "application/json");
          res.end(JSON.stringify(result.body));
        };
        if (slow) setTimeout(answer, SLOW_MS);
        else answer();
      });
      dev.httpServer?.once("listening", () => {
        console.log(`[mock] open the page with ?token=${DEV_TOKEN} (${options.nodes} nodes, scan ${options.scanMs} ms)`);
        console.log(`[mock] scenarios (?token=<name>, add +slow for slow answers): ${Object.keys(SCENARIOS).join(", ")}`);
      });
    },
  };
}
