import { test } from "node:test";
import assert from "node:assert/strict";
import { TABS, tabFromPath, tabPath } from "./tabs.ts";

test("tabPath puts intro at the root and the others under their id", () => {
  assert.equal(tabPath("intro"), "/");
  assert.equal(tabPath("flash"), "/flash");
  assert.equal(tabPath("log"), "/log");
});
test("tabFromPath reverses tabPath for every tab", () => {
  for (const t of TABS) assert.equal(tabFromPath(tabPath(t)), t);
});
test("tabFromPath accepts a trailing slash or .html and falls back to intro", () => {
  assert.equal(tabFromPath("/room/"), "room");
  assert.equal(tabFromPath("/room.html"), "room");
  assert.equal(tabFromPath("/nope"), "intro");
  assert.equal(tabFromPath(""), "intro");
  assert.equal(tabFromPath(null), "intro");
});
