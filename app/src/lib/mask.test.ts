// Run in app/: npm run test:mask
import { test } from "node:test";
import assert from "node:assert/strict";
import { maskCodes } from "./mask.ts";

test("mask 11 digits", () => assert.equal(maskCodes("code 34970112332 ok"), "code <code> ok"));
test("mask dashed", () => assert.equal(maskCodes("3497-011-2332"), "<code>"));
test("mask MT payload", () => assert.equal(maskCodes("MT:Y.K9042C00KA0648G00"), "MT:<code>"));
test("keep short numbers", () => assert.equal(maskCodes("heap 153184 uptime 941638"), "heap 153184 uptime 941638"));
test("mask next to non-ascii text", () => assert.equal(maskCodes("ペアリング 34970112332 完了"), "ペアリング <code> 完了"));

test("mask MT%3A", () =>
  assert.equal(
    maskCodes("qr=https://x/qrcode.html?data=MT%3AY.K9042C00KA0648G00"),
    "qr=https://x/qrcode.html?data=MT%3A<code>",
  ));
test("mask MT%3a lower", () => assert.equal(maskCodes("data=MT%3aY.K90"), "data=MT%3a<code>"));
test("mask 21 digits", () => assert.equal(maskCodes("c 123456789012345678901 ok"), "c <code> ok"));
test("mask 21 digits spaced", () => assert.equal(maskCodes("1234 5678 9012 3456 7890 1"), "<code>"));
test("mask 11 digits spaced", () => assert.equal(maskCodes("code 3497 011 2332."), "code <code>."));
test("keep ten digits", () => assert.equal(maskCodes("uptime_ms 1234567890"), "uptime_ms 1234567890"));
test("mask MTR lines", () => {
  assert.equal(maskCodes("[MTR] 未登録。セットアップコード 12345678901"), "[MTR] 未登録。セットアップコード <code>");
  assert.equal(
    maskCodes("[MTR] code=12345678901 qr=https://x/qrcode.html?data=MT%3AABC.123"),
    "[MTR] code=<code> qr=https://x/qrcode.html?data=MT%3A<code>",
  );
});
test("keep json numbers", () => assert.equal(maskCodes('{"heap":153184,"min":941638}'), '{"heap":153184,"min":941638}'));
