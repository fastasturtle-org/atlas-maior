import { canReview } from "../api/types.ts";
import type { Controller } from "../app/controller.ts";
import { nativePath } from "../model/platform.ts";
import { capital, moveLabel, placeState, setMove, stateWords, type SetMove } from "../model/setstate.ts";
import { removalPending, type AppState } from "../state/app-state.ts";
import { el } from "./dom.ts";
import { icon } from "./icons.ts";
import { ariaShortcut, keyAction, shortcutLabel } from "./keys.ts";
import { markRefusal, WAIT_DELETE_TEXT, WAIT_TEXT } from "./setmodel.ts";
import { placeSign } from "./setsign.ts";

/** An action of a row as a sign: its words (without the name of the row), the hint with its key, and the key for `aria-keyshortcuts`. */
export interface RowAction {
  label: string;
  hint: string;
  keys: string;
  /** A delete runs: the action stays in view, off, and its hint says why. */
  off?: boolean;
}

/** What a click on the mark square does, for its preview on hover. */
export type MarkAction = RowAction & { move: SetMove["kind"] };

export interface RowActions {
  set: MarkAction | null;
  remove: RowAction | null;
  /** Neither action, because the server may never delete the item: the reason, in place of the pair. */
  lock?: (RowAction & { notice: string }) | null;
}

/**
 * The two actions of a row, the same in the folder menu and the index: the
 * mark toggle and Delete now. `deletable` is what the server says of the
 * item, null while the page does not know it. Null for an action the row
 * does not have now.
 */
export function rowActions(state: AppState, path: string | null, deletable: boolean | null, mac = false, reason: string | null = null): RowActions {
  const on = canReview(state.status);
  const place = placeState(on ? state.deleteSet : null, path ?? "");
  const move = setMove(place);
  // Under an excluded folder a click changes nothing and says which folder decides, as M does.
  const words = moveLabel(move) ?? "Excluded with its folder";
  const idle = !removalPending(state);
  const reviewOnly = !state.status?.deleteEnabled && !reason && path !== state.status?.rootPath;
  const canSet = on && !!state.deleteSet && path !== null && (deletable === true || reviewOnly || place.sign !== "none");
  // The hint of a square that is not empty says its state first: "Excluded. Mark to delete · M".
  const now = (place.sign === "none" && !place.inside) || move.kind === "under-kept" ? "" : `${capital(stateWords(place))}. `;
  const set = !canSet
    ? null
    : idle
      ? { label: words, hint: `${now}${words} · ${shortcutLabel("set", mac)}`, keys: ariaShortcut("set", mac), move: move.kind }
      : { label: words, hint: WAIT_TEXT, keys: "", move: move.kind, off: true };
  const remove = !(state.status?.deleteEnabled && deletable === true)
    ? null
    : idle
      ? { label: "Delete now…", hint: `Delete now… · ${shortcutLabel("delete", mac)}`, keys: ariaShortcut("delete", mac) }
      : { label: "Delete now…", hint: WAIT_DELETE_TEXT, keys: "", off: true };
  const why = `Cannot be deleted: ${reason}`;
  const lock = on && idle && !set && !remove && deletable === false && reason
    ? { label: why, hint: why, keys: "", notice: path ? markRefusal(nativePath(path, state.status), reason) : why }
    : null;
  return { set, remove, lock };
}

/** The two signs at the right end of a row: the mark square, then Delete now. */
export interface RowSigns {
  box: HTMLElement;
  mark: HTMLButtonElement;
  remove: HTMLButtonElement;
  lock: HTMLButtonElement;
  blocked: string | null;
}

export const HINT_ID = "sign-hint";

export function rowSigns(state: AppState, path: string | null): RowSigns {
  // An empty title: the hint of a sign is its own, not the title of the row.
  const act = (cls: string, name: string, content: Node) =>
    el("button", { class: `sign-act ${cls}`, title: "", attrs: { type: "button", tabindex: "-1", "data-act": name, "aria-describedby": HINT_ID } }, content);
  const sign = path !== null ? placeSign(state, path) : el("span", { class: "set-sign is-none" });
  sign.dataset.bare = "";
  sign.title = "";
  sign.setAttribute("aria-hidden", "true");
  const mark = act("sign-mark", "set", sign);
  const remove = act("sign-delete", "delete", icon("delete"));
  // A quiet lock with its reason, in place of the pair on an item that may never be deleted.
  const lock = act("sign-lock", "lock", icon("lock"));
  lock.hidden = true;
  return { box: el("span", { class: "row-signs" }, mark, remove, lock), mark, remove, lock, blocked: null };
}

function paintAct(button: HTMLButtonElement, action: RowAction | null): void {
  button.dataset.hint = action?.hint ?? "";
  button.toggleAttribute("data-waiting", !!action?.off);
  if (action) button.setAttribute("aria-label", action.label);
  if (action?.keys) button.setAttribute("aria-keyshortcuts", action.keys);
  else button.removeAttribute("aria-keyshortcuts");
}

/** A sign without an action: the mark square shows the state only, Delete now keeps its room empty. */
export function paintRowSigns(signs: RowSigns, acts: RowActions): void {
  paintAct(signs.mark, acts.set);
  signs.mark.setAttribute("aria-disabled", String(acts.set === null || !!acts.set.off));
  signs.mark.dataset.move = acts.set && !acts.set.off ? acts.set.move : "";
  if (!acts.set) signs.mark.setAttribute("aria-label", signs.mark.firstElementChild?.getAttribute("aria-label") ?? "");
  paintAct(signs.remove, acts.remove);
  signs.remove.hidden = acts.remove === null;
  signs.remove.setAttribute("aria-disabled", String(!!acts.remove?.off));
  const lock = acts.lock ?? null;
  signs.blocked = lock?.notice ?? (acts.set?.off ? WAIT_TEXT : null);
  paintAct(signs.lock, lock);
  signs.lock.hidden = lock === null;
  signs.mark.hidden = lock !== null;
}

