//! Acceptance test of the guided definition maker (spec sections 4.7, 4.8 and 6): the ARC469A19 captures,
//! labeled the way a user would label them, are run through the analysis functions, and the draft that comes
//! out passes the same checks as the hand-written definition.
use irdef_lib::analyze::{
    bits_to_bytes, captures_text, choose_bit_order, command_set, detect_checksum, detect_fixed,
    detect_timing, draft_model, expect_text, group_by_shape, save_model_folder, split_frames,
    suggest_field, trim_fixed_under_fields, CommandInput, DraftMeta, FieldSuggestion, FrameInput,
    LabeledCapture, SettingValue,
};
use irdef_lib::check::check_dir;
use irdef_lib::ffi::Model;
use irdef_lib::files;
use serde_json::Value;
use std::collections::BTreeMap;
use std::path::PathBuf;
use std::sync::atomic::{AtomicUsize, Ordering};

const ROOT: &str = env!("CARGO_MANIFEST_DIR");

fn read(file: &str) -> String {
    std::fs::read_to_string(format!("{ROOT}/../../models/daikin/arc469a19/{file}")).expect(file)
}

fn hand_written() -> Value {
    files::yaml_to_json(&read("model.yaml")).expect("model.yaml")
}

/// The kind of each item, as the app's screen would know it.
fn setting(key: &str, text: &str) -> SettingValue {
    match key {
        "power" | "swing" | "odekake" | "streamer" | "kazenaisu" => SettingValue::Bool(text == "1"),
        "mode" | "fan" => SettingValue::Name(text.to_string()),
        _ => SettingValue::Int(text.parse().expect("number")),
    }
}

/// The captures labeled from `expect.txt`: the items written there are "what the user told the app".
fn labeled_captures() -> Vec<LabeledCapture> {
    let expects = files::parse_expect(&read("expect.txt")).expect("expect.txt");
    files::parse_captures(&read("captures.txt"))
        .expect("captures.txt")
        .into_iter()
        .map(|c| {
            let mut cap = LabeledCapture {
                name: c.name.clone(),
                us: c.us,
                settings: BTreeMap::new(),
                command: None,
            };
            for line in expects.iter().filter(|l| l.name == c.name) {
                for (k, v) in &line.pairs {
                    if k == "cmd" {
                        cap.command = Some(v.clone());
                    } else {
                        cap.settings.insert(k.clone(), setting(k, v));
                    }
                }
            }
            cap
        })
        .collect()
}

/// Everything the guide makes: the draft `model.yaml` and the two data files.
struct Guided {
    yaml: String,
    captures: String,
    expect: String,
    fields: Vec<FieldSuggestion>,
    frames: Vec<FrameInput>,
}

