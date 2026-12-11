#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include "irdef/codec.h"
#include "irdef/model.h"
#include "irdef/rules.h"
#include "minitest.h"

namespace {

using irdef::Error;
using irdef::Model;
using irdef::State;

const Model& model() {
  static Model m;
  static bool loaded = false;
  if (!loaded) {
    std::ifstream f("core/test/fixtures/rules_model.json", std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    Error e;
    if (!irdef::loadModel(ss.str().c_str(), m, e)) {
      std::cerr << "cannot load rules_model.json: " << e.code << ": " << e.message << "\n";
      std::abort();
    }
    loaded = true;
  }
  return m;
}

// Runs applyChange; returns "" on success (state in `out`), else the error code (message in `msg`).
std::string run(const State& prev, const State& change, State& out, std::string* msg = nullptr) {
  Error e;
  if (irdef::applyChange(model(), prev, change, out, e)) return "";
  if (msg) *msg = e.message;
  return e.code;
}

std::string str(const State& s, const char* k) { return std::get<std::string>(s.at(k)); }
int32_t num(const State& s, const char* k) { return std::get<int32_t>(s.at(k)); }
bool flag(const State& s, const char* k) { return std::get<bool>(s.at(k)); }

}  // namespace

TEST(rule_set) {
  State prev, change, out;
  prev["fan"] = std::string("3");
  prev["swing"] = true;
  prev["temp"] = int32_t(24);
  change["odekake"] = true;
  ASSERT_EQ(run(prev, change, out), std::string(""));
  ASSERT_EQ(num(out, "temp"), 32);
  ASSERT_EQ(str(out, "fan"), std::string("auto"));
  ASSERT_EQ(flag(out, "swing"), false);
  ASSERT_EQ(flag(out, "odekake"), true);
}

TEST(rule_only_on_change) {
  State prev, change, out;
  prev["odekake"] = true;
  prev["temp"] = int32_t(32);
  change["temp"] = int32_t(28);
  ASSERT_EQ(run(prev, change, out), std::string(""));
  ASSERT_EQ(num(out, "temp"), 28);
  ASSERT_EQ(flag(out, "odekake"), true);
}

TEST(rule_exclusive) {
  State prev, change, out;
  prev["kaimin"] = int32_t(2);
  change["on_timer"] = int32_t(60);
  std::string msg;
  ASSERT_EQ(run(prev, change, out, &msg), std::string("exclusive"));
  ASSERT_TRUE(msg.find("kaimin") != std::string::npos);
  ASSERT_TRUE(msg.find("on_timer") != std::string::npos);
}

TEST(rule_exclusive_allows_one) {
  State prev, change, out;
  prev["kaimin"] = int32_t(2);
  change["kaimin"] = int32_t(0);
  change["on_timer"] = int32_t(60);
  ASSERT_EQ(run(prev, change, out), std::string(""));
  ASSERT_EQ(num(out, "on_timer"), 60);
}

TEST(rule_set_overrides_change) {
  State prev, change, out;
  prev["temp"] = int32_t(24);
  change["odekake"] = true;
  change["temp"] = int32_t(20);  // the rule's set still wins
  ASSERT_EQ(run(prev, change, out), std::string(""));
  ASSERT_EQ(num(out, "temp"), 32);
}

TEST(rule_not_fired_when_false_in_change) {
  // odekake is in `change` but false: the `when` does not hold, nothing is set.
  State prev, change, out;
  prev["odekake"] = true;
  prev["temp"] = int32_t(30);
  change["odekake"] = false;
  ASSERT_EQ(run(prev, change, out), std::string(""));
  ASSERT_EQ(num(out, "temp"), 30);
  ASSERT_TRUE(out.find("fan") == out.end());
}

TEST(prev_is_kept_and_not_modified) {
  State prev, change, out;
  prev["power"] = false;
  prev["mode"] = std::string("cool");
  prev["temp"] = int32_t(24);
  State prevCopy = prev;
  change["power"] = true;
  ASSERT_EQ(run(prev, change, out), std::string(""));
  ASSERT_TRUE(prev == prevCopy);
  ASSERT_EQ(flag(out, "power"), true);
  ASSERT_EQ(str(out, "mode"), std::string("cool"));
  ASSERT_EQ(num(out, "temp"), 24);
}

TEST(range_after_change) {
  State prev, change, out;
  prev["mode"] = std::string("heat");
  prev["temp"] = int32_t(24);
  change["temp"] = int32_t(31);  // heat allows 14..30 (ranges beat min/max 18..32)
  ASSERT_EQ(run(prev, change, out), std::string("out_of_range"));
  change["temp"] = int32_t(14);
  ASSERT_EQ(run(prev, change, out), std::string(""));
  ASSERT_EQ(num(out, "temp"), 14);
}

TEST(rule_set_is_clamped_not_an_error) {
  // The rule sets temp 32, which is above heat's 30: the rule's value is clamped.
  State prev, change, out;
  prev["mode"] = std::string("heat");
  prev["temp"] = int32_t(22);
  change["odekake"] = true;
  ASSERT_EQ(run(prev, change, out), std::string(""));
  ASSERT_EQ(num(out, "temp"), 30);
  ASSERT_EQ(str(out, "fan"), std::string("auto"));
  ASSERT_EQ(flag(out, "swing"), false);
}

TEST(carried_value_is_clamped_on_mode_change) {
  State prev, change, out;
  prev["mode"] = std::string("cool");
  prev["temp"] = int32_t(32);
  change["mode"] = std::string("heat");
  ASSERT_EQ(run(prev, change, out), std::string(""));
  ASSERT_EQ(num(out, "temp"), 30);
}

TEST(out_of_range_prev_is_clamped_unrelated_change) {
  // A decoded signal can carry 31 in heat; changing power must not fail because of it.
  State prev, change, out;
  prev["mode"] = std::string("heat");
  prev["temp"] = int32_t(31);
  change["power"] = false;
  ASSERT_EQ(run(prev, change, out), std::string(""));
  ASSERT_EQ(num(out, "temp"), 30);
  ASSERT_EQ(flag(out, "power"), false);
}

TEST(explicit_out_of_range_is_an_error) {
  State prev, change, out;
  prev["mode"] = std::string("heat");
  prev["temp"] = int32_t(24);
  change["temp"] = int32_t(31);
  ASSERT_EQ(run(prev, change, out), std::string("out_of_range"));
  ASSERT_TRUE(out.empty());  // untouched on failure
  // Explicit value checked against the mode the change leads to.
  change.clear();
  change["mode"] = std::string("heat");
  change["temp"] = int32_t(31);
  prev["mode"] = std::string("cool");
  ASSERT_EQ(run(prev, change, out), std::string("out_of_range"));
  change["mode"] = std::string("cool");
  ASSERT_EQ(run(prev, change, out), std::string(""));
  ASSERT_EQ(num(out, "temp"), 31);
}

TEST(resend_of_unchanged_value_does_not_refire_rule) {
  // A full state with odekake already on, plus the user's temp and fan: the user's values survive.
  State prev, change, out;
  prev["mode"] = std::string("cool");
  prev["odekake"] = true;
  prev["temp"] = int32_t(32);
  prev["fan"] = std::string("auto");
  change = prev;
  change["temp"] = int32_t(26);
  change["fan"] = std::string("2");
  ASSERT_EQ(run(prev, change, out), std::string(""));
  ASSERT_EQ(num(out, "temp"), 26);
  ASSERT_EQ(str(out, "fan"), std::string("2"));
  ASSERT_EQ(flag(out, "odekake"), true);
}

TEST(rule_fires_when_when_field_goes_false_to_true) {
  State prev, change, out;
  prev["odekake"] = false;
  prev["mode"] = std::string("cool");
  prev["temp"] = int32_t(24);
  change["odekake"] = true;
  ASSERT_EQ(run(prev, change, out), std::string(""));
  ASSERT_EQ(num(out, "temp"), 32);
}

TEST(later_rule_sees_earlier_set) {
  // Rule 2 needs temp 32, which only rule 1 provides; it is triggered by odekake in `change`.
  State prev, change, out;
  prev["mode"] = std::string("cool");
  prev["temp"] = int32_t(24);
  change["odekake"] = true;
  ASSERT_EQ(run(prev, change, out), std::string(""));
  ASSERT_EQ(flag(out, "eco"), true);
  // Without the trigger in the change, rule 2 is not evaluated.
  State prev2, change2;
  prev2["mode"] = std::string("cool");
  prev2["odekake"] = true;
  prev2["temp"] = int32_t(32);
  change2["power"] = true;
  ASSERT_EQ(run(prev2, change2, out), std::string(""));
  ASSERT_TRUE(out.find("eco") == out.end());
}

TEST(exclusive_with_enum_field) {
  State prev, change, out;
  prev["sleep"] = std::string("on");
  change["boost"] = true;
  std::string msg;
  ASSERT_EQ(run(prev, change, out, &msg), std::string("exclusive"));
  ASSERT_TRUE(msg.find("sleep") != std::string::npos);
  ASSERT_TRUE(msg.find("boost") != std::string::npos);
  prev["sleep"] = std::string("off");  // raw 0
  ASSERT_EQ(run(prev, change, out), std::string(""));
}

TEST(exclusive_when_change_carries_both) {
  State prev, change, out;
  change["kaimin"] = int32_t(1);
  change["on_timer"] = int32_t(30);
  ASSERT_EQ(run(prev, change, out), std::string("exclusive"));
}

TEST(stale_prev_field_is_kept_and_not_checked) {
  // temp 99 in prev is out of range, but after the change to auto mode its `when` no longer holds.
  State prev, change, out;
  prev["mode"] = std::string("cool");
  prev["temp"] = int32_t(99);
  change["mode"] = std::string("auto");
  ASSERT_EQ(run(prev, change, out), std::string(""));
  ASSERT_EQ(num(out, "temp"), 99);
}
TEST(range_skipped_when_field_when_fails) {
  // temp's own `when` (mode cool/heat/fan) does not hold in auto mode, so 99 is not checked.
  State prev, change, out;
  prev["mode"] = std::string("auto");
  change["temp"] = int32_t(99);
  ASSERT_EQ(run(prev, change, out), std::string(""));
}

TEST(unknown_field_and_bad_types) {
  State prev, change, out;
  change["nope"] = true;
  ASSERT_EQ(run(prev, change, out), std::string("unknown_field"));
  change.clear();
  change["power"] = int32_t(1);
  ASSERT_EQ(run(prev, change, out), std::string("bad_type"));
  change.clear();
  change["temp"] = std::string("hot");
  ASSERT_EQ(run(prev, change, out), std::string("bad_type"));
  change.clear();
  change["mode"] = true;
  ASSERT_EQ(run(prev, change, out), std::string("bad_type"));
  change.clear();
  change["mode"] = std::string("turbo");
  ASSERT_EQ(run(prev, change, out), std::string("bad_value"));
}
