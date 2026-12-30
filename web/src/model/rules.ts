import { NO_RULES, type NodeRules, type RuleGroup, type RulesView } from "../api/rules.ts";
import type { NodeInfo } from "../api/types.ts";
import { safeText } from "../format/names.ts";
import { placeFolderName } from "./entity.ts";

export function belowRoot(path: string, root: string): string {
  if (path === root) return path;
  const prefix = root.endsWith("/") ? root : root + "/";
  return path.startsWith(prefix) ? path.slice(prefix.length) : path;
}

export function rulesOf(info: NodeInfo | null | undefined): NodeRules {
  return info?.rules ?? NO_RULES;
}

export interface WhatIsModel {
  kind: "rule" | "inside" | "none" | "waiting" | "off";
  title: string;
  group: string;
  draft: boolean;
  explain: string;
  source: string;
  ruleId: string | null;
}

const EMPTY: WhatIsModel = { kind: "none", title: "", group: "", draft: false, explain: "", source: "", ruleId: null };

export function whatIsModel(info: NodeInfo | null, rules: NodeRules = rulesOf(info)): WhatIsModel {
  if (!info || rules.state === "none") return { ...EMPTY, kind: "off" };
  if (rules.state === "matching") return { ...EMPTY, kind: "waiting", title: "Identifying items…" };
  const { rule, inside } = rules;
  if (rule) {
    const own = rules.places.find((p) => p.id === info.id);
    return {
      kind: "rule",
      title: safeText(rule.untitled ? own?.entity?.name || rule.title : rule.title),
      group: safeText(rule.groupTitle),
      draft: rule.draft,
      explain: rule.explain,
      source: rule.source === "user" ? safeText(rule.file ?? "") : "",
      ruleId: rule.id,
    };
  }
  if (!inside) return { ...EMPTY };
  const title = inside.untitled ? placeFolderName(info, inside.id) || inside.title : inside.title;
  return { ...EMPTY, kind: "inside", title: `Inside ${safeText(title)}` };
}

export function recognizedGroups(view: RulesView): RuleGroup[] {
  return view.groups.filter((g) => g.places > 0 || g.rules.some((r) => r.off));
}