/// The guide, using only the analysis functions: the pipeline the authoring screen runs.
fn run_guide() -> Guided {
    let caps = labeled_captures();
    let signals: Vec<Vec<u32>> = caps.iter().map(|c| c.us.clone()).collect();
    let timing = detect_timing(&signals).expect("timing");

    // Cut every capture into frames of bits; state captures and command captures have different shapes.
    let bits: Vec<Vec<Vec<bool>>> = caps
        .iter()
        .map(|c| split_frames(&timing, &c.us).expect("split"))
        .collect();
    let state_ix: Vec<usize> = (0..caps.len())
        .filter(|&i| caps[i].command.is_none())
        .collect();
    let cmd_ix: Vec<usize> = (0..caps.len())
        .filter(|&i| caps[i].command.is_some())
        .collect();
    let state_bits: Vec<Vec<Vec<bool>>> = state_ix.iter().map(|&i| bits[i].clone()).collect();
    let groups = group_by_shape(&state_bits);
    assert_eq!(
        groups.len(),
        1,
        "all state captures have one shape: {groups:?}"
    );
    assert_eq!(groups[0].0.lengths, vec![20, 19]);

    // The bit order: the first frame decides, and the second must agree.
    let order = choose_bit_order(&state_bits.iter().map(|f| f[0].clone()).collect::<Vec<_>>());
    assert_eq!(
        order,
        choose_bit_order(&state_bits.iter().map(|f| f[1].clone()).collect::<Vec<_>>())
    );

    // Frames A and B from the state captures, frame C from the command captures.
    let mut frames = Vec::new();
    let names = ["A", "B"];
    for (fi, name) in names.iter().enumerate() {
        let bytes: Vec<Vec<u8>> = state_bits
            .iter()
            .map(|f| bits_to_bytes(&f[fi], order).expect("bytes"))
            .collect();
        frames.push((
            name.to_string(),
            bytes[0].len(),
            detect_fixed(&bytes),
            detect_checksum(&bytes),
        ));
    }
    let cmd_bytes: Vec<Vec<u8>> = cmd_ix
        .iter()
        .map(|&i| bits_to_bytes(&bits[i][0], order).expect("bytes"))
        .collect();
    let c_checksum = detect_checksum(&cmd_bytes);
    frames.push((
        "C".to_string(),
        cmd_bytes[0].len(),
        detect_fixed(&cmd_bytes),
        c_checksum.clone(),
    ));

    // Commands in order of first appearance, each with the bytes that make it differ from the others.
    let mut commands: Vec<CommandInput> = Vec::new();
    for (k, &i) in cmd_ix.iter().enumerate() {
        let name = caps[i].command.clone().expect("command");
        if !commands.iter().any(|c| c.0 == name) {
            let set = command_set(&cmd_bytes, &cmd_bytes[k], c_checksum.as_ref());
            commands.push((name, "C".to_string(), set));
        }
    }

    let frame_names: Vec<String> = names.iter().map(|n| n.to_string()).collect();
    let fields: Vec<FieldSuggestion> = ["power", "mode", "temp", "fan", "swing"]
        .iter()
        .map(|n| {
            suggest_field(n, &caps, &timing, &frame_names, order)
                .unwrap_or_else(|e| panic!("{n}: {e}"))
        })
        .collect();

    let meta = DraftMeta {
        model: "daikin-arc469a19".to_string(),
        maker: "Daikin".to_string(),
        remote: "ARC469A19".to_string(),
        ac: vec!["AN22NKS-W".to_string()],
        author: "test".to_string(),
    };
    let yaml = draft_model(&meta, &timing, order, &frames, &fields, &commands).expect("draft");
    Guided {
        yaml,
        captures: captures_text(&caps, &timing, order).expect("captures.txt"),
        expect: expect_text(&caps).expect("expect.txt"),
        fields,
        frames,
    }
}

/// THE FIXED EDIT. The guide cannot express the parts below, so they are copied from the hand-written
/// `model.yaml` onto the draft (in the app the user types them into the YAML editor). Nothing else is copied:
/// the timing, frames' fixed bytes and checksums, bit order, the commands, and the place and encoding of
/// power, mode, temp, fan and swing all stay as the analysis made them. Returns a line for each override.
fn apply_fixed_edit(draft: &mut Value, hand: &Value) -> Vec<String> {
    let mut did = Vec::new();

    // 1. Display names of the model's own items and the commands.
    draft["labels"] = hand["labels"].clone();
    did.push("labels: the display names (not something a capture shows)".to_string());

    // 2. The mode condition of temp: only the user knows that temp is unused in auto and dry (where the same
    //    bits hold `offset`). Its min, max, ranges and default come from the analysis, not from here.
    draft["fields"]["temp"]["when"] = hand["fields"]["temp"]["when"].clone();
    did.push("fields.temp: when".to_string());

    // 3. Fixed bytes that depend on the mode (the guide's fixed bytes hold across all captures).
    let conditional: Vec<Value> = hand["frames"]["B"]["fixed"]
        .as_array()
        .expect("fixed")
        .iter()
        .filter(|e| e.get("when").is_some())
        .cloned()
        .collect();
    assert!(!conditional.is_empty());
    let n = conditional.len();
    draft["frames"]["B"]["fixed"]
        .as_array_mut()
        .expect("draft fixed")
        .extend(conditional);
    did.push(format!(
        "frames.B.fixed: {n} entries with a `when` (byte 6 and 7 in auto/dry and the other modes)"
    ));

    // 4. The items of the model that the guide did not make: offset, the timers, kaimin, odekake, streamer
    //    and kazenaisu.
    let own: Vec<String> = draft["fields"]
        .as_object()
        .expect("fields")
        .keys()
        .cloned()
        .collect();
    for (name, def) in hand["fields"].as_object().expect("fields") {
        if !own.contains(name) {
            draft["fields"][name.as_str()] = def.clone();
            did.push(format!("fields.{name}: the whole definition"));
        }
    }

    // 5. The rules of operation.
    draft["rules"] = hand["rules"].clone();
    did.push("rules: odekake, kazenaisu and the exclusive timer rule".to_string());

    // 6. Not a copy: the library helper that trims the fixed bits under fields added by hand (the timer
    //    captures use only a few timer values, so some timer bits looked fixed).
    let trimmed = trim_fixed_under_fields(draft).expect("trim");
    assert!(trimmed > 0, "the timer bits are expected to need trimming");
    did.push(format!(
        "trim_fixed_under_fields: {trimmed} fixed entries lose the bits that the copied items use"
    ));
    did
}

