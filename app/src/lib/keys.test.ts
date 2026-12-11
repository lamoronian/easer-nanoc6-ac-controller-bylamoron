import { test } from "node:test";
import assert from "node:assert/strict";
import { isReloadKey } from "./keys.ts";

test("isReloadKey catches F5 and Ctrl/Cmd(+Shift)+R", () => {
  assert.equal(isReloadKey({ key: "F5", ctrlKey: false, metaKey: false }), true);
  assert.equal(isReloadKey({ key: "r", ctrlKey: true, metaKey: false }), true);
  assert.equal(isReloadKey({ key: "R", ctrlKey: true, metaKey: false }), true); // with Shift
  assert.equal(isReloadKey({ key: "r", ctrlKey: false, metaKey: true }), true);
});
test("isReloadKey leaves other keys alone", () => {
  assert.equal(isReloadKey({ key: "r", ctrlKey: false, metaKey: false }), false);
  assert.equal(isReloadKey({ key: "F4", ctrlKey: false, metaKey: false }), false);
  assert.equal(isReloadKey({ key: "c", ctrlKey: true, metaKey: false }), false);
});
