import type { Plugin } from "vite";
import { defineConfig } from "vitest/config";
import { mockApi } from "./mock/vite-plugin.ts";

const CSP = [
  "default-src 'none'",
  "script-src 'self'",
  "style-src 'self'",
  "connect-src 'self'",
  "img-src 'self' data:",
  "base-uri 'none'",
  "form-action 'none'",
].join("; ");

/** The built page gets a strict Content-Security-Policy; the dev server needs inline styles, so it has none. */
function contentSecurityPolicy(): Plugin {
  return {
    name: "maior-csp",
    apply: "build",
    transformIndexHtml: (html) =>
      html.replace(
        /(<meta charset="utf-8" \/>)/,
        `$1\n    <meta http-equiv="Content-Security-Policy" content="${CSP}" />`,
      ),
  };
}

/**
 * MAIOR_API=http://127.0.0.1:<port> sends /api to a running server instead
 * of the mock. The server takes only its own Host and Origin, so the proxy
 * sets them.
 */
const target = process.env.MAIOR_API;

/** PORT=<n> serves on that port and fails when it is taken (no silent move to the next one). */
const port = process.env.PORT ? { port: Number(process.env.PORT), strictPort: true } : {};

export default defineConfig({
  base: "./",
  plugins: [
    contentSecurityPolicy(),
    target
      ? null
      : mockApi({
          nodes: Number(process.env.MOCK_NODES ?? 6000),
          sizeSpread: Number(process.env.MOCK_SPREAD ?? 1),
          scanMs: Number(process.env.MOCK_SCAN_MS ?? 4000),
          rootPath: process.env.MOCK_ROOT ?? "/Users/demo",
          scenario: process.env.MOCK_SCENARIO ?? "default",
        }),
  ],
  server: target
    ? {
        ...port,
        proxy: {
          "/api": {
            target,
            changeOrigin: true,
            configure: (proxy) => {
              proxy.on("proxyReq", (req) => {
                if (req.getHeader("origin")) req.setHeader("origin", target);
              });
            },
          },
        },
      }
    : port,
  build: {
    outDir: "dist",
    emptyOutDir: true,
    sourcemap: false,
    modulePreload: false,
    cssCodeSplit: false,
    assetsInlineLimit: 0,
    rolldownOptions: {
      output: {
        entryFileNames: "app.js",
        assetFileNames: "app[extname]",
      },
    },
  },
  test: {
    environment: "node",
    include: ["tests/**/*.test.ts"],
  },
});
