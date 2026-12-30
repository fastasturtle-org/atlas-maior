// Only the child process sees this temporary directory. Windows still supplies
// the other known folders, so this check exercises the Temp folder and its two child rules.
import { spawn } from "node:child_process";
import { once } from "node:events";
import { copyFileSync, mkdirSync, mkdtempSync, rmSync, writeFileSync } from "node:fs";
import { dirname, join, resolve } from "node:path";
import { createInterface } from "node:readline";
import { CTRL, launch, until } from "../../web/e2e/cdp.mjs";

function check(ok, message) {
  if (!ok) throw new Error(message);
}

check(process.platform === "win32" && process.argv.length === 4,
  "Usage on Windows: node tests/desktop/windows_rules.mjs <maior.exe> <output folder>");
const cli = resolve(process.argv[2]);
const output = resolve(process.argv[3]);
mkdirSync(output, { recursive: true });
mkdirSync("build", { recursive: true });
const home = mkdtempSync(join(resolve("build"), "Sample-"));
const root = join(home, "AppData", "Local");
const temp = join(root, "Temporary files");
const env = { ...process.env, HOME: home.replaceAll("\\", "/"), TEMP: temp, TMP: temp };
function writeFiles(directory, files) {
  for (const [file, kib] of files) {
    const path = join(directory, file);
    mkdirSync(dirname(path), { recursive: true });
    writeFileSync(path, Buffer.alloc(kib * 1024));
  }
}
writeFiles(temp, [
  ["NuGetScratch/lock/a.tmp", 1200], ["NuGetScratch/lock/b.tmp", 800],
  ["NuGetScratch/work/package.tmp", 2000], ["NuGetScratch/work/manifest.tmp", 920],
  ["MSI430A.log", 2700], ["build/compiler.tmp", 650], ["build/example.o", 1300],
  ["Project/demo.zip", 1650], ["Project/export.tmp", 420], ["Project/MSI24.log", 256],
  ["other.log", 712], ["ext4.vhdx", 420],
]);
writeFiles(root, [
  ["npm-cache/_cacache/cache.bin", 580], ["Docker/wsl/disk/docker_data.vhdx", 1050],
  ["JetBrains/IntelliJIdea2027.1/index/files.dat", 2100], ["JetBrains/IntelliJIdea2027.1/log/idea.log", 620],
  ["JetBrains/Toolbox/logs/toolbox.log", 1560],
  ["JetBrains/IntelliJServer/workspaces/0123456789abcdef/a.bin", 2900],
  ["JetBrains/IntelliJServer/workspaces/0123456789abcdef/b.bin", 1550],
  ["JetBrains/IntelliJServer/workspaces/demo-project/c.bin", 1840],
  ["JetBrains/IntelliJServer/workspaces/demo-project/d.bin", 740],
  ["JetBrains/IntelliJServer/instances/0123456789abcdef/local.bin", 1790],
]);

