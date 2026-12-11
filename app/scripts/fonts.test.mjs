import { test } from "node:test";
import assert from "node:assert/strict";
import { parseFontFaces, neededChars, pickFaces } from "./build-fonts.mjs";

const css = `/* noto-sans-jp-12-400-normal */
@font-face {
  font-family: 'Noto Sans JP';
  font-style: normal;
  font-display: swap;
  font-weight: 400;
  src: url(./files/noto-sans-jp-12-400-normal.woff2) format('woff2'), url(./files/noto-sans-jp-12-400-normal.woff) format('woff');
  unicode-range: U+3000-303F,U+30A0;
}`;

test("parseFontFaces reads file, weight and ranges", () => {
  const [f] = parseFontFaces(css);
  assert.equal(f.file, "noto-sans-jp-12-400-normal.woff2");
  assert.equal(f.weight, 400);
  assert.deepEqual(f.ranges, [[0x3000, 0x303f], [0x30a0, 0x30a0]]);
});

test("pickFaces keeps covering faces and drops the rest", () => {
  const chars = neededChars(["あ"]);
  const hit = { file: "a", weight: 400, ranges: [[0x3000, 0x30ff]] };
  const miss = { file: "b", weight: 400, ranges: [[0x4e00, 0x4e10]] };
  assert.deepEqual(pickFaces([hit, miss], chars), [hit]);
});

test("neededChars adds ASCII and Japanese punctuation", () => {
  const s = neededChars(["機種"]);
  assert.ok(s.has(0x6a5f));
  assert.ok(s.has(0x41));
  assert.ok(s.has("。".codePointAt(0)));
});

import { licenseText, NOTO_CJK_COPYRIGHT } from "./build-fonts.mjs";
test("licenseText replaces a bare first line and keeps a real copyright", () => {
  assert.equal(licenseText("Google Inc.\n\nBody", NOTO_CJK_COPYRIGHT), `${NOTO_CJK_COPYRIGHT}\n\nBody`);
  assert.equal(licenseText("Copyright 2022 X\n\nBody", NOTO_CJK_COPYRIGHT), "Copyright 2022 X\n\nBody");
  assert.equal(licenseText("Google Inc.\n", undefined), "Google Inc.\n");
});