export function liveSign(b: Element | null | undefined): b is HTMLButtonElement {
  return !!b && !b.closest("[hidden], [inert]") && !b.hasAttribute("disabled") && b.getAttribute("aria-disabled") !== "true";
}

// Even when a sign is disabled its key belongs to this row. Bubbling it could
// mark or delete a different selection on the map.
export function rowShortcut(
  event: KeyboardEvent, signs: RowSigns, controller: Controller, mac: boolean,
  mark: () => void, remove: () => void,
): boolean {
  const action = keyAction(event, mac);
  if (action !== "set" && action !== "delete") return false;
  event.preventDefault();
  event.stopPropagation();
  if (event.repeat || (event.target as Element).closest("[hidden], [inert]")) return true;
  if (action === "set") {
    if (liveSign(signs.mark)) mark();
    else if (signs.blocked) controller.notify(signs.blocked);
  } else if (signs.remove.hasAttribute("data-waiting")) controller.notify(WAIT_DELETE_TEXT);
  else if (liveSign(signs.remove)) remove();
  return true;
}

export function signOf(target: EventTarget | null): HTMLElement | null {
  return (target as Element | null)?.closest?.<HTMLElement>(".sign-act") ?? null;
}

/** A waiting sign consumes the click. A square with no action and the lock belong to the row. */
export function signAct(target: EventTarget | null, controller?: Controller): "set" | "delete" | "waiting" | null {
  const b = signOf(target);
  if (b?.hasAttribute("data-waiting") && !b.closest("[hidden], [inert]")) {
    controller?.notify(b.dataset.hint!);
    return "waiting";
  }
  const act = liveSign(b) ? b.dataset.act : null;
  return act === "set" || act === "delete" ? act : null;
}

/**
 * Left and Right on a row: Right goes from the row to the mark square, then
 * to Delete now; Left goes back. False when the key is not used here (Left on
 * the row itself, or a row without live signs), so the list keeps its own meaning.
 */
export function signArrow(key: string, row: HTMLElement, signs: RowSigns, active: Element | null): boolean {
  if (key !== "ArrowRight" && key !== "ArrowLeft") return false;
  const order: HTMLElement[] = [row, ...[signs.mark, signs.remove, signs.lock].filter((b) => liveSign(b))];
  if (order.length === 1) return false;
  const at = Math.max(0, order.indexOf(active as HTMLElement));
  if (key === "ArrowLeft" && at === 0) return false;
  order[key === "ArrowRight" ? Math.min(order.length - 1, at + 1) : at - 1]!.focus({ preventScroll: true });
  return true;
}

let hintNode: HTMLElement | null = null;

function hintElement(): HTMLElement {
  if (!hintNode || !hintNode.isConnected) {
    hintNode = el("div", { class: "sign-hint", attrs: { role: "tooltip", id: HINT_ID } });
    hintNode.hidden = true;
    document.body.append(hintNode);
  }
  return hintNode;
}

/**
 * The hint of the signs under a root: on hover and on focus of a sign, with
 * its key, above the sign (below it at the top of the window). One hint for
 * the page.
 */
export function signHints(root: HTMLElement): { refresh: () => void; hide: () => void } {
  let shownFor: HTMLElement | null = null;
  let pointed: HTMLElement | null = null;

  const hide = () => {
    if (shownFor) hintElement().hidden = true;
    shownFor = null;
  };
  const show = (button: HTMLElement) => {
    const text = button.dataset.hint ?? "";
    // An action that is off keeps its hint: it says why.
    if (!text || button.hidden) return hide();
    const hint = hintElement();
    shownFor = button;
    const [words, key] = text.split(" · ");
    hint.replaceChildren(words ?? "", ...(key ? [" · ", el("kbd", { text: key })] : []));
    hint.hidden = false;
    const at = button.getBoundingClientRect();
    const width = hint.offsetWidth;
    const height = hint.offsetHeight;
    const left = Math.max(4, Math.min(window.innerWidth - width - 4, at.left + at.width / 2 - width / 2));
    const top = at.top - height - 4 >= 4 ? at.top - height - 4 : at.bottom + 4;
    hint.style.transform = `translate(${Math.round(left)}px, ${Math.round(top)}px)`;
  };

  root.addEventListener("pointerover", (event) => {
    if (event.pointerType === "touch") return;
    const b = signOf(event.target);
    pointed = b && root.contains(b) ? b : null;
    if (pointed && pointed !== shownFor) show(pointed);
    else if (!pointed && shownFor && document.activeElement !== shownFor) hide();
  });
  root.addEventListener("pointerleave", () => {
    pointed = null;
    if (shownFor && document.activeElement !== shownFor) hide();
  });
  root.addEventListener("focusin", (event) => {
    const b = signOf(event.target);
    if (b && root.contains(b)) show(b);
    else if (shownFor && shownFor !== pointed) hide();
  });
  root.addEventListener("focusout", (event) => {
    if (shownFor && !root.contains(event.relatedTarget as Node | null) && shownFor !== pointed) hide();
  });
  root.addEventListener("scroll", hide, { capture: true, passive: true });

  return {
    refresh: () => {
      if (!shownFor) return;
      if (shownFor.isConnected) show(shownFor);
      else hide();
    },
    hide: () => {
      pointed = null;
      hide();
    },
  };
}
