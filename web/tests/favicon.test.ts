import { existsSync, readFileSync } from "node:fs";
import { join } from "node:path";
import { describe, expect, it } from "vitest";

const web = join(__dirname, "..");

function iconLinks(): { href: string; type: string | null; sizes: string | null }[] {
  const html = readFileSync(join(web, "index.html"), "utf8");
  return [...html.matchAll(/<link rel="icon"([^>]*)\/>/g)].map((m) => {
    const attr = (name: string) => new RegExp(`${name}="([^"]*)"`).exec(m[1]!)?.[1] ?? null;
    return { href: attr("href")!, type: attr("type"), sizes: attr("sizes") };
  });
}

/** Width of each image of an ICO file whose images are PNG files. */
function icoSizes(bytes: Buffer): number[] {
  expect(bytes.readUInt16LE(0)).toBe(0);
  expect(bytes.readUInt16LE(2)).toBe(1);
  const sizes: number[] = [];
  for (let i = 0; i < bytes.readUInt16LE(4); i++) {
    const entry = 6 + 16 * i;
    const offset = bytes.readUInt32LE(entry + 12);
    expect(bytes.subarray(offset, offset + 4).toString("latin1")).toBe("\x89PNG");
    sizes.push(bytes[entry] || 256);
  }
  return sizes;
}

describe("page icon", () => {
  it("has links to the icon files of public/", () => {
    const links = iconLinks();
    expect(links.map((l) => l.href)).toEqual(["/favicon.ico", "/favicon-32.png"]);
    for (const link of links) expect(existsSync(join(web, "public", link.href))).toBe(true);
    expect(links[0]!.sizes).toBe("16x16 32x32 48x48");
    expect(links[1]).toMatchObject({ type: "image/png", sizes: "32x32" });
  });

  it("favicon.ico holds the 16, 32 and 48 px drawings", () => {
    expect(icoSizes(readFileSync(join(web, "public/favicon.ico")))).toEqual([16, 32, 48]);
  });

  it("favicon-32.png is 32 x 32", () => {
    const png = readFileSync(join(web, "public/favicon-32.png"));
    expect(png.subarray(12, 16).toString("latin1")).toBe("IHDR");
    expect([png.readUInt32BE(16), png.readUInt32BE(20)]).toEqual([32, 32]);
  });
});
