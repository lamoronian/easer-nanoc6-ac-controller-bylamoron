// irdef rules: applying a model's `rules` when the user changes fields. C++17, no Arduino dependency.
#pragma once
#include "irdef/codec.h"
#include "irdef/model.h"

namespace irdef {

// Overlays `change` on `prev` into `out`, then applies the model's rules. Rules only run here (never when
// decoding a signal).
//  - A `when`+`set` rule fires when at least one field named in its `when` is in `change` with a value that
//    differs from `prev` (or `prev` lacks it), and the `when` holds on the merged state. Re-sending an
//    unchanged value does not fire it. Rules run in order and each sees the sets of the earlier ones;
//    "changed" is judged on `prev` and `change` only. Its `set` values win over values in `change`.
//  - An `exclusive` rule is an error if two or more of its fields are non-zero in the result (bool true,
//    int != 0, enum with raw value != 0). The message names them.
//  - Int ranges (per-mode `ranges`, else min/max) are checked for the resulting mode, only for fields whose
//    own `when` holds. An int the caller put explicitly in `change` and outside its range is an
//    out_of_range error. Every other int in the result (values set by rules, values carried over from
//    `prev`) is clamped into its range instead, never an error.
// `out` is left untouched on failure. Error codes: unknown_field, bad_type, bad_value, out_of_range,
// exclusive.
bool applyChange(const Model& model, const State& prev, const State& change, State& out, Error& err);

}  // namespace irdef
