// Checks the UI dictionaries: ja.json and en.json have the same keys, every key used in the
// sources exists, and no key is unused.
//
// How keys are found in src/ (ts/tsx, excluding the dictionaries):
//  - t("literal") / t(cond ? "a" : "b"): every key-shaped string literal inside the first argument.
//  - t(`prefix.${x}`): a template key; it is treated as a prefix and at least one dictionary key must
//    start with it. All keys under the prefix count as used.
//  - A property named key / *Key with a string literal value (e.g. labelKey: "intro.go.flash").
//  - Any other string literal equal to a dictionary key also counts as "used" (never as missing).
// Prefixes that are built outside t() are listed in DYNAMIC_PREFIXES; their keys are never "unused".
import { readFileSync, readdirSync, statSync } from "node:fs";
import { join, relative, dirname } from "node:path";
import { fileURLToPath } from "node:url";

const root = join(dirname(fileURLToPath(import.meta.url)), "..");
const src = join(root, "src");

// Keys built dynamically outside a t(`...`) call (variables holding a prefix, key tables, ...).
const DYNAMIC_PREFIXES = ["control.value.", "control.field.", "author.step.", "author.err.", "flash.err.", "flash.stage."];

const KEY_RE = /^[a-z][A-Za-z0-9]*(\.[A-Za-z0-9_]+)+$/;

function walk(dir, out = []) {
  for (const name of readdirSync(dir)) {
    const p = join(dir, name);
    if (statSync(p).isDirectory()) walk(p, out);
    else if (/\.(ts|tsx)$/.test(name)) out.push(p);
  }
  return out;
}

const ja = JSON.parse(readFileSync(join(src, "i18n", "ja.json"), "utf8"));
const en = JSON.parse(readFileSync(join(src, "i18n", "en.json"), "utf8"));
const dict = new Set(Object.keys(ja));
const problems = [];

for (const k of dict) if (!(k in en)) problems.push(`key only in ja.json: ${k}`);
for (const k of Object.keys(en)) if (!dict.has(k)) problems.push(`key only in en.json: ${k}`);

// Placeholders must match between languages.
const vars = (s) => [...s.matchAll(/\{(\w+)\}/g)].map((m) => m[1]).sort().join(",");
for (const k of dict) if (k in en && vars(ja[k]) !== vars(en[k])) problems.push(`placeholders differ between ja and en: ${k}`);

const used = new Set(); // literal keys that are used
const prefixes = new Map(); // template prefix -> where
const missing = [];

/** Returns the text of the first argument of the call whose "(" is at index open. */
function firstArg(text, open) {
  let depth = 0;
  let i = open + 1;
  let quote = null;
  for (; i < text.length; i++) {
    const c = text[i];
    if (quote) {
      if (c === "\\") i++;
      else if (c === quote) quote = null;
      continue;
    }
    if (c === '"' || c === "'" || c === "`") quote = c;
    else if (c === "(" || c === "[" || c === "{") depth++;
    else if (c === ")" || c === "]" || c === "}") {
      if (depth === 0) break;
      depth--;
    } else if (c === "," && depth === 0) break;
  }
  return text.slice(open + 1, i);
}

for (const file of walk(src)) {
  if (file.includes(join("src", "i18n"))) continue;
  const text = readFileSync(file, "utf8");
  const rel = relative(root, file).replaceAll("\\", "/");
  const where = (idx) => `${rel}:${text.slice(0, idx).split("\n").length}`;

  const handle = (lit, idx, tmpl) => {
    if (tmpl) {
      const m = /^([a-z][A-Za-z0-9]*(?:\.[A-Za-z0-9_]+)*[.]?[A-Za-z]*)\$\{/.exec(lit);
      if (m) {
        const prefix = m[1];
        if (![...dict].some((k) => k.startsWith(prefix))) missing.push(`${where(idx)}: no key starts with template prefix "${prefix}"`);
        prefixes.set(prefix, where(idx));
      }
    } else if (KEY_RE.test(lit)) {
      used.add(lit);
      if (!dict.has(lit)) missing.push(`${where(idx)}: key not in dictionary: ${lit}`);
    }
  };

  for (const m of text.matchAll(/(?<![A-Za-z0-9_$.])t\(/g)) {
    const open = m.index + m[0].length - 1;
    const arg = firstArg(text, open);
    for (const s of arg.matchAll(/"((?:[^"\\]|\\.)*)"|'((?:[^'\\]|\\.)*)'|`((?:[^`\\]|\\.)*)`/g)) {
      if (s[3] !== undefined) handle(s[3], m.index, s[3].includes("${"));
      else handle(s[1] ?? s[2], m.index, false);
    }
  }
  for (const m of text.matchAll(/\b(?:key|[a-z]+Key)\s*[:=]\s*(?:"([^"]+)"|'([^']+)')/g)) handle(m[1] ?? m[2], m.index, false);
  // Any literal equal to a dictionary key counts as used.
  for (const m of text.matchAll(/"([^"\\\n]+)"|'([^'\\\n]+)'/g)) {
    const lit = m[1] ?? m[2];
    if (dict.has(lit)) used.add(lit);
  }
  // Template literals with a key-shaped prefix outside t() (e.g. const key = `control.value.${name}`).
  for (const m of text.matchAll(/`([a-z][A-Za-z0-9]*(?:\.[A-Za-z0-9_]+)*\.?)\$\{/g)) {
    if ([...dict].some((k) => k.startsWith(m[1])) && m[1].includes(".")) prefixes.set(m[1], where(m.index));
  }
}

problems.push(...missing);

const dyn = [...DYNAMIC_PREFIXES, ...prefixes.keys()];
for (const p of DYNAMIC_PREFIXES) if (![...dict].some((k) => k.startsWith(p))) problems.push(`DYNAMIC_PREFIXES entry matches no key: ${p}`);
for (const k of dict) {
  if (used.has(k)) continue;
  if (dyn.some((p) => k.startsWith(p))) continue;
  problems.push(`unused key: ${k}`);
}

if (problems.length) {
  console.error(`i18n check failed (${problems.length}):`);
  for (const p of problems) console.error("  " + p);
  process.exit(1);
}
console.log(`i18n check passed: ${dict.size} keys, ${used.size} literal uses, ${prefixes.size} dynamic prefixes.`);
