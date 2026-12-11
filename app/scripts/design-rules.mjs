// Rules behind `npm run check:design`. Pure functions, no dependencies.
// A violation is one line: "file:line: message".

const FONT_SIZES = [12, 13, 14, 16, 20, 24];
const FONT_WEIGHTS = [400, 500];
const SPACES = [0, 4, 8, 12, 16, 24, 32, 48];
const RADII_PX = [0, 6, 8, 12, 999];

const SPACING_PROP = /^(margin|padding)(-[a-z-]+)?$|^(gap|row-gap|column-gap|top|right|bottom|left)$|^inset(-[a-z-]+)?$/;
const RADIUS_PROP = /^border(-[a-z]+)*-radius$/;

/** Blank out comments but keep line breaks, so offsets still map to line numbers. */
function stripComments(text) {
  return text.replace(/\/\*[\s\S]*?\*\//g, (m) => m.replace(/[^\n]/g, " "));
}

function lineOf(text, index) {
  let n = 1;
  for (let i = 0; i < index; i++) if (text.charCodeAt(i) === 10) n++;
  return n;
}

/** Remove var(...) calls (innermost first) so their names and fallbacks are not read as literals. */
function stripVars(value) {
  let prev;
  let v = value;
  do {
    prev = v;
    v = v.replace(/var\([^()]*\)/g, " ");
  } while (v !== prev);
  return v;
}

/** Every number with its unit in a value, e.g. "10px 16px" -> [{n:10,unit:"px"},...]. */
function literals(value) {
  const out = [];
  const re = /(?<![\w.#-])(-?\d*\.?\d+)([a-z%]*)/gi;
  let m;
  while ((m = re.exec(value))) out.push({ n: Number(m[1]), unit: m[2].toLowerCase(), raw: m[0] });
  return out;
}

function checkScale(value, allowed, prop, { allowNegative = false, allowPercent = [] } = {}) {
  const bad = [];
  for (const { n, unit, raw } of literals(stripVars(value))) {
    if (n === 0 && (unit === "" || unit === "px")) continue;
    if (unit === "%" && allowPercent.includes(n)) continue;
    const abs = allowNegative ? Math.abs(n) : n;
    if (unit === "px" && allowed.includes(abs)) continue;
    bad.push(raw);
  }
  return bad.map((raw) => `${prop}: ${raw} is not on the scale`);
}

export function lintCss(text, file, { isTokens }) {
  const src = stripComments(text);
  const found = [];
  const add = (index, message) => found.push({ line: lineOf(src, index), message });

  // Remote loading, anywhere (one report per line).
  const reported = new Set();
  const remote = /@import[^;]*?(?:https?:|\/\/)|url\(\s*['"]?\s*(?:https?:|\/\/)/g;
  let rm;
  while ((rm = remote.exec(src))) {
    const line = lineOf(src, rm.index);
    if (reported.has(line)) continue;
    reported.add(line);
    found.push({ line, message: "remote URL or @import is not allowed (nothing is loaded from another host)" });
  }

  const decl = /(?:^|[{;])\s*([a-zA-Z-]+)\s*:\s*([^;{}]*)/g;
  let m;
  while ((m = decl.exec(src))) {
    const prop = m[1].toLowerCase();
    const value = m[2];
    const at = m.index + m[0].length - value.length;
    if (prop.startsWith("--") && !isTokens) {
      // Custom properties outside tokens.css still follow the literal rules below.
    }
    if (isTokens) continue;
    const plain = stripVars(value);
    if (prop === "font-size") {
      for (const msg of checkScale(value, FONT_SIZES, prop)) add(at, msg);
    } else if (prop === "font-weight") {
      for (const { n, raw } of literals(plain)) if (!FONT_WEIGHTS.includes(n)) add(at, `font-weight: ${raw} is not 400 or 500`);
    } else if (SPACING_PROP.test(prop)) {
      for (const msg of checkScale(value, SPACES, prop, { allowNegative: true })) add(at, msg);
    } else if (RADIUS_PROP.test(prop)) {
      for (const msg of checkScale(value, RADII_PX, prop, { allowPercent: [50] })) add(at, msg);
    }
    if (/#[0-9a-fA-F]{3,8}\b/.test(plain)) add(at, `${prop}: hex colour belongs in tokens.css`);
    if (/\b(?:rgb|hsl)a?\(/i.test(plain)) add(at, `${prop}: rgb()/hsl() literal belongs in tokens.css`);
    if (/(?<![\w.-])\d*\.?\d+(?:ms|s)\b/i.test(plain)) add(at, `${prop}: time literal belongs in tokens.css`);
    if (prop === "box-shadow" && plain.trim() !== "none") add(at, "box-shadow: shadows are not used (only none)");
  }

  found.sort((a, b) => a.line - b.line);
  return found.map((f) => `${file}:${f.line}: ${f.message}`);
}

export function lintTsx(text, file) {
  const src = stripComments(text.replace(/\/\/[^\n]*/g, (c) => " ".repeat(c.length)));
  const out = [];
  const hex = /(["'`])(?:(?!\1)[^\n])*?#(?:[0-9a-fA-F]{6}|[0-9a-fA-F]{3})\b/g;
  let m;
  while ((m = hex.exec(src))) out.push(`${file}:${lineOf(src, m.index)}: hex colour in a string (use a token and a class)`);

  const style = /style=\{\{([\s\S]*?)\}\}/g;
  const banned = /\b(fontSize|fontWeight|margin[A-Za-z]*|padding[A-Za-z]*|gap|rowGap|columnGap|color|background[A-Za-z]*|borderRadius)\s*:/g;
  while ((m = style.exec(src))) {
    let k;
    banned.lastIndex = 0;
    while ((k = banned.exec(m[1]))) {
      out.push(`${file}:${lineOf(src, m.index + 9 + k.index)}: inline style ${k[1]} (use a class)`);
    }
  }
  return out;
}

function hexToRgb(hex) {
  let h = hex.trim().replace(/^#/, "");
  if (h.length === 3) h = h.split("").map((c) => c + c).join("");
  if (!/^[0-9a-fA-F]{6}$/.test(h)) throw new Error(`not a hex colour: ${hex}`);
  return [0, 2, 4].map((i) => parseInt(h.slice(i, i + 2), 16) / 255);
}

function luminance(hex) {
  const [r, g, b] = hexToRgb(hex).map((c) => (c <= 0.03928 ? c / 12.92 : ((c + 0.055) / 1.055) ** 2.4));
  return 0.2126 * r + 0.7152 * g + 0.0722 * b;
}

/** WCAG 2 contrast ratio. */
export function contrast(hexA, hexB) {
  const a = luminance(hexA);
  const b = luminance(hexB);
  return (Math.max(a, b) + 0.05) / (Math.min(a, b) + 0.05);
}

const DARK_MEDIA = /@media\s*\(\s*prefers-color-scheme\s*:\s*dark\s*\)/;

function declarations(block) {
  const out = {};
  const re = /(--[a-zA-Z0-9-]+)\s*:\s*([^;{}]+)/g;
  let m;
  while ((m = re.exec(block))) out[m[1]] = m[2].trim();
  return out;
}

/** Splits tokens.css into the light declarations (outside the dark media block) and the dark ones. */
export function parseTokens(text) {
  const src = stripComments(text);
  const mm = DARK_MEDIA.exec(src);
  if (!mm) return { light: declarations(src), dark: {} };
  const open = src.indexOf("{", mm.index);
  let depth = 0;
  let end = open;
  for (let i = open; i < src.length; i++) {
    if (src[i] === "{") depth++;
    else if (src[i] === "}" && --depth === 0) {
      end = i;
      break;
    }
  }
  const dark = declarations(src.slice(open + 1, end));
  const light = declarations(src.slice(0, mm.index) + src.slice(end + 1));
  return { light, dark };
}

const PAIRS = [
  ["--text", "--bg"],
  ["--text", "--surface"],
  ["--muted", "--bg"],
  ["--muted", "--surface"],
  ["--sky-text", "--sky-soft"],
  ["--on-primary", "--primary"],
  ["--ok", "--surface"],
  ["--bad", "--surface"],
  // Non-text marks need 3:1 (WCAG 1.4.11): the focus ring and the 3D cable.
  ["--focus", "--bg", 3],
  ["--focus", "--surface", 3],
  ["--cable", "--bg", 3],
];

const isHex = (v) => typeof v === "string" && /^#[0-9a-fA-F]{3}([0-9a-fA-F]{3})?$/.test(v);

/** Dark redefinition of every colour, and contrast >= 4.5 (3 for marks) for the pairs in both themes. */
export function checkTokens({ light, dark }) {
  const out = [];
  for (const [name, value] of Object.entries(light)) {
    if (/^#[0-9a-fA-F]{3,8}$/.test(value) && !(name in dark)) out.push(`tokens.css: ${name} is not redefined in the dark block`);
  }
  for (const [theme, set] of [["light", light], ["dark", { ...light, ...dark }]]) {
    for (const [fg, bg, min = 4.5] of PAIRS) {
      if (!isHex(set[fg]) || !isHex(set[bg])) {
        out.push(`tokens.css: ${fg}/${bg} cannot be checked in ${theme} (missing or not a hex colour)`);
        continue;
      }
      const ratio = contrast(set[fg], set[bg]);
      if (ratio < min) out.push(`tokens.css: ${fg} on ${bg} is ${ratio.toFixed(2)}:1 in ${theme} (needs ${min}:1)`);
    }
  }
  return out;
}

/** File-level requirements that a single stylesheet text cannot show on its own. */
export function checkStructure(tokensText, globalsText) {
  const out = [];
  if (!DARK_MEDIA.test(stripComments(tokensText))) out.push("tokens.css: missing @media (prefers-color-scheme: dark)");
  if (!/@media\s*\(\s*prefers-reduced-motion\s*:\s*reduce\s*\)/.test(stripComments(globalsText))) {
    out.push("globals.css: missing @media (prefers-reduced-motion: reduce)");
  }
  return out;
}

// Bundled fonts: every url() in fonts.css stays inside ./fonts/ and the woff2 files fit the budget.
export const FONT_BUDGET_BYTES = 5242880;
export function checkFonts(fontsCss, totalBytes) {
  const problems = [];
  for (const m of fontsCss.matchAll(/url\(\s*["']?([^)"']+)["']?\s*\)/g)) {
    if (!/^\.\/fonts\/[^/]+\.woff2$/.test(m[1])) problems.push(`src/styles/fonts.css: url(${m[1]}) must point to ./fonts/*.woff2`);
  }
  if (totalBytes > FONT_BUDGET_BYTES) problems.push(`src/styles/fonts: ${totalBytes} bytes exceeds ${FONT_BUDGET_BYTES}`);
  return problems;
}
