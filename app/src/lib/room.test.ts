// Run in app/: npm run test:room
import { test } from "node:test";
import assert from "node:assert/strict";
import { sourceKey, stepKey, normalizeSensorCode, commissionFinished, regView, isNoMatter } from "./room.ts";

test("sourceKey known", () => {
  assert.equal(sourceKey("matter_binding"), "room.source.sensor");
  assert.equal(sourceKey("fixed"), "room.source.fixed");
  assert.equal(sourceKey("manual"), "room.source.manual");
  assert.equal(sourceKey("grove"), "room.source.grove");
});
test("sourceKey unknown", () => {
  assert.equal(sourceKey("zzz"), "room.source.unknown");
  assert.equal(sourceKey(undefined), "room.source.unknown");
  assert.equal(sourceKey(5), "room.source.unknown");
});

test("stepKey known", () => {
  for (const s of ["pase", "fabric", "failsafe", "csr", "root", "noc", "case", "complete", "done", "failed"]) {
    assert.equal(stepKey(s), `room.step.${s}`);
  }
});
test("stepKey unknown", () => {
  assert.equal(stepKey("zzz"), "room.step.unknown");
  assert.equal(stepKey(null), "room.step.unknown");
  assert.equal(stepKey("__proto__"), "room.step.unknown");
});

test("normalize 11 digits spaced", () => assert.equal(normalizeSensorCode("1234 5678 901"), "12345678901"));
test("normalize 11 digits dashed", () => assert.equal(normalizeSensorCode("1234-567-8901"), "12345678901"));
test("normalize too short", () => assert.equal(normalizeSensorCode("123"), null));
test("normalize 21 digits spaced", () =>
  assert.equal(normalizeSensorCode("1234 5678 9012 3456 7890 1"), "123456789012345678901"));
test("normalize rejects letters", () => assert.equal(normalizeSensorCode("1234567890a"), null));
test("normalize rejects 12 digits", () => assert.equal(normalizeSensorCode("123456789012"), null));
test("normalize empty", () => assert.equal(normalizeSensorCode(""), null));
test("normalize full-width 11 digits", () =>
  assert.equal(normalizeSensorCode("１２３４５６７８９０１"), "12345678901"));
test("normalize full-width with dashes and ideographic space", () => {
  assert.equal(normalizeSensorCode("１２３４－５６７－８９０１"), "12345678901");
  assert.equal(normalizeSensorCode("１２３４ー５６７‐８９０−１"), "12345678901");
  assert.equal(normalizeSensorCode("１２３４　５６７８　９０１"), "12345678901");
});

test("commissionFinished", () => {
  assert.equal(commissionFinished({ step: "done" }), "ok");
  assert.equal(commissionFinished({ step: "complete" }), "running");
  assert.equal(commissionFinished({ step: "failed" }), "failed");
  assert.equal(commissionFinished({ step: "case", failed_at: "case" }), "failed");
  assert.equal(commissionFinished({ step: "pase" }), "running");
  assert.equal(commissionFinished({ step: "zzz" }), "running");
  assert.equal(commissionFinished({}), "running");
  assert.equal(commissionFinished({ failed_at: null }), "running");
});

// rpc.cpp always sends failed_at: stepName(Idle) is "idle" until a step fails.
test("commissionFinished: failed_at idle or none is not a failure", () => {
  assert.equal(commissionFinished({ step: "pase", failed_at: "idle" }), "running");
  assert.equal(commissionFinished({ step: "noc", failed_at: "none" }), "running");
  assert.equal(commissionFinished({ step: "case", failed_at: "" }), "running");
  assert.equal(commissionFinished({ step: "done", failed_at: "idle" }), "ok");
  assert.equal(commissionFinished({ step: "failed", failed_at: "noc" }), "failed");
});

test("regView: only a boolean `registered` decides", () => {
  assert.equal(regView({ registered: true }), "registered");
  assert.equal(regView({ registered: false }), "unregistered");
  assert.equal(regView({}), "unknown");
  assert.equal(regView(null), "unknown");
  assert.equal(regView(undefined), "unknown");
  assert.equal(regView({ registered: "true" }), "unknown");
  assert.equal(regView({ registered: 1 }), "unknown");
  assert.equal(regView({ registered: null }), "unknown");
});

// After room.forget, commission_status.step can still read "done": the step never decides.
test("regView: the commissioning step is not looked at", () => {
  assert.equal(regView({ step: "done", registered: false }), "unregistered");
  assert.equal(regView({ step: "done" }), "unknown");
});

test("isNoMatter: the token alone or with a detail", () => {
  assert.equal(isNoMatter("NO_MATTER"), true);
  assert.equal(isNoMatter("NO_MATTER: matter is not running"), true);
  assert.equal(isNoMatter("room_busy"), false);
  assert.equal(isNoMatter("no_matter"), false);
  assert.equal(isNoMatter("NO_MATTERS"), false);
  assert.equal(isNoMatter(""), false);
});
