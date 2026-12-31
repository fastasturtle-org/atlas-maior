import type { AppState } from "../state/app-state.ts";
import { changed, type Store } from "../state/store.ts";
import { formatFigure } from "../format/format.ts";
import { isInside } from "../format/paths.ts";
import type { ReadyScan } from "../api/types.ts";
import { placeState } from "../model/setstate.ts";
import { el, setText } from "./dom.ts";
import { diskModel } from "./placemodel.ts";

/** Marks inside this folder include members below it, or a marked ancestor less its exclusions. */
export function markedHere(state: AppState): number {
  const { current, deleteSet: set, sheet } = state;
  if (!set?.present) return 0;
  if (sheet === "set" || !current?.ancestors.length) return set.allocated;
  const place = placeState(set, current.path);
  if (!place.decider) return place.inside?.bytes ?? 0;
  if (place.sign === "kept") return 0;
  const member = set.members.find((m) => m.entry === place.decider!.entry);
  if (!member || member.id === null) return 0;
  if (place.own) return member.allocated;
  const prefix = current.path + "/";
  const kept = member.kept.reduce((n, k) => k.id !== null && k.path.startsWith(prefix) ? n + k.allocated : n, 0);
  return Math.max(0, current.allocated - kept);
}

/** The disk bar belongs to the scan root. A nested mount is already in its parent's total. */
export function externalBytes(path: string, bytes: number, mounts: ReadyScan["crossedMounts"]): number {
  if (!mounts?.length || bytes === 0) return 0;
  let total = 0;
  for (const mount of mounts) {
    if (isInside(path, mount.path)) return bytes;
    if (!isInside(mount.path, path)) continue;
    if (mounts.some((outer) => outer.path !== mount.path && isInside(mount.path, outer.path))) continue;
    total += mount.allocated;
  }
  return Math.min(total, bytes);
}

/** The visible folder owns its share even while the selection and pointer move. */
export function mountFreeSpace(box: HTMLElement, store: Store<AppState>, sheetHead?: HTMLElement): void {
  // On a phone the bottom sheet takes the place of the status bar.
  const home = box.parentElement;
  const next = box.nextElementSibling;
  const place = (state: AppState) => {
    if (sheetHead && state.shell === "sheet") sheetHead.append(box);
    else if (home && box.parentElement !== home) home.insertBefore(box, next?.parentElement === home ? next : null);
  };
  place(store.get());
  const map = el("i", { class: "is-map" });
  const other = el("i", { class: "is-other" });
  const free = el("i", { class: "is-free" });
  const mapSize = el("b");
  const otherSize = el("b");
  const freeSize = el("b");
  const total = el("b");
  const heading = el("span", { text: "Disk space " });
  const extra = el("span", { class: "disk-extra", attrs: { hidden: "" } });
  const afterSize = el("b");
  const after = el("span", { class: "after-text" }, "after deleting ", afterSize);
  box.replaceChildren(
    el("span", { class: "disk-head" }, el("span", { class: "disk-heading" }, heading, total), extra, after),
    el("span", { class: "disk-bar", attrs: { "aria-hidden": "true" } }, map, other, free),
    el("span", { class: "disk-figures" },
      el("span", { class: "map-text" }, "On map ", mapSize),
      el("span", { class: "other-text", title: "Used space outside this map, including unreadable files and file system data" }, "Other ", otherSize),
      el("span", { class: "free-text" }, "Free ", freeSize),
    ),
  );
  const render = (state: AppState) => {
    const { status, current, deleteSet, sheet } = state;
    const root = status?.ready?.allocated ?? 0;
    const marked = deleteSet?.present ? deleteSet.allocated : 0;
    // Sheet II has its own map, either the whole scan or just the set.
    const onlyMarked = sheet === "set" && !!state.layout?.set;
    const shown = sheet === "set" ? (onlyMarked ? marked : root) : (current?.allocated ?? root);
    const path = sheet === "disk" && current ? current.path : status?.rootPath ?? "";
    const outsideDisk = onlyMarked ? 0 : externalBytes(path, shown, status?.ready?.crossedMounts);
    const model = diskModel(status, shown - outsideDisk, marked);
    box.hidden = !model || state.phase === "no-token";
    if (!model || box.hidden) return;
    const capacity = status!.volume!.total;
    const inside = Math.min(model.place, model.set, markedHere(state) / capacity);
    const outside = Math.min(model.other, model.set - inside);
    const shared = status?.ready?.sharedClones;
    const links = deleteSet?.hardLinks;
    const split = outsideDisk > 0;
    setText(heading, split ? "Root disk " : "Disk space ");
    extra.hidden = !split;
    const extraText = split ? `+ ${formatFigure(outsideDisk)} on other disks` : "";
    setText(extra, extraText);
    box.title = (split ? `Root disk · ${model.title} · ${extraText}` : model.title) + (links
      ? ". Marked items include hard links. A file still takes up space while another name points to it."
      : shared ? ". Full APFS clones share their size on this map. Deleting one may free no space." : "");
    box.setAttribute("aria-label", box.title);
    for (const [part, share, hatch] of [
      [map, model.place, inside],
      [other, model.other, outside],
      [free, model.free, 0],
    ] as const) {
      part.style.setProperty("--share", String(share));
      part.style.setProperty("--marked", share ? String(hatch / share) : "0");
      part.classList.toggle("is-zero", share === 0);
    }
    setText(mapSize, formatFigure(model.place * capacity));
    setText(otherSize, formatFigure(model.other * capacity));
    setText(freeSize, model.freeText);
    setText(total, model.totalText);
    after.hidden = split || !!links || !!shared || model.set <= 0 || (status?.reviewEnabled === true && !status.deleteEnabled);
    setText(afterSize, after.hidden ? "" : formatFigure((model.free + model.set) * capacity));
  };
  store.subscribe((state, prev) => {
    if (state.shell !== prev.shell) place(state);
    if (changed(state, prev, "status", "deleteSet", "current", "phase", "sheet") || !!state.layout?.set !== !!prev.layout?.set) render(state);
  });
  render(store.get());
}
