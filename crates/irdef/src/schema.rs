//! What the control screen needs to know about a model: its fields, their kinds and ranges, the commands and the
//! display names. Pure: it reads the model JSON and nothing else (the C++ core is not involved).
use serde::Serialize;
use serde_json::Value;

/// The display names of a field or command in the languages a definition may carry.
#[derive(Debug, Clone, Default, PartialEq, Eq, Serialize)]
pub struct Labels {
    pub ja: Option<String>,
    pub en: Option<String>,
}

impl Labels {
    /// The name for `lang` ("ja" or "en"); the other language when that one is missing; `None` when neither exists
    /// (the caller then shows the key).
    pub fn pick(&self, lang: &str) -> Option<&str> {
        let (first, second) = if lang == "ja" { (&self.ja, &self.en) } else { (&self.en, &self.ja) };
        first.as_deref().or(second.as_deref())
    }
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
#[serde(rename_all = "snake_case")]
pub enum FieldKind {
    Bool,
    /// `min`/`max` apply when the mode has no entry in `per_mode` (`(mode, min, max)`).
    Int { min: i64, max: i64, per_mode: Vec<(String, i64, i64)> },
    /// The value names, in the order of the definition.
    Enum(Vec<String>),
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct FieldInfo {
    pub name: String,
    pub kind: FieldKind,
    pub labels: Labels,
    /// One of the four fields every model has: `power`, `mode`, `temp`, `fan`.
    pub required: bool,
    /// The model's `when`: the field applies only when every listed field has one of the listed values
    /// (`(field, values)` pairs; enum names, booleans or numbers). `None` when the field always applies.
    pub when: Option<Vec<(String, Vec<Value>)>>,
    /// The model's own names for enum values, from `labels` keys written `<field>.<value>` (such as `mode.fan`).
    /// Only values that have a label are listed; the others keep the screen's generic name.
    pub value_labels: Vec<(String, Labels)>,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct ModelSchema {
    pub fields: Vec<FieldInfo>,
    pub commands: Vec<(String, Labels)>,
}

/// The fields every model must have (the core refuses a definition without them).
pub const REQUIRED: [&str; 4] = ["power", "mode", "temp", "fan"];

pub fn model_schema(model_json: &Value) -> Result<ModelSchema, String> {
    let fields = model_json
        .get("fields")
        .and_then(Value::as_object)
        .filter(|f| !f.is_empty())
        .ok_or_else(|| "the model has no fields".to_string())?;
    let labels = model_json.get("labels");
    let labels_of = |name: &str| labels.and_then(|l| l.get(name)).map(read_labels).unwrap_or_default();

    let mut out = Vec::new();
    for (name, def) in fields {
        out.push(FieldInfo {
            name: name.clone(),
            kind: read_kind(name, def)?,
            labels: labels_of(name),
            required: REQUIRED.contains(&name.as_str()),
            when: read_when(name, def)?,
            value_labels: read_value_labels(name, def, labels),
        });
    }
    let commands = model_json
        .get("commands")
        .and_then(Value::as_object)
        .map(|c| c.keys().map(|name| (name.clone(), labels_of(name))).collect())
        .unwrap_or_default();
    Ok(ModelSchema { fields: out, commands })
}

fn read_value_labels(name: &str, def: &Value, labels: Option<&Value>) -> Vec<(String, Labels)> {
    let (Some(labels), Some(values)) = (labels, def.get("values").and_then(Value::as_object)) else {
        return Vec::new();
    };
    values
        .keys()
        .filter_map(|v| labels.get(format!("{name}.{v}")).map(|l| (v.clone(), read_labels(l))))
        .collect()
}

fn read_when(name: &str, def: &Value) -> Result<Option<Vec<(String, Vec<Value>)>>, String> {
    let Some(when) = def.get("when") else { return Ok(None) };
    let object = when.as_object().ok_or_else(|| format!("field {name}: when is not an object"))?;
    let mut out = Vec::new();
    for (other, values) in object {
        let list = values.as_array().ok_or_else(|| format!("field {name}: when.{other} is not a list"))?;
        out.push((other.clone(), list.clone()));
    }
    Ok((!out.is_empty()).then_some(out))
}

fn read_labels(v: &Value) -> Labels {
    let text = |key: &str| v.get(key).and_then(Value::as_str).map(str::to_string);
    Labels { ja: text("ja"), en: text("en") }
}

fn read_kind(name: &str, def: &Value) -> Result<FieldKind, String> {
    match def.get("type").and_then(Value::as_str) {
        Some("bool") => Ok(FieldKind::Bool),
        Some("enum") => {
            let values = def
                .get("values")
                .and_then(Value::as_object)
                .filter(|v| !v.is_empty())
                .ok_or_else(|| format!("field {name}: an enum needs values"))?;
            Ok(FieldKind::Enum(values.keys().cloned().collect()))
        }
        Some("int") => {
            let (width_min, width_max) = width_range(def);
            let min = def.get("min").and_then(Value::as_i64).or(width_min);
            let max = def.get("max").and_then(Value::as_i64).or(width_max);
            let (Some(min), Some(max)) = (min, max) else {
                return Err(format!("field {name}: an int needs min and max, or a width"));
            };
            let mut per_mode = Vec::new();
            if let Some(ranges) = def.get("ranges").and_then(Value::as_object) {
                for (mode, range) in ranges {
                    let bounds = range.as_array().and_then(|r| Some((r.first()?.as_i64()?, r.get(1)?.as_i64()?)));
                    let (lo, hi) = bounds.ok_or_else(|| format!("field {name}: the range of {mode} is not [min, max]"))?;
                    per_mode.push((mode.clone(), lo, hi));
                }
            }
            Ok(FieldKind::Int { min, max, per_mode })
        }
        other => Err(format!("field {name}: unknown type {other:?}")),
    }
}

/// The range the bits allow, in the unit of the value (after `scale`). `None` without a usable `width`.
fn width_range(def: &Value) -> (Option<i64>, Option<i64>) {
    let Some(width) = def.get("width").and_then(Value::as_u64).filter(|w| (1..=32).contains(w)) else {
        return (None, None);
    };
    let scale = def.get("scale").and_then(Value::as_i64).filter(|s| *s >= 1).unwrap_or(1);
    if def.get("signed").and_then(Value::as_bool) == Some(true) {
        (Some(-(1i64 << (width - 1)) / scale), Some(((1i64 << (width - 1)) - 1) / scale))
    } else {
        (Some(0), Some(((1i64 << width) - 1) / scale))
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::files::{read_text, yaml_to_json};
    use serde_json::json;
    use std::path::Path;

    fn arc469a19() -> Value {
        let path = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../models/daikin/arc469a19/model.yaml");
        yaml_to_json(&read_text(&path).unwrap()).unwrap()
    }

    fn field<'a>(s: &'a ModelSchema, name: &str) -> &'a FieldInfo {
        s.fields.iter().find(|f| f.name == name).unwrap_or_else(|| panic!("no field {name}"))
    }

    #[test]
    fn arc469a19_schema() {
        let s = model_schema(&arc469a19()).unwrap();
        assert_eq!(field(&s, "power").kind, FieldKind::Bool);
        assert!(field(&s, "power").required);
        match &field(&s, "mode").kind {
            FieldKind::Enum(values) => {
                assert!(values.contains(&"cool".to_string()) && values.contains(&"heat".to_string()), "{values:?}")
            }
            other => panic!("mode: {other:?}"),
        }
        match &field(&s, "temp").kind {
            FieldKind::Int { min, max, per_mode } => {
                assert_eq!((*min, *max), (18, 32));
                assert!(per_mode.contains(&("heat".to_string(), 14, 30)), "{per_mode:?}");
                // Cool has no entry of its own: it uses 18..32 (min/max).
                assert!(per_mode.iter().all(|(m, _, _)| m != "cool"), "{per_mode:?}");
            }
            other => panic!("temp: {other:?}"),
        }
        assert!(field(&s, "temp").required && field(&s, "fan").required);
        assert_eq!(
            field(&s, "temp").when,
            Some(vec![("mode".to_string(), vec![json!("cool"), json!("heat"), json!("fan")])])
        );
        assert_eq!(field(&s, "offset").when.as_ref().unwrap()[0].1, vec![json!("auto"), json!("dry")]);
        assert_eq!(field(&s, "kaimin").when, Some(vec![("on_timer".to_string(), vec![json!(0)])]));
        assert_eq!(field(&s, "power").when, None);
        // The model names its fan mode as the remote does (the air purifier), not "Fan".
        let fan_mode = field(&s, "mode").value_labels.iter().find(|(v, _)| v == "fan").map(|(_, l)| l.clone());
        assert_eq!(fan_mode.as_ref().and_then(|l| l.ja.as_deref()), Some("空清"));
        assert_eq!(fan_mode.as_ref().and_then(|l| l.en.as_deref()), Some("Air purify"));
        assert!(field(&s, "mode").value_labels.iter().all(|(v, _)| v == "fan"), "only labeled values are listed");
        assert!(field(&s, "power").value_labels.is_empty());
        assert_eq!(field(&s, "mode").when, None);
        let kaimin = field(&s, "kaimin");
        assert!(!kaimin.required);
        assert_eq!(kaimin.labels.ja.as_deref(), Some("快眠"));
        assert_eq!(kaimin.labels.en.as_deref(), Some("Sleep"));
        let names: Vec<&str> = s.commands.iter().map(|(n, _)| n.as_str()).collect();
        assert_eq!(names, ["clean", "sign"]);
        assert_eq!(s.commands[0].1.en.as_deref(), Some("Internal clean"));
    }

    #[test]
    fn labels_fallback() {
        let both = Labels { ja: Some("快眠".into()), en: Some("Sleep".into()) };
        assert_eq!(both.pick("ja"), Some("快眠"));
        assert_eq!(both.pick("en"), Some("Sleep"));
        let ja_only = Labels { ja: Some("快眠".into()), en: None };
        assert_eq!(ja_only.pick("en"), Some("快眠"), "no English: the Japanese name");
        let en_only = Labels { ja: None, en: Some("Sleep".into()) };
        assert_eq!(en_only.pick("ja"), Some("Sleep"), "no Japanese: the English name");
        assert_eq!(Labels::default().pick("en"), None, "neither: the caller shows the key");
        assert_eq!(Labels::default().pick("ja"), None);
    }

    #[test]
    fn schema_without_labels_and_with_broken_model() {
        let m = json!({"fields": {"power": {"type": "bool"}}, "commands": {"x": {}}});
        let s = model_schema(&m).unwrap();
        assert_eq!(s.fields[0].labels, Labels::default());
        assert_eq!(s.commands[0].1, Labels::default());
        assert!(model_schema(&json!({"model": "x"})).is_err(), "no fields");
        assert!(model_schema(&json!({"fields": {"a": {"type": "color"}}})).is_err(), "unknown type");
    }

    #[test]
    fn int_range_comes_from_the_width_when_min_max_are_absent() {
        let m = json!({"fields": {"n": {"type": "int", "width": 4, "scale": 2}, "s": {"type": "int", "width": 5, "signed": true}}});
        let s = model_schema(&m).unwrap();
        assert_eq!(field(&s, "n").kind, FieldKind::Int { min: 0, max: 7, per_mode: vec![] });
        assert_eq!(field(&s, "s").kind, FieldKind::Int { min: -16, max: 15, per_mode: vec![] });
    }
}
