import { readdirSync, statSync } from "node:fs";
import { posix } from "node:path";

/** Every .ts file of the page. */
export function sources(dir = "src"): string[] {
  return readdirSync(dir).flatMap((name) => {
    const path = posix.join(dir, name);
    return statSync(path).isDirectory() ? sources(path) : path.endsWith(".ts") ? [path] : [];
  });
}

/** The string and template literals of a source, without comments; a `${…}` part reads as "…". */
export function literals(code: string): string[] {
  const out: string[] = [];
  let i = 0;
  const readQuoted = (quote: string) => {
    let text = "";
    i++;
    while (i < code.length && code[i] !== quote) {
      if (code[i] === "\\") {
        text += code[i + 1];
        i += 2;
        continue;
      }
      text += code[i++];
    }
    i++;
    return text;
  };
  const readTemplate = (): string => {
    let text = "";
    i++;
    while (i < code.length && code[i] !== "`") {
      if (code[i] === "\\") {
        text += code[i + 1];
        i += 2;
      } else if (code[i] === "$" && code[i + 1] === "{") {
        i += 2;
        let depth = 1;
        while (i < code.length && depth > 0) {
          if (code[i] === "`") out.push(readTemplate());
          else if (code[i] === '"' || code[i] === "'") out.push(readQuoted(code[i]!));
          else {
            if (code[i] === "{") depth++;
            if (code[i] === "}") depth--;
            i++;
          }
        }
        text += "…";
      } else text += code[i++];
    }
    i++;
    return text;
  };
  while (i < code.length) {
    const c = code[i]!;
    if (c === "/" && code[i + 1] === "/") i = code.indexOf("\n", i) < 0 ? code.length : code.indexOf("\n", i);
    else if (c === "/" && code[i + 1] === "*") i = code.indexOf("*/", i + 2) + 2;
    else if (c === '"' || c === "'") out.push(readQuoted(c));
    else if (c === "`") out.push(readTemplate());
    else if (c === "/" && /[=(,:!&|?]\s*$/.test(code.slice(Math.max(0, i - 3), i))) {
      // A regular expression: skip it whole.
      i++;
      while (i < code.length && code[i] !== "/") i += code[i] === "\\" ? 2 : 1;
      i++;
    } else i++;
  }
  return out;
}