/// The draft with the fixed edit applied, as YAML text, and the list of what the edit overrode.
fn edited_yaml(guided: &Guided) -> (String, Vec<String>) {
    let mut model = files::yaml_to_json(&guided.yaml).expect("draft yaml");
    let did = apply_fixed_edit(&mut model, &hand_written());
    (serde_yaml::to_string(&model).expect("yaml"), did)
}

fn temp_dir(tag: &str) -> PathBuf {
    static COUNTER: AtomicUsize = AtomicUsize::new(0);
    std::env::temp_dir().join(format!(
        "irdef-guided-{tag}-{}-{}",
        std::process::id(),
        COUNTER.fetch_add(1, Ordering::SeqCst)
    ))
}

#[test]
fn guided_draft_passes_check() {
    let guided = run_guide();
    // The draft alone already loads in the core.
    let draft_json = files::yaml_to_json(&guided.yaml).expect("yaml");
    Model::load(&draft_json.to_string()).expect("the draft loads");

    let (yaml, did) = edited_yaml(&guided);
    assert!(did.len() >= 5, "{did:?}");
    let dir = temp_dir("check").join("arc469a19");
    save_model_folder(&dir, &yaml, &guided.captures, &guided.expect, false).expect("save");
    let report = check_dir(&dir);
    let text = report.render();
    let _ = std::fs::remove_dir_all(dir.parent().unwrap());
    assert!(report.passed(), "{text}");
    assert_eq!(report.captures, 73, "{text}");
    assert_eq!(report.rows.len(), 73);
    assert!(text.contains("PASS"), "{text}");
    // Every line of the original expect.txt is kept.
    let original = files::parse_expect(&read("expect.txt"))
        .expect("expect")
        .len();
    assert_eq!(report.expect, original, "{text}");
}

/// The analysis gives the same answers as the hand-written definition, up to harmless differences.
#[test]
fn guided_analysis_matches_the_hand_written_model() {
    let guided = run_guide();
    let draft = files::yaml_to_json(&guided.yaml).expect("yaml");
    let hand = hand_written();

    // Timing: within the core's tolerance of the hand-written one.
    let near = |a: &Value, b: &Value| {
        let (a, b) = (a.as_f64().unwrap(), b.as_f64().unwrap());
        (a - b).abs() <= b * 0.25
    };
    let (dt, ht) = (&draft["timings"]["main"], &hand["timings"]["daikin"]);
    for key in [
        "bit_mark",
        "zero_space",
        "one_space",
        "preamble_gap",
        "frame_gap",
    ] {
        assert!(
            near(&dt[key], &ht[key]),
            "{key}: {} vs {}",
            dt[key],
            ht[key]
        );
    }
    assert_eq!(
        dt["preamble"].as_array().unwrap().len(),
        ht["preamble"].as_array().unwrap().len()
    );
    assert_eq!(dt["bit_order"], ht["bit_order"]);

    // Frame lengths and the checksum.
    for name in ["A", "B", "C"] {
        assert_eq!(
            draft["frames"][name]["length"], hand["frames"][name]["length"],
            "frame {name}"
        );
        assert_eq!(draft["frames"][name]["checksum"]["type"], "sum8");
        let len = hand["frames"][name]["length"].as_u64().unwrap();
        assert_eq!(draft["frames"][name]["checksum"]["at"], len - 1);
        assert_eq!(draft["frames"][name]["checksum"]["from"], 0);
        assert_eq!(draft["frames"][name]["checksum"]["to"], len - 2);
    }
    assert_eq!(guided.frames.len(), 3);

    // The commands.
    assert_eq!(draft["commands"]["clean"]["frame"], "C");
    assert_eq!(
        draft["commands"]["clean"]["set"],
        hand["commands"]["clean"]["set"]
    );
    assert_eq!(
        draft["commands"]["sign"]["set"],
        hand["commands"]["sign"]["set"]
    );

    // The places of the five fields.
    for name in ["power", "mode", "temp", "fan", "swing"] {
        for key in ["type", "frame", "bit"] {
            assert_eq!(
                draft["fields"][name][key], hand["fields"][name][key],
                "{name}.{key}"
            );
        }
    }
    assert_eq!(
        draft["fields"]["fan"]["values"],
        hand["fields"]["fan"]["values"]
    );
    assert_eq!(
        draft["fields"]["temp"]["scale"],
        hand["fields"]["temp"]["scale"]
    );
    assert_eq!(
        draft["fields"]["temp"]["width"],
        hand["fields"]["temp"]["width"]
    );
    assert_eq!(
        draft["fields"]["swing"]["on"],
        hand["fields"]["swing"]["on"]
    );
    assert_eq!(guided.fields.len(), 5);

    // The temperature limits come from the analysis: what the captures showed, not the manual's 18-32.
    let temp = &draft["fields"]["temp"];
    assert_eq!(
        (temp["min"].as_i64(), temp["max"].as_i64()),
        (Some(25), Some(32))
    );
    assert_eq!(temp["default"], 26);
    assert!(temp.get("ranges").is_none());

    // The data files are rebuilt from the captures and the labels: the same bytes, the same intervals and the
    // same stated items as the originals.
    let (mine, orig) = (
        files::parse_captures(&guided.captures).expect("captures"),
        files::parse_captures(&read("captures.txt")).expect("captures"),
    );
    assert_eq!(mine.len(), orig.len());
    for (m, o) in mine.iter().zip(&orig) {
        assert_eq!(
            (&m.name, &m.frames_hex, &m.us),
            (&o.name, &o.frames_hex, &o.us)
        );
    }
    let pairs = |text: &str| {
        let mut all: Vec<(String, Vec<(String, String)>)> = files::parse_expect(text)
            .expect("expect")
            .into_iter()
            .map(|l| {
                let mut p = l.pairs;
                p.sort();
                (l.name, p)
            })
            .collect();
        all.sort();
        all
    };
    assert_eq!(pairs(&guided.expect), pairs(&read("expect.txt")));
}