const server = spawn(cli, ["serve", "--desktop", "--no-cache", "--", root], {
  env, windowsHide: true, stdio: ["pipe", "pipe", "ignore"],
});
const exited = once(server, "exit");
const lines = createInterface({ input: server.stdout });
const limit = setTimeout(() => server.kill(), 60000);
let page;
try {
  const [line] = await Promise.race([once(lines, "line"), exited.then(() => [])]);
  check(line, "Missing desktop startup event");
  const ready = JSON.parse(line);
  check(ready.event === "ready" && /^http:\/\/127\.0\.0\.1:\d+\/#token=[A-Za-z0-9_-]{32,256}$/.test(ready.url),
    "Unexpected desktop event or URL");
  const url = new URL(ready.url);
  const token = new URLSearchParams(url.hash.slice(1)).get("token");
  const request = async (path, method = "GET") => {
    const response = await fetch(url.origin + "/api/v1/" + path, { method, headers: { "X-Maior-Token": token } });
    check(response.ok, path.split("?")[0] + " returned " + response.status);
    return response.json();
  };
  page = await launch({ w: 1280, h: 800, reduced: true, dark: false });
  await page.nav(ready.url);
  check(await page.waitReady(15000), "The embedded map did not load");
  const status = await request("status");
  check(status.review_enabled && !status.delete_enabled, "Expected review-only session");
  const matches = await request("rules/places?group=windows");
  const working = matches.items.find(item => item.rule.id === "windows/user-temp");
  const folder = matches.items.find(item => item.rule.id === "windows/nuget-scratch");
  const log = matches.items.find(item => item.rule.id === "windows/installer-log");
  check(matches.total === 3 && working?.name === "Temporary files" && working.path === temp.replaceAll("\\", "/") &&
    folder?.name === "NuGetScratch" && log?.name === "MSI430A.log" &&
    matches.items.every(item => item.rule.source === "builtin"), "Wrong Windows matches");
  const openMatches = async () => {
    await page.key("k", { modifiers: CTRL });
    check(await until(() => page.visible(".commands-input"), { timeout: 3000 }), "Missing palette");
    await page.type("Show recognized items");
    await page.key("Enter");
    check(await until(() => page.visible("#matches-root .match-go"), { timeout: 5000 }), "Missing results");
  };
  const selectMatch = async item => {
    await openMatches();
    const row = JSON.stringify('#matches-root .match-go[data-key="item-' + item.id + '"]');
    check(await until(() => page.js('document.querySelector(' + row + ')?.innerText.includes(' +
      JSON.stringify(item.rule.title) + ')'), { timeout: 4000 }), "Missing rule in recognized items");
    check(await page.js('document.querySelector(' + row + ').title === ' +
      JSON.stringify(item.path.replaceAll("/", "\\"))), "A Windows match needs its native path");
    await page.js('document.querySelector(' + row + ').click()');
    check(await until(() => page.js('document.querySelector(".whatis-title")?.textContent.includes(' +
      JSON.stringify(item.rule.title) + ')'), { timeout: 4000 }), "Missing item explanation");
  };
  await selectMatch(working);
  check(await page.js('document.querySelector(".place-name")?.title === ' + JSON.stringify(temp)),
    "The Temp description replaced the actual path");
  await page.styled();
  await page.shot(join(output, "temp.png"));
  // Keep the generated label and map together for review without exposing
  // the machine-specific prefix in the masthead or path line.
  const body = await page.rect("#body");
  await page.shot(join(output, "temp-detail.png"), {
    x: body.x, y: Math.ceil(body.y), width: body.w, height: Math.floor(body.h) - 1,
  });
  await selectMatch(folder);
  await page.js('document.querySelector(".whatis-more").click()');
  check(await page.visible(".whatis-popover") &&
    await page.js('document.querySelector(".whatis-popover")?.textContent.includes(' + JSON.stringify(folder.rule.explain) + ')'),
    "Missing full NuGet explanation");
  await page.styled();
  await page.shot(join(output, "map.png"));
  await page.key("Escape");
  await page.viewport(390, 844);
  await page.send("Emulation.setEmulatedMedia", { features: [{ name: "prefers-color-scheme", value: "dark" }] });
  await openMatches();
  await page.styled();
  check(await page.js('document.querySelector(".match-scope").title === ' + JSON.stringify(temp)),
    "Wrong Windows folder spelling in the recognized list");
  const first = JSON.stringify('#matches-root .match-go[data-key="item-' + working.id + '"] .match-path');
  check(await page.js('document.querySelector(' + first + ')?.textContent === ' + JSON.stringify(working.name + "\\")),
    "The recognized folder should not repeat its own full path");
  await page.shot(join(output, "recognized.png"));
  const rows = await page.rect("#matches-root .match-body");
  await page.shot(join(output, "temp-items.png"), { x: rows.x, y: rows.y, width: rows.w, height: rows.h });

  const child = await request("resolve?path=" + encodeURIComponent(folder.path + "/lock"));
  const edit = async (action, id) => {
    const list = await request("set");
    return request("set/" + action + "?id=" + id + "&scan=" + matches.scan_id + "&revision=" + list.revision, "POST");
  };
  await edit("add", folder.id);
  await edit("keep", child.id);
  const before = await request("set");
  for (const match of [working, folder]) {
    for (const off of [1, 0]) {
      const changed = await request("rules/rule?rule=" + encodeURIComponent(match.rule.id) + "&off=" + off, "POST");
      check(await until(async () => {
        const current = await request("rules/groups");
        const rule = current.groups.flatMap(group => group.rules).find(item => item.id === match.rule.id);
        return current.current && current.revision >= changed.revision &&
          rule?.off === Boolean(off) && rule.places === 1 - off;
      }, { timeout: 5000 }), "Missing updated rule results");
      const after = await request("set");
      const access = await request("status");
      check(access.review_enabled && !access.delete_enabled && after.revision === before.revision &&
        after.members.length === 1 && after.members[0].id === folder.id &&
        after.kept === 1 && after.members[0].kept[0].id === child.id, "A rule edit changed review or permissions");
      check((after.members[0].rule?.id === folder.rule.id) === (match === working || !off),
        "The NuGet explanation did not follow its own setting");
    }
  }
  // The fake Local folder under HOME was ignored. Preview the same TOML as a user
  // group to map the generated JetBrains files without touching a real profile.
  const config = join(home, ".config/maior/rules");
  mkdirSync(config, { recursive: true });
  copyFileSync("src/rules/builtin/windows.toml", join(config, "windows.toml"));
  const reload = await request("rules/reload", "POST");
  check(await until(async () => {
    const current = await request("rules/groups");
    const windows = current.groups.find(group => group.id === "windows");
    return current.current && current.revision >= reload.revision && windows?.replaces_builtin;
  }, { timeout: 5000 }), "Missing synthetic user group");
  const preview = await request("rules/places?group=windows");
  const workspace = preview.items.find(item => item.rule.id === "windows/intellij-workspace");
  check(workspace?.rule.source === "user" && workspace.name === "0123456789abcdef" &&
    workspace.entity?.name === "IntelliJ Server workspace", "Missing workspace caption");
  await page.viewport(1280, 800);
  await page.nav(ready.url);
  check(await page.waitReady(15000), "The preview did not load");
  const path = matches.folder.path + "/JetBrains/IntelliJServer/workspaces";
  const expectedTitle = join(root, "JetBrains", "IntelliJServer", "workspaces");
  check(path === expectedTitle.replaceAll("\\", "/"), "Expected the generated workspace path with forward slashes in the API");
  await page.js("location.hash = " + JSON.stringify(path));
  let title;
  const opened = await until(async () => {
    title = await page.js('document.querySelector("#place .place-name")?.title');
    return title === expectedTitle;
  }, { timeout: 4000 });
  if (!opened) {
    const reason = typeof title !== "string" || !title ? "missing title"
      : title.includes("/") ? "path still uses forward slashes" : "different folder";
    throw new Error("Unexpected Windows workspace title (" + reason + ")");
  }
  check(await page.waitReady(4000), "The workspace map did not settle");
  check(await page.js('document.querySelector("#list")?.innerText.includes("IntelliJ Server workspace") && ' +
    'document.querySelector("#list")?.innerText.includes("demo-project")'), "The two workspace names merged");
  await page.shot(join(output, "workspace.png"));
  check(page.takeErrors().length === 0, "The page reported a browser error");
  console.log("ok: Windows Temp matches, unchanged review mark and exclusion, synthetic user group");
} finally {
  server.stdin.end();
  await page?.close();
  await exited;
  clearTimeout(limit);
  rmSync(home, { recursive: true, force: true, maxRetries: 10 });
}
