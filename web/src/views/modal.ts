const FOCUSABLE = "button, [href], input, select, textarea, [tabindex]";

/**
 * Where Tab goes inside a dialog: the index of the control to focus, or null
 * when the browser may move the focus by itself (it stays inside).
 * `at` is -1 when the focus is not on a control of the dialog.
 */
export function trapStep(count: number, at: number, shift: boolean): number | null {
  if (count <= 0) return -1;
  if (shift) return at <= 0 ? count - 1 : null;
  return at < 0 || at === count - 1 ? 0 : null;
}

/** The controls of a dialog that Tab reaches, in order. */
export function tabStops(box: HTMLElement): HTMLElement[] {
  return [...box.querySelectorAll<HTMLElement>(FOCUSABLE)].filter(
    (node) => !node.hasAttribute("disabled") && node.tabIndex >= 0 && !node.closest("[hidden]"),
  );
}

export interface Modal {
  /** Remembers the opener and makes the page behind inert. Call it before the first render of the overlay. */
  open(): void;
  /** Lifts the inert and gives the focus back to the opener, or to the fallback when the opener cannot take it now. */
  close(): void;
}

/** How many open overlays made a node inert: it stays inert until the last one closes. */
const holds = new Map<Element, number>();
const opened: { root: HTMLElement; opener: HTMLElement | null }[] = [];

/** A modal overlay is open: the page behind it is inert. */
export function modalOpen(): boolean {
  return opened.length > 0;
}

/** A dialog can own its keys or leave Escape to the page's overlay order. */
export function bindDismiss(root: HTMLElement, close: HTMLElement, dismiss: () => void, keys: "dialog" | "page"): void {
  close.addEventListener("click", dismiss);
  root.addEventListener("click", (event) => {
    if (event.target === root) dismiss();
  });
  if (keys === "page") return;
  root.addEventListener("keydown", (event) => {
    event.stopPropagation();
    if (event.key === "Escape") {
      event.preventDefault();
      dismiss();
    }
  });
}

/**
 * The modal behaviour of an overlay: `root` is its backdrop, `box` the dialog.
 * Tab and Shift+Tab cycle inside the box, the other children of the parent of
 * `root` are inert while it is open, and the focus goes back on close. The
 * overlay puts the first focus itself.
 */
export function createModal(root: HTMLElement, box: HTMLElement, fallback?: () => HTMLElement | null): Modal {
  let entry: (typeof opened)[number] | null = null;
  let locked: Element[] = [];

  root.addEventListener("keydown", (event) => {
    if (event.key !== "Tab" || event.altKey || event.ctrlKey || event.metaKey) return;
    const stops = tabStops(box);
    const step = trapStep(stops.length, stops.indexOf(document.activeElement as HTMLElement), event.shiftKey);
    if (step === null) return;
    event.preventDefault();
    (step < 0 ? box : stops[step]!).focus();
  });

  return {
    open() {
      if (entry) return;
      const at = document.activeElement;
      let opener = at instanceof HTMLElement && !root.contains(at) ? at : null;
      // Opened from another overlay: the focus goes back to what opened that one.
      const under = opened.find((o) => o.root.contains(at));
      if (under) opener = under.opener;
      entry = { root, opener };
      opened.push(entry);
      locked = [...(root.parentElement?.children ?? [])].filter((node) => node !== root);
      locked = locked.filter((node) => (holds.get(node) ?? 0) > 0 || !node.hasAttribute("inert"));
      for (const node of locked) {
        holds.set(node, (holds.get(node) ?? 0) + 1);
        node.setAttribute("inert", "");
      }
    },
    close() {
      if (!entry) return;
      opened.splice(opened.indexOf(entry), 1);
      for (const node of locked) {
        const left = (holds.get(node) ?? 1) - 1;
        if (left > 0) holds.set(node, left);
        else {
          holds.delete(node);
          node.removeAttribute("inert");
        }
      }
      locked = [];
      const back = entry.opener;
      entry = null;
      if (back?.isConnected && !back.closest("[hidden]")) back.focus();
      if (back && document.activeElement === back) return;
      const spare = fallback?.();
      if (!spare) return;
      if (!spare.hasAttribute("tabindex")) spare.tabIndex = -1;
      spare.focus();
    },
  };
}
