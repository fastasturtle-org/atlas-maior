/** A match describes a file or folder. Filesystem permissions and marks are independent. */
export type Label = "auto" | "name" | "title" | "both";
export interface RuleInfo {
  id: string;
  group: string;
  groupTitle: string;
  draft: boolean;
  title: string;
  untitled?: boolean;
  explain: string;
  source?: "builtin" | "user";
  file?: string;
}

export interface RuleRef {
  id: number;
  rule: string;
  title: string;
  untitled?: boolean;
}

export interface PlaceRule extends Omit<RuleRef, "id"> {
  label: Label;
}

export interface EntityRef {
  name: string;
  key: string;
  family?: string;
  unit?: string;
  total: number;
  places: number;
}

export interface Place extends PlaceRule {
  id: number;
  allocated: number;
  files: number;
  entity?: EntityRef;
}

export interface NodeRules {
  state: "ready" | "matching" | "none";
  rule: RuleInfo | null;
  inside: RuleRef | null;
  places: Place[];
}

export const NO_RULES: NodeRules = { state: "none", rule: null, inside: null, places: [] };

export interface RuleRow {
  id: string;
  title: string;
  untitled?: boolean;
  off: boolean;
  places: number;
  allocated: number;
  explain: string;
}

export interface RuleGroup {
  id: string;
  title: string;
  description: string;
  draft: boolean;
  builtin: boolean;
  replacesBuiltin: boolean;
  file: string;
  places: number;
  rules: RuleRow[];
}

export interface LoadError {
  file: string;
  line: number;
  column: number;
  key: string;
  message: string;
}

export interface RulesFolder {
  id: number;
  path: string;
}

export interface RulesView {
  revision: number;
  state: "ready" | "matching";
  scanId: number | null;
  current: boolean;
  folder: RulesFolder | null;
  matchMs: number;
  groups: RuleGroup[];
  errors: LoadError[];
  settingsError: LoadError | null;
}

export interface RulePlace {
  id: number;
  path: string;
  name: string;
  isDir: boolean;
  allocated: number;
  files: number;
  rule: RuleInfo;
  entity?: EntityRef;
}

export interface PlacesPage {
  scanId: number;
  folder: RulesFolder;
  revision: number;
  total: number;
  offset: number;
  items: RulePlace[];
}

export interface RulesSummary {
  revision: number;
  state: "ready" | "matching";
  errors: number;
}

export interface WireRule extends Omit<RuleInfo, "groupTitle"> {
  group_title: string;
}

export interface WirePlaceRule extends Omit<PlaceRule, "label"> {
  label?: Label;
}

export interface WirePlace extends WirePlaceRule {
  id: number;
  allocated: number;
  files: number;
  entity?: EntityRef;
}

export type WireRef = RuleRef;

export interface WireNodeRules {
  rules_state?: NodeRules["state"];
  rule?: WireRule | null;
  inside?: WireRef | null;
  places?: WirePlace[];
}

export interface WireRules extends Omit<RulesView, "scanId" | "matchMs" | "settingsError" | "groups"> {
  scan_id: number | null;
  match_ms: number;
  settings_error: LoadError | null;
  groups: (Omit<RuleGroup, "replacesBuiltin"> & { replaces_builtin: boolean })[];
}

export interface WirePlaces extends Omit<PlacesPage, "scanId" | "items"> {
  scan_id: number;
  items: (Omit<RulePlace, "isDir" | "rule"> & { dir: boolean; rule: WireRule })[];
}

export function toRule(w: WireRule): RuleInfo {
  return {
    id: w.id, title: w.title, group: w.group, groupTitle: w.group_title, draft: w.draft,
    ...(w.untitled ? { untitled: true } : {}), explain: w.explain,
    source: w.source ?? "builtin", file: w.file ?? "",
  };
}

export function toPlaceRule(w: WirePlaceRule): PlaceRule {
  return { rule: w.rule, title: w.title, ...(w.untitled ? { untitled: true } : {}), label: w.label ?? "auto" };
}

export function toNodeRules(w: WireNodeRules): NodeRules {
  return {
    state: w.rules_state ?? "none",
    rule: w.rule ? toRule(w.rule) : null,
    inside: w.inside ?? null,
    places: (w.places ?? []).map((p) => ({
      ...toPlaceRule(p), id: p.id, allocated: p.allocated, files: p.files, ...(p.entity ? { entity: p.entity } : {}),
    })),
  };
}

export function toRulesView(w: WireRules): RulesView {
  return {
    revision: w.revision, state: w.state, scanId: w.scan_id, current: w.current,
    folder: w.folder, matchMs: w.match_ms,
    groups: w.groups.map(({ replaces_builtin, ...group }) => ({ ...group, replacesBuiltin: replaces_builtin })),
    errors: w.errors, settingsError: w.settings_error,
  };
}

export function toPlacesPage(w: WirePlaces): PlacesPage {
  return {
    scanId: w.scan_id, folder: w.folder, revision: w.revision, total: w.total, offset: w.offset,
    items: w.items.map(({ dir, rule, ...item }) => ({ ...item, isDir: dir, rule: toRule(rule) })),
  };
}
