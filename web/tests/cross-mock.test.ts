import { describe, expect, it } from "vitest";
import { makeServer } from "./helpers.ts";

describe("the mock server marks the folders that were not entered", () => {
  it("in the status, the children and the node", async () => {
    const { server, api } = makeServer({ tree: { notEntered: ["work", "Library/Volumes/Backup's Disk"] } });
    server.finishScan();
    const s = await api.status();
    expect(s.ready!.notEntered!.count).toBe(2);
    const paths = s.ready!.notEntered!.items.map((i) => i.path);
    expect(paths).toEqual([...paths].sort());
    const work = s.ready!.notEntered!.items.find((i) => i.path.endsWith("/work"))!;
    api.pinScan(s.scanId);
    const info = await api.node(work.id);
    expect(info.notEntered).toBe(true);
    expect(info.allocated).toBe(0);
    expect(info.deletable).toBe(false);
    expect(info.protected).toBe("a mount point of another file system");
    const children = await api.children(0, 0, 1000);
    expect(children.items.find((c) => c.id === work.id)!.notEntered).toBe(true);
    expect(children.items.filter((c) => c.notEntered).length).toBe(1);
  });
});
