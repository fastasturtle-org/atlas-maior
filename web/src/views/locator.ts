import type { Controller } from "../app/controller.ts";
import { fitPath, LEADER_ACROSS, LEADER_SHOULDER, placeCallouts, type PieceKind } from "../model/pathfit.ts";
import {
  keepsChain,
  locatorModel,
  locatorSubject,
  subjectLine,
  type LocatorAct,
  type LocatorModel,
  type LocatorSubject,
  type LocatorTag,
} from "../model/locator.ts";
import { hostName, type AppState } from "../state/app-state.ts";
import { pageTitle } from "../model/hosts.ts";
import { nativePath } from "../model/platform.ts";
import { changed, type Store } from "../state/store.ts";
import { el } from "./dom.ts";
import { formatFigure } from "../format/format.ts";
import { nodeName } from "../format/names.ts";
import type { NodeSizes } from "./nodesizes.ts";
import { signClass } from "./setsign.ts";

/** Keep the path steady while the pointer crosses the edge between blocks. */
const HOVER_GRACE_MS = 80;
const PICK_DIR = "Click to select, double click to open";
const PICK_FILE = "Click to select";
/** The separator padding on each side and the letter spacing of the tight fit, in em (as in layout.css). */
const SEP_PAD = 0.15;
const SEP_TIGHT = 0.08;
const TIGHT_LETTERS = -0.015;
/** The callouts: the least gap between two titles, the room of the rule from the glyphs, and the half height of the band that the pointer finds the rule in. */
const CALLOUT_GAP = 10;
const RULE_CLEAR = 2.5;
const RULE_HIT = 2.5;

const SVG = "http://www.w3.org/2000/svg";

/** A coordinate on the middle of a device pixel row at 2x, so a hairline of 0.5 px is sharp. */
const sharp = (v: number) => Math.floor(v * 2) / 2 + 0.25;
const r2 = (v: number) => Math.round(v * 100) / 100;

/**
 * The path line at the top: the item under the pointer while the pointer is
 * on the map, else the selection, else the shown folder. On the way from the
 * map to the line and in it, the line keeps its chain (see keepsChain), so its
 * folders can be reached. A folder above the
 * shown one opens on a click; a folder or item in the shown folder is selected
 * (and outlined on the map under the pointer), a double click enters it. With
 * a selection on the trail the line goes on down to the item at its end, the
 * selected folder marked and the names below it quiet. One face and one size;
 * the sign of the state in the delete set goes before the path (only for an
 * item in the set or with marked places inside), the size of the selection
 * (else of the item) after it. The pointer or the focus on a level shows its
 * size (see showLevel). One line of fixed height: nothing in it moves the map.
 */
