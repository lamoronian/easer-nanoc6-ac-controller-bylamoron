//! Analysis of captured IR signals: timing detection, bit extraction, field suggestions and drafts of the
//! model folder.
pub mod draft;
pub mod fields;
pub mod frames;
pub mod save;
pub mod timing;

pub use draft::{
    captures_text, command_set, draft_model, expect_text, key_is_valid, name_is_valid,
    trim_fixed_under_fields, CommandInput, DraftMeta, FrameInput,
};
pub use fields::{
    suggest_field, Encoding, FieldSuggestion, LabeledCapture, NumericRange, SettingValue,
};
pub use frames::{
    choose_bit_order, detect_checksum, detect_fixed, group_by_shape, ChecksumGuess, ChecksumKind,
    FixedGuess, Shape,
};
pub use save::{save_model_folder, SaveError};
pub use timing::{
    bits_to_bytes, check_signal, detect_timing, split_frames, AnalyzeError, BitOrder,
    DetectedTiming,
};
