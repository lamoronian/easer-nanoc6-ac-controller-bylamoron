// Design lint: `npm run check:design`. Walks src/ for .css and .tsx and applies scripts/design-rules.mjs.
import { readFileSync, readdirSync, statSync, existsSync } from "node:fs";
import { join, relative, dirname, basename } from "node:path";
import { fileURLToPath } from "node:url";
import { lintCss, lintTsx, parseTokens, checkTokens, checkStructure, checkFonts } from "./design-rules.mjs";

const root = join(dirname(fileURLToPath(import.meta.url)), "..");
const src = join(root, "src");

function walk(dir) {
  const out = [];
  for (const name of readdirSync(dir)) {
    const p = join(dir, name);
    if (statSync(p).isDirectory()) out.push(...walk(p));
    else if (/\.(css|tsx)$/.test(name)) out.push(p);
  }
  return out;
}

const problems = [];
let tokensText = "";
let globalsText = "";
for (const file of walk(src)) {
  const rel = relative(root, file).replaceAll("\\", "/");
  const text = readFileSync(file, "utf8");
  if (file.endsWith(".tsx")) problems.push(...lintTsx(text, rel));
  else {
    const isTokens = basename(file) === "tokens.css";
    if (isTokens) tokensText = text;
    if (basename(file) === "globals.css") globalsText = text;
    problems.push(...lintCss(text, rel, { isTokens }));
  }
}
if (!tokensText) problems.push("src/styles/tokens.css: not found");
else problems.push(...checkTokens(parseTokens(tokensText)));
problems.push(...checkStructure(tokensText, globalsText));

const fontsDir = join(src, 'styles', 'fonts');
const fontsCssPath = join(src, 'styles', 'fonts.css');
if (!existsSync(fontsCssPath)) problems.push('src/styles/fonts.css: not found (run npm run build:fonts)');
else {
  const total = existsSync(fontsDir) ? readdirSync(fontsDir).filter((n) => n.endsWith('.woff2')).reduce((s, n) => s + statSync(join(fontsDir, n)).size, 0) : 0;
  problems.push(...checkFonts(readFileSync(fontsCssPath, 'utf8'), total));
}

if (problems.length) {
  console.error(problems.join("\n"));
  console.error(`\ncheck:design: ${problems.length} problem(s)`);
  process.exit(1);
}
console.log("check:design: OK");
