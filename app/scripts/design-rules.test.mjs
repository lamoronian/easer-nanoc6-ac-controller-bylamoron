import { test } from "node:test";
import assert from "node:assert/strict";
import { lintCss, lintTsx, contrast, parseTokens, checkTokens } from "./design-rules.mjs";

test("font-size off the scale is reported", () => {
  assert.equal(lintCss("a{font-size:15px}", "x.css", { isTokens: false }).length, 1);
  assert.deepEqual(lintCss("a{font-size:var(--fs-14)}", "x.css", { isTokens: false }), []);
});
test("spacing scale", () => {
  assert.equal(lintCss("a{padding:10px 16px}", "x.css", { isTokens: false }).length, 1);
  assert.deepEqual(lintCss("a{margin:-8px 0 24px}", "x.css", { isTokens: false }), []);
});
test("hex, times and shadows only in tokens", () => {
  assert.equal(lintCss("a{color:#fff}", "x.css", { isTokens: false }).length, 1);
  assert.equal(lintCss("a{transition:color 120ms}", "x.css", { isTokens: false }).length, 1);
  assert.equal(lintCss("a{box-shadow:0 1px 2px var(--line)}", "x.css", { isTokens: false }).length, 1);
  assert.deepEqual(lintCss(":root{--bg:#FBFBFA;--dur-press:120ms}", "tokens.css", { isTokens: true }), []);
});
test("remote url is reported everywhere", () => {
  assert.equal(lintCss("@import url(https://fonts.example/a.css);", "tokens.css", { isTokens: true }).length, 1);
});
test("tsx inline style and hex", () => {
  assert.equal(lintTsx('<p style={{ fontSize: 13 }}/>', "a.tsx").length, 1);
  assert.equal(lintTsx('const c = "#ff8a00";', "a.tsx").length, 1);
  assert.deepEqual(lintTsx('<svg style={{ maxHeight: 200 }}/>', "a.tsx"), []);
});
test("contrast", () => {
  assert.ok(Math.abs(contrast("#000000", "#FFFFFF") - 21) < 0.01);
  assert.ok(contrast("#5B6779", "#FBFBFA") >= 4.5);
  assert.ok(contrast("#4AA8E0", "#FFFFFF") < 4.5); // why sky is never text
});
test("dark block must redefine every colour", () => {
  const t = parseTokens(":root{--bg:#fff;--text:#000}@media (prefers-color-scheme: dark){:root{--bg:#000}}");
  assert.ok(checkTokens(t).some((m) => m.includes("--text")));
});

import { checkFonts } from "./design-rules.mjs";
test("fonts: local urls and size budget", () => {
  assert.deepEqual(checkFonts("a{src:url(./fonts/a.woff2) format(\"woff2\")}", 100), []);
  assert.equal(checkFonts("a{src:url(https://x/a.woff2)}", 100).length, 1);
  assert.equal(checkFonts("a{src:url(./files/a.woff2)}", 100).length, 1);
  assert.equal(checkFonts("", 5242881).length, 1);
});

test("mark pairs use a 3:1 threshold, not 4.5:1", () => {
  const base = { "--text": "#000000", "--bg": "#FFFFFF", "--surface": "#FFFFFF", "--muted": "#000000", "--sky-text": "#000000", "--sky-soft": "#FFFFFF", "--on-primary": "#FFFFFF", "--primary": "#000000", "--ok": "#000000", "--bad": "#000000", "--cable": "#000000" };
  // #949494 on white is about 3.0:1: enough for a mark, too little for text.
  const pass = checkTokens({ light: { ...base, "--focus": "#949494" }, dark: { ...base, "--focus": "#949494" } });
  assert.deepEqual(pass, []);
  const fail = checkTokens({ light: { ...base, "--focus": "#CCCCCC" }, dark: { ...base, "--focus": "#CCCCCC" } });
  assert.ok(fail.some((m) => m.includes("--focus") && m.includes("needs 3:1")));
});