export function mountLocator(nav: HTMLElement, store: Store<AppState>, controller: Controller, sizes?: Pick<NodeSizes, "size" | "onChange">): void {
  let shown: LocatorModel | null = null;
  let shownKey = "";
  let fittedWidth = -1;
  let nameText: HTMLElement | null = null;
  // A folder above the shown one opens on one click; a node in the shown folder is selected, and a double click or Enter enters it.
  const buttonOf = (event: Event) => (event.target as Element).closest?.<HTMLElement>("button[data-id]") ?? null;
  const pick = (id: number) => controller.select(id === store.get().current?.id ? null : id, "trail");
  const enter = (button: HTMLElement) => {
    if (button.dataset.act === "select" && button.dataset.dir === "1") void controller.navigateTo(Number(button.dataset.id));
  };
  nav.addEventListener("click", (event) => {
    const button = buttonOf(event);
    if (!button) return;
    if (button.dataset.act === "go") void controller.navigateTo(Number(button.dataset.id));
    else if (event.detail <= 1) pick(Number(button.dataset.id));
  });
  nav.addEventListener("dblclick", (event) => {
    const button = buttonOf(event);
    if (button) enter(button);
  });
  nav.addEventListener("keydown", (event) => {
    const button = buttonOf(event);
    if (!button || button.dataset.act !== "select" || event.key !== "Enter") return;
    event.preventDefault();
    enter(button);
  });
  // A folder of the line under the pointer is outlined on the map, as the pointer on the map does.
  let outlined: number | null = null;
  // The pointer or the keyboard focus on a name or its rule darkens the rule; a title with no room shows with its leader, and the titles it would meet hide whole.
  let revealed: HTMLElement | null = null;
  let revealedKey: string | undefined;
  const revealKey = (key: string | undefined) => {
    revealedKey = key;
    const next = key ? nav.querySelector<HTMLElement>(`.loc-callout[data-key="${CSS.escape(key)}"]`) : null;
    if (next === revealed) return;
    revealed?.classList.remove("is-shown");
    for (const c of nav.querySelectorAll(".loc-callout.is-covered")) c.classList.remove("is-covered");
    next?.classList.add("is-shown");
    for (const k of next?.dataset.covers?.split(" ").filter(Boolean) ?? []) nav.querySelector(`.loc-callout[data-index="${k}"]`)?.classList.add("is-covered");
    revealed = next;
  };
  const keyOf = (target: EventTarget | null) => (target as Element | null)?.closest?.<HTMLElement>("[data-callout]")?.dataset.callout;
  nav.addEventListener("pointerover", (event) => {
    revealKey(keyOf(event.target));
    showLevel(levelOf(event.target));
  });
  nav.addEventListener("pointerleave", () => {
    const focused = nav.contains(document.activeElement) ? document.activeElement : null;
    revealKey(keyOf(focused));
    showLevel(levelOf(focused));
  });
  nav.addEventListener("focusin", (event) => {
    revealKey(keyOf(event.target));
    showLevel(levelOf(event.target));
  });
  nav.addEventListener("focusout", () => {
    revealKey(undefined);
    showLevel(null);
  });
  nav.addEventListener("pointerover", (event) => {
    const button = buttonOf(event);
    const id = button?.dataset.act === "select" ? Number(button.dataset.id) : null;
    if (id === outlined) return;
    if (outlined !== null && store.get().hover?.source === "list" && store.get().hover?.id === outlined) controller.clearHover();
    outlined = id !== null && id !== store.get().current?.id ? id : null;
    if (outlined !== null) controller.hoverList(outlined);
  });
  nav.addEventListener("pointerleave", () => {
    if (outlined !== null && store.get().hover?.source === "list" && store.get().hover?.id === outlined) controller.clearHover();
    outlined = null;
  });

  const path = el("span", { class: "loc-path" });
  const name = el("span", { class: "loc-name" });
  const size = el("span", { class: "loc-size" });
  const setSign = el("span", { class: "set-sign", attrs: { "aria-hidden": "true" } });
  const setPart = el("span", { class: "loc-set" }, setSign);
  // The callouts of the folders that a rule names: a rule at the name, a leader and the rule title in the room over or under the path.
  const callouts = el("span", { class: "loc-callouts", attrs: { "aria-hidden": "true" } });
  const line = el("div", { class: "locator" }, setPart, path, name, size, callouts);

  const item = (text: string, id: number | null, act: LocatorAct, isDir: boolean, cls: string) => {
    const level: Record<string, string> = id !== null ? { "data-level": String(id) } : {};
    return act !== null && id !== null
      ? el("button", {
          class: `${cls} is-link${act === "select" ? " is-pick" : ""}`,
          text,
          attrs: { type: "button", "data-id": String(id), "data-act": act, ...(isDir ? { "data-dir": "1" } : {}), ...level },
        })
      : el("span", { class: cls, text, attrs: level });
  };

  /** A folder that a rule names has its rule in the hint, with the full name. */
  const describe = (owner: HTMLElement, full: string, tag: LocatorTag | null) => {
    const hint = owner.dataset.act === "select" ? (owner.dataset.dir ? PICK_DIR : PICK_FILE) : "";
    owner.dataset.full = full;
    owner.dataset.hint = [tag?.hint, hint].filter(Boolean).join(" · ");
    owner.classList.toggle("is-named", tag !== null);
    owner.title = owner.dataset.hint;
  };

  let segTexts: HTMLElement[] = [];
  let segSteps: HTMLElement[] = [];
  let kinds: PieceKind[] = [];
  let segTags: (LocatorTag | null)[] = [];
  let nameTag: LocatorTag | null = null;
  let separator = "/";
  const draw = (model: LocatorModel) => {
    const status = store.get().status;
    separator = nativePath("/", status);
    line.dataset.mode = model.mode;
    line.title = nativePath(model.path, status);
    const below = model.segments.findIndex((sg) => sg.selected);
    segTexts = [];
    segSteps = model.segments.map((sg, i) => {
      const step = el("span", { class: "loc-step" });
      if (sg.sep) step.append(el("span", { class: "loc-sep", text: separator }));
      const displayed = nativePath(sg.text, status);
      const t = item(displayed, sg.id, sg.act, true, "loc-seg");
      t.classList.toggle("is-selected", sg.selected);
      t.classList.toggle("is-below", below >= 0 && i > below);
      describe(t, displayed, sg.tag);
      step.append(t);
      segTexts.push(t);
      return step;
    });
    segTags = model.segments.map((sg) => sg.tag);
    nameTag = model.name.tag;
    const last = model.segments.length - 1;
    kinds = model.segments.map((sg, i) => (sg.selected ? "selected" : sg.tag ? "named" : i < 2 || i === last || (below >= 0 && Math.abs(i - below) === 1) ? "fixed" : "generic"));
    path.replaceChildren(...segSteps);
    const n = model.name;
    const displayed = nativePath(n.text, status);
    const text = item(displayed, n.id, n.act, n.isDir, "loc-name-text");
    if (model.mode === "place") text.setAttribute("aria-current", "page");
    text.classList.toggle("is-selected", n.selected);
    text.classList.toggle("is-below", below >= 0);
    describe(text, displayed, n.tag);
    nameText = text;
    name.replaceChildren(n.sep ? el("span", { class: "loc-sep", text: separator }) : "", text);
    name.classList.toggle("is-dir", n.isDir);
    size.textContent = model.size;
    size.classList.toggle("is-below", below >= 0 && model.mode !== "pinned");
    setPart.hidden = model.set === null;
    if (model.set) {
      setSign.className = signClass(model.set);
      setPart.title = model.set.words;
    }
    fit();
  };

  const outer = (e: HTMLElement | null) =>
    e && !e.hidden ? e.getBoundingClientRect().width + parseFloat(getComputedStyle(e).marginLeft || "0") : 0;

  // Widths come from a canvas in the fonts of the line, so the fit needs no layout per try.
  const ruler = document.createElement("canvas").getContext("2d");
  /** Fits the line by the order of fitPath; the full names stay in the hints and in Copy path. */
  const fit = () => {
    fittedWidth = line.clientWidth;
    callouts.replaceChildren();
    line.classList.remove("is-tight");
    for (const g of path.querySelectorAll(".loc-gap")) g.remove();
    segSteps.forEach((st, i) => {
      st.hidden = false;
      segTexts[i]!.textContent = segTexts[i]!.dataset.full ?? "";
    });
    if (nameText) nameText.textContent = nameText.dataset.full ?? "";
    line.classList.remove("is-cut");
    if (fittedWidth === 0 || !ruler) return;
    const style = getComputedStyle(segTexts[0] ?? nameText ?? line);
    const px = parseFloat(style.fontSize) || 14;
    const family = style.fontFamily;
    const widthOf = (text: string, weight: number, tight: boolean) => {
      ruler.font = `${weight} ${px}px ${family}`;
      ruler.letterSpacing = tight ? `${TIGHT_LETTERS * px}px` : "0px";
      return ruler.measureText(text).width;
    };
    const sep = (tight: boolean) => widthOf(separator, 400, false) + 2 * (tight ? SEP_TIGHT : SEP_PAD) * px;
    const weightOf = (e: HTMLElement | null | undefined) => (e?.classList.contains("is-selected") ? 500 : 400);
    const lead = path.getBoundingClientRect().left - line.getBoundingClientRect().left;
    const result = fitPath({
      segments: segTexts.map((t, i) => ({ text: t.dataset.full ?? "", kind: kinds[i]! })),
      leaf: nameText?.dataset.full ?? "",
      fixed: Math.ceil(lead + outer(size)) + 2,
      available: fittedWidth,
      compact: fittedWidth < 560,
      measure: (text, i, tight) => {
        const owner = i < 0 ? nameText : segTexts[i];
        const step = i < 0 ? name : segSteps[i];
        return widthOf(text, weightOf(owner), tight) + (step?.querySelector(".loc-sep") ? sep(tight) : 0);
      },
      ellipsis: (tight) => widthOf("…", 400, tight) + sep(tight),
    });
    line.classList.toggle("is-tight", result.tight);
    line.classList.toggle("is-cut", !result.fits);
    // A shortened name has its whole name in the hint.
    const show = (e: HTMLElement, text: string) => {
      e.textContent = text;
      const full = e.dataset.full ?? "";
      e.title = [text !== full ? full : "", e.dataset.hint].filter(Boolean).join(" · ");
    };
    if (nameText) show(nameText, result.leaf);
    let gapOpen = false;
    result.segments.forEach((t, i) => {
      const st = segSteps[i]!;
      st.hidden = t === null;
      if (t !== null) {
        show(segTexts[i]!, t);
        gapOpen = false;
      } else if (!gapOpen) {
        path.insertBefore(el("span", { class: "loc-step loc-gap" }, el("span", { class: "loc-sep", text: separator }), "…"), st);
        gapOpen = true;
      }
    });
    placeCalloutLine(`${px}px ${family}`);
    showLevel(shownLevel);
  };

  /**
   * The callouts (see placeCallouts): a hairline rule exactly as wide as the
   * shown name, RULE_CLEAR under the descenders (over the capitals for a
   * title over the path); a leader at 45° from its middle away from the
   * path, a shoulder, and the rule title with its baseline on the shoulder.
   * Positions come only from the names. A callout with no room keeps its
   * rule; the pointer or the focus on the name or the rule shows its title.
   * A hidden name has none.
   */
  const placeCalloutLine = (nameFont: string) => {
    callouts.replaceChildren();
    revealed = null;
    const owners = [
      ...segTexts.map((t, i) => ({ owner: t, hidden: segSteps[i]!.hidden, tag: segTags[i] ?? null, key: segTexts.slice(0, i + 1).map((e) => e.dataset.full).join("/") })),
      { owner: nameText, hidden: false, tag: nameTag, key: [...segTexts, nameText].map((e) => e?.dataset.full).join("/") },
    ].filter((n): n is { owner: HTMLElement; hidden: boolean; tag: LocatorTag; key: string } => n.owner !== null && n.tag !== null && !n.hidden);
    if (owners.length === 0 || !ruler) return;
    const box = line.getBoundingClientRect();
    const width = line.clientWidth;
    const rects = owners.map((n) => n.owner.getBoundingClientRect());
    // The baseline, the cap height and the depth of the descenders of the path.
    ruler.font = nameFont;
    ruler.letterSpacing = "0px";
    const nm = ruler.measureText("Hgjpqy");
    const baseline = rects[0]!.top - box.top + (rects[0]!.height - nm.fontBoundingBoxAscent - nm.fontBoundingBoxDescent) / 2 + nm.fontBoundingBoxAscent;
    const capTop = baseline - ruler.measureText("H").actualBoundingBoxAscent;
    const bottom = baseline + nm.actualBoundingBoxDescent;
    const labels = owners.map((n) => el("span", { class: "loc-callout-label" }, el("span", { class: "loc-callout-title", text: n.tag.text })));
    callouts.append(labels[0]!);
    const ls = getComputedStyle(labels[0]!);
    const labelFont = `${ls.fontStyle} ${ls.fontWeight} ${ls.fontSize} ${ls.fontFamily}`;
    const lineH = parseFloat(ls.lineHeight) || parseFloat(ls.fontSize) * 1.2;
    labels[0]!.remove();
    ruler.font = labelFont;
    const lm = ruler.measureText("Hgjpqy");
    const labelTop = (base: number) => base - (lineH - lm.fontBoundingBoxAscent - lm.fontBoundingBoxDescent) / 2 - lm.fontBoundingBoxAscent;
    const places = placeCallouts(
      owners.map((n, i) => ({ left: rects[i]!.left - box.left, right: rects[i]!.right - box.left, w: Math.ceil(ruler.measureText(n.tag.text).width) + 1 })),
      width,
      CALLOUT_GAP,
    );
    owners.forEach((n, i) => {
      const left = rects[i]!.left - box.left;
      const right = rects[i]!.right - box.left;
      const place = places[i]!;
      const above = place.tier === "above";
      const ruleY = sharp(above ? capTop - RULE_CLEAR : bottom + RULE_CLEAR);
      const endY = above ? ruleY - LEADER_ACROSS : ruleY + LEADER_ACROSS;
      const svg = document.createElementNS(SVG, "svg");
      svg.setAttribute("class", "loc-callout-marks");
      svg.setAttribute("width", String(width));
      svg.setAttribute("height", String(line.clientHeight));
      const stroke = (d: string, cls: string) => {
        const path = document.createElementNS(SVG, "path");
        path.setAttribute("d", d);
        path.setAttribute("class", cls);
        svg.append(path);
      };
      stroke(`M${r2(left)} ${ruleY}H${r2(right)}`, "loc-callout-rule");
      stroke(`M${r2(place.anchor)} ${ruleY}L${r2(place.anchor + LEADER_ACROSS)} ${endY}h${LEADER_SHOULDER}`, "loc-callout-leader");
      // The band of the rule takes the pointer as the name does.
      const hit = el("span", { class: "loc-callout-hit", title: n.tag.hint, attrs: { "data-callout": n.key } });
      hit.style.left = `${left}px`;
      hit.style.width = `${right - left}px`;
      hit.style.top = `${ruleY - RULE_HIT}px`;
      hit.style.height = `${2 * RULE_HIT}px`;
      const label = labels[i]!;
      label.style.left = `${Math.round(place.x)}px`;
      label.style.top = `${Math.round(labelTop(endY))}px`;
      label.style.maxWidth = `${Math.max(0, Math.floor(width - Math.round(place.x)))}px`;
      const callout = el("span", {
        class: `loc-callout is-${place.tier}${place.shown ? "" : " is-bare"}`,
        attrs: { "data-key": n.key, "data-index": String(i), "data-covers": place.covers.join(" ") },
      }, svg, hit, label);
      n.owner.dataset.callout = n.key;
      callouts.append(callout);
    });
    revealKey(revealedKey);
  };

  /** The level of the line that a target stands for: a name, or the rule band of a name. */
  const levelOf = (target: EventTarget | null): number | null => {
    const t = target as Element | null;
    const owner = t?.closest?.<HTMLElement>(".loc-seg, .loc-name-text") ?? null;
    const key = owner ? null : t?.closest?.<HTMLElement>(".loc-callout-hit")?.dataset.callout;
    const found = owner ?? (key ? [...segTexts, nameText].find((e) => e?.dataset.callout === key) : null);
    const level = found?.dataset.level;
    return level === undefined ? null : Number(level);
  };

  /**
   * The size of the level under the pointer or with the focus. A level with a
   * rule title gets it after the title ("Git checkout · 76.6 GB"); any other
   * level gets a quiet figure under its name, in the room of the lower tier.
   * Nothing on the path moves; titles, rules and leaders that the size would
   * meet hide for that time. The size that the line shows after the item is
   * not repeated.
   */
  let shownLevel: number | null = null;
  const showLevel = (level: number | null) => {
    shownLevel = level;
    for (const s of callouts.querySelectorAll(".loc-level-size, .loc-callout-size")) s.remove();
    for (const c of callouts.querySelectorAll(".loc-callout.is-hushed")) c.classList.remove("is-hushed");
    const owner = level === null ? null : [...segTexts, nameText].find((e) => e?.dataset.level === String(level) && !e.closest("[hidden]"));
    if (!owner || !sizes || (owner === nameText && shown?.sizeId === level)) return;
    const bytes = sizes.size(store.get(), level!);
    if (bytes === null) return;
    const text = formatFigure(bytes);
    const box = line.getBoundingClientRect();
    const callout = owner.dataset.callout ? callouts.querySelector<HTMLElement>(`.loc-callout[data-key="${CSS.escape(owner.dataset.callout)}"]`) : null;
    let mark: HTMLElement;
    if (callout) {
      mark = el("span", { class: "loc-callout-size", text: `\u00a0·\u00a0${text}` });
      callout.querySelector(".loc-callout-label")!.append(mark);
    } else {
      mark = el("span", { class: "loc-level-size", text });
      callouts.append(mark);
      const at = owner.getBoundingClientRect();
      mark.style.top = `${Math.round(at.bottom - box.top + 1)}px`;
      mark.style.left = `${Math.round(Math.max(0, Math.min(at.left - box.left, line.clientWidth - mark.offsetWidth)))}px`;
    }
    const room = mark.getBoundingClientRect();
    const meets = (r: DOMRect) => r.width > 0 && r.left < room.right + CALLOUT_GAP / 2 && room.left - CALLOUT_GAP / 2 < r.right && r.top < room.bottom && room.top < r.bottom;
    for (const c of callouts.querySelectorAll<HTMLElement>(".loc-callout")) {
      if (c === callout) continue;
      const parts = c.querySelectorAll(".loc-callout-label, .loc-callout-leader, .loc-callout-rule");
      if ([...parts].some((p) => meets(p.getBoundingClientRect()))) c.classList.add("is-hushed");
    }
  };
  sizes?.onChange(() => {
    if (shownLevel !== null) showLevel(shownLevel);
  });

  // The last pointer position (mouse or pen), to know when the pointer is between the map and the path row.
  let pointer: { x: number; y: number } | null = null;
  const inBand = () => {
    const map = document.querySelector(".map-surface")?.getBoundingClientRect();
    return !!pointer && !!map && pointer.y >= map.bottom && pointer.x >= map.left - 16 && pointer.x <= map.right + 16;
  };
  const track = (event: PointerEvent) => {
    if (event.pointerType === "touch") return;
    const was = shownSubject !== null && inBand();
    pointer = { x: event.clientX, y: event.clientY };
    // Out of the band the line shows its usual subject again.
    if (was && !inBand()) render(store.get());
  };
  // Capture: the position is new before the map hears that the pointer left it.
  document.addEventListener("pointermove", track, { capture: true, passive: true });
  document.addEventListener("pointerout", track, { capture: true, passive: true });

  let shownSubject: LocatorSubject | null = null;
  let leaving: ReturnType<typeof setTimeout> | undefined;
  let drawnFor: AppState["current"] = null;
  const render = (state: AppState, afterGrace = false) => {
    const current = state.current;
    document.title = pageTitle(current ? nodeName(current) : null, hostName(state));
    if (!nav.contains(line)) nav.replaceChildren(line);
    const next = state.current ? locatorSubject(state) : null;
    if (next === "pending") return;
    const keep = shownSubject !== null && state.current === drawnFor && inBand() && keepsChain(state, shownSubject, next);
    const subject = keep ? shownSubject : next;
    const model = subject ? subjectLine(state, subject) : locatorModel(state);
    if (model === "pending") return;
    clearTimeout(leaving);
    // The pointer moves inside one block many times: draw only a new line.
    const key = JSON.stringify(model);
    if (key === shownKey && line.isConnected) return;
    // Over a gap or the frame the pointer leaves the map for a moment: its item stays a little.
    if (!keep && !afterGrace && shown?.mode === "hover" && model?.mode !== "hover" && state.hover === null && !state.menu && state.current === drawnFor) {
      leaving = setTimeout(() => render(store.get(), true), HOVER_GRACE_MS);
      return;
    }
    shownSubject = subject;
    shown = model;
    shownKey = key;
    drawnFor = state.current;
    if (!model) {
      line.dataset.mode = "";
      path.replaceChildren();
      name.replaceChildren();
      size.textContent = "";
      setPart.hidden = true;
      callouts.replaceChildren();
      return;
    }
    draw(model);
  };

  if (typeof ResizeObserver !== "undefined") {
    new ResizeObserver(() => {
      if (shown && line.isConnected && line.clientWidth !== fittedWidth) draw(shown);
    }).observe(nav);
  }
  void document.fonts?.ready.then(() => {
    if (shown && line.isConnected) draw(shown);
  });
  store.subscribe((state, prev) => {
    if (
      state.current !== prev.current ||
      (state.phase === "waiting" && state.status?.rootPath !== prev.status?.rootPath) ||
      changed(state, prev, "phase", "shell", "hover", "hoverInfo", "selection", "selectionInfo", "aggregate", "layout", "deleteSet")
    ) {
      render(state);
    }
  });
  render(store.get());
}