#[test]
fn guided_draft_encodes_like_the_hand_written_model() {
    let guided = run_guide();
    let (yaml, _) = edited_yaml(&guided);
    let draft = Model::load(&files::yaml_to_json(&yaml).expect("yaml").to_string())
        .expect("edited draft loads");
    let hand = Model::load(&hand_written().to_string()).expect("hand-written loads");

    // The core wants every item that is in effect, so each state starts from the decoded state of a capture:
    // cool for the modes that have a temperature, auto for the modes that have an offset.
    let frames_of = |name: &str| {
        let line = read("captures.txt")
            .lines()
            .find(|l| l.starts_with(name))
            .expect("capture")
            .to_string();
        line.split('|').nth(1).expect("frames").to_string()
    };
    let base = |name: &str| -> Value {
        serde_json::from_str(&hand.decode_frames(&frames_of(name)).expect("decode")).expect("json")
    };
    let (with_temp, with_offset) = (base("01_power_on_1"), base("06_mode_3"));
    let modes = ["cool", "heat", "fan", "auto", "dry"];
    let fans = ["auto", "quiet", "1", "2", "3", "4", "5"];
    // The draft knows only the temperatures the captures showed (25-32), so the states stay inside 25-30,
    // which the hand-written ranges (18-32, heat 14-30) also accept.
    let temps = [25, 26, 27, 28, 29, 30, 26];
    let mut compared = 0;
    let mut seen = std::collections::BTreeSet::new();
    for (i, mode) in modes.iter().enumerate() {
        for (j, fan) in fans.iter().enumerate() {
            let power = (i + j) % 3 != 0;
            let temp = temps[(i * 3 + j) % temps.len()];
            let mut state = if matches!(*mode, "auto" | "dry") {
                with_offset.clone()
            } else {
                with_temp.clone()
            };
            state["power"] = Value::from(power);
            state["mode"] = Value::from(*mode);
            state["fan"] = Value::from(*fan);
            if state.get("temp").is_some() {
                state["temp"] = Value::from(temp);
            }
            let state = state.to_string();
            let want = hand
                .encode_state(&state)
                .unwrap_or_else(|e| panic!("hand-written {state}: {e}"));
            let got = draft
                .encode_state(&state)
                .unwrap_or_else(|e| panic!("draft {state}: {e}"));
            assert_eq!(got, want, "{state}");
            seen.insert(got);
            compared += 1;
        }
    }
    assert!(compared >= 10, "{compared}");
    // The states are not all alike, so equal hex is not a coincidence of a constant output.
    assert!(seen.len() >= 10, "{}", seen.len());
    // The commands too.
    for name in ["clean", "sign"] {
        assert_eq!(
            draft.encode_command(name).unwrap(),
            hand.encode_command(name).unwrap(),
            "{name}"
        );
    }
}
