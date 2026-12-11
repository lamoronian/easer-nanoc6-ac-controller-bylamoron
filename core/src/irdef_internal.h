// Internal helpers shared by codec.cpp and rules.cpp. Not a public header.
#pragma once
#include <map>
#include <string>
#include "irdef/model.h"

namespace irdef {
namespace detail {

// Numeric view of the values decided so far, used to evaluate `when`: bool -> 1/0, int -> the logical
// integer, enum -> the raw value (the same meaning as DefValue::num).
using Eff = std::map<std::string, long long>;

inline bool whenHolds(const When& w, const Eff& eff) {
  for (const auto& t : w) {
    auto it = eff.find(t.field);
    if (it == eff.end()) return false;
    bool any = false;
    for (const auto& v : t.values)
      if (v.num == it->second) any = true;
    if (!any) return false;
  }
  return true;
}

// Inclusive logical range of an int field for the current mode; unbounded on a side without has*.
struct Bounds {
  bool hasMin = false, hasMax = false;
  long long min = 0, max = 0;
  bool contains(long long n) const { return !((hasMin && n < min) || (hasMax && n > max)); }
};

// Per-mode `ranges` (matched on the effective `mode`) win over min/max.
inline Bounds boundsFor(const Model& m, const Field& f, const Eff& eff) {
  Bounds b;
  b.hasMin = f.has_min;
  b.hasMax = f.has_max;
  b.min = f.min;
  b.max = f.max;
  const Field* mode = m.field("mode");
  auto it = eff.find("mode");
  if (mode && it != eff.end()) {
    for (const auto& ev : mode->values) {
      if (ev.raw != it->second) continue;
      for (const auto& r : f.ranges)
        if (r.mode == ev.name) {
          b.hasMin = b.hasMax = true;
          b.min = r.min;
          b.max = r.max;
        }
    }
  }
  return b;
}

}  // namespace detail
}  // namespace irdef
