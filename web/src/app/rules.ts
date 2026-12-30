import type { ApiClient } from "../api/client.ts";
import { ApiError, isForbidden } from "../api/errors.ts";
import type { NodeRules, RulePlace, RulesView } from "../api/rules.ts";
import type { ScanStatus } from "../api/types.ts";
import type { AppState, MatchSection } from "../state/app-state.ts";
import type { Store } from "../state/store.ts";

export interface RulesHost {
  notify(text: string): void;
  handleError(e: unknown): void;
  poll(): Promise<void>;
  rulesChanged(): void;
  goToPlace(id: number, path: string): Promise<void>;
}

export const SECTION_ROWS = 100;

export class RulesActions {
  private asking: { key: string; done: Promise<void> } | null = null;
  private readyRevision: number | null = null;
  private shownFor: string | null = null;
  private generation = 0;

  constructor(
    private readonly api: ApiClient,
    private readonly store: Store<AppState>,
    private readonly host: RulesHost,
  ) {}

  see(status: ScanStatus): void {
    const summary = status.rules;
    if (!summary) {
      this.generation++;
      this.readyRevision = null;
      this.shownFor = null;
      this.asking = null;
      if (this.store.get().rules) this.store.update({ rules: null, matchesOpen: false, matchSections: [] });
      return;
    }
    if (summary.state === "ready" && this.readyRevision !== summary.revision) {
      const first = this.readyRevision === null;
      this.readyRevision = summary.revision;
      if (!first) this.host.rulesChanged();
    }
    this.folderShown();
  }

  folderShown(): void {
    if (this.store.get().status?.rules && this.shownFor !== this.scope()) void this.refresh();
  }

  private wanted(): number | null {
    const { current, status } = this.store.get();
    return current && current.scanId === status?.scanId && current.scanId === this.api.scanId ? current.id : null;
  }

  // Node ids can repeat after a scan. A reply is only useful for the exact catalogue requested.
  private scope(): string {
    const { status } = this.store.get();
    return `${status?.scanId}/${status?.rules?.revision}/${status?.rules?.state}/${this.wanted()}`;
  }

  private active(view: RulesView): boolean {
    const { matchesOpen, rules } = this.store.get();
    return matchesOpen && rules === view && view.current && this.shownFor === this.scope() &&
      view.scanId === this.api.scanId && view.folder?.id === this.wanted();
  }

  private refresh(): Promise<void> {
    const key = this.scope();
    if (this.asking?.key === key) return this.asking.done;
    const { rules, status } = this.store.get();
    const folder = this.wanted();
    this.shownFor = null;
    this.generation++;
    if (rules) this.store.update({ rules: { ...rules, current: false, folder: null }, matchSections: [] });
    // openScan pins the new scan before it shows the folder. Wait for folderShown.
    if (status?.scanId != null && folder === null) {
      this.asking = null;
      return Promise.resolve();
    }
    const done = this.api.rules(folder).then(
      (next) => {
        if (this.asking?.done !== done || this.scope() !== key) return;
        if (next.revision !== status?.rules?.revision || next.state !== status.rules.state ||
            (next.current && (next.scanId !== status.scanId || next.folder?.id !== folder))) return;
        this.shownFor = key;
        this.store.update({ rules: next });
        if (this.store.get().matchesOpen) void this.loadSections(next);
      },
      (e: unknown) => {
        if (this.asking?.done === done && this.scope() === key) this.host.handleError(e);
      },
    ).finally(() => {
      if (this.asking?.done === done) this.asking = null;
    });
    this.asking = { key, done };
    return done;
  }

  openMatches(): void {
    const view = this.store.get().rules;
    if (!view) return;
    this.store.update({ matchesOpen: true, menu: null, commandsOpen: false });
    if (this.active(view)) void this.loadSections(view);
    else void this.refresh();
  }

  closeMatches(): void {
    this.generation++;
    this.store.update({ matchesOpen: false, matchSections: [] });
  }

  private async loadSections(view: RulesView): Promise<void> {
    const generation = ++this.generation;
    const groups = this.active(view) ? view.groups.filter((g) => g.places > 0) : [];
    this.store.update({
      matchSections: groups.map((g) => ({ group: g.id, items: [], total: g.places, loading: true })),
    });
    await Promise.all(groups.map((g) => this.loadSection(view, g.id, 0, generation)));
  }

  more(group: string): Promise<void> {
    const { matchSections, rules } = this.store.get();
    const section = matchSections.find((s) => s.group === group);
    if (!rules || !this.active(rules) || !section || section.loading || section.items.length >= section.total) return Promise.resolve();
    return this.loadSection(rules, group, section.items.length, this.generation);
  }

  private async loadSection(view: RulesView, group: string, offset: number, generation: number): Promise<void> {
    const folder = view.folder?.id;
    if (folder === undefined) return;
    const update = (change: (s: MatchSection) => MatchSection) =>
      this.store.update((state) => ({
        matchSections: state.matchSections.map((s) => s.group === group ? change(s) : s),
      }));
    update((s) => s.loading ? s : { ...s, loading: true });
    try {
      const page = await this.api.rulePlaces({ folder, group, offset, limit: SECTION_ROWS });
      if (generation !== this.generation || !this.active(view)) return;
      if (page.scanId !== view.scanId || page.revision !== view.revision ||
          page.folder.id !== folder || page.offset !== offset) {
        update((s) => ({ ...s, loading: false }));
        void this.host.poll();
        return;
      }
      update((s) => ({ ...s, items: [...s.items, ...page.items], total: page.total, loading: false }));
    } catch (e) {
      if (generation !== this.generation || !this.active(view)) return;
      update((s) => ({ ...s, loading: false }));
      if (e instanceof ApiError && e.code === "rules_pending") return;
      this.host.handleError(e);
    }
  }

  async setOff(rule: string, off: boolean): Promise<void> {
    await this.change(() => this.api.setRuleOff(rule, off), off ? "The rule is off." : "The rule is on again.");
  }

  async reload(): Promise<void> {
    await this.change(() => this.api.reloadRules(), "Rules read again.");
  }

  async goTo(item: RulePlace): Promise<void> {
    const { rules, matchSections } = this.store.get();
    if (!rules || !this.active(rules) || !matchSections.some((s) => s.items.includes(item))) return;
    this.closeMatches();
    await this.host.goToPlace(item.id, item.path);
  }

  placeRules(id: number, rules: NodeRules): void {
    this.store.update({ placeRules: { id, rules } });
  }

  private async change(call: () => Promise<number>, text: string): Promise<void> {
    try {
      await call();
      this.host.notify(text);
      await this.host.poll();
      await this.asking?.done;
    } catch (e) {
      if (isForbidden(e) || !(e instanceof ApiError)) return this.host.handleError(e);
      this.host.notify(e.code === "write_failed" ? `Could not save your settings. ${e.message}` : e.message);
    }
  }
}
