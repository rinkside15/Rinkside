//! Checks rinkside-blaze-proto against BlazeSDK and against hostile input; exits 1 on any failure.
//!
//! 1. Golden: every `fixtures/golden.jsonl` case (bytes from BlazeSDK's encoder) decodes to the
//!    value tree golden-gen recorded from the C# object and re-encodes to the identical bytes;
//!    every `fixtures/frames.jsonl` frame parses to the recorded header and re-encodes identically.
//! 2. Malformed: every prefix of every golden case, seeded random mutations of each, and crafted
//!    attacks (huge lengths and counts, deep nesting, long varints, bad types, oversized frames)
//!    must be refused or decoded without a panic, and peak heap use while decoding stays within a
//!    fixed multiple of the input size.
//!
//! Usage: blaze-proto-check [fixtures dir] [report path]
//! Report: out/blaze-proto/check.json under the repo root by default.

use std::alloc::{GlobalAlloc, Layout, System};
use std::panic::{catch_unwind, AssertUnwindSafe};
use std::path::PathBuf;
use std::sync::atomic::{AtomicUsize, Ordering::Relaxed};

use blaze_proto::frame::{Header, FrameError};
use blaze_proto::tdf::{self, *};
use blaze_proto::Schema;
use serde_json::{json, Value as Json};

struct Counting;
static LIVE: AtomicUsize = AtomicUsize::new(0);
static PEAK: AtomicUsize = AtomicUsize::new(0);

unsafe impl GlobalAlloc for Counting {
    unsafe fn alloc(&self, l: Layout) -> *mut u8 {
        let now = LIVE.fetch_add(l.size(), Relaxed) + l.size();
        PEAK.fetch_max(now, Relaxed);
        unsafe { System.alloc(l) }
    }
    unsafe fn dealloc(&self, p: *mut u8, l: Layout) {
        LIVE.fetch_sub(l.size(), Relaxed);
        unsafe { System.dealloc(p, l) }
    }
}

#[global_allocator]
static GLOBAL: Counting = Counting;

/// Peak heap above the level at the start of `f`.
fn peak_during<T>(f: impl FnOnce() -> T) -> (T, usize) {
    let base = LIVE.load(Relaxed);
    PEAK.store(base, Relaxed);
    let r = f();
    (r, PEAK.load(Relaxed).saturating_sub(base))
}

fn to_json(v: &Value) -> Json {
    match v {
        Value::Int(i) => json!({"t": "int", "v": i.to_string()}),
        Value::Str(s) => json!({"t": "str", "v": s}),
        Value::Blob(b) => json!({"t": "blob", "v": b.iter().map(|x| format!("{x:02x}")).collect::<String>()}),
        Value::Float(f) => json!({"t": "float", "v": f.to_bits()}),
        Value::ObjectType(o) => json!({"t": "otype", "c": o.component, "ty": o.ty}),
        Value::ObjectId(o) => json!({"t": "oid", "c": o.ty.component, "ty": o.ty.ty, "id": o.id.to_string()}),
        Value::Struct(s) => struct_json(s),
        Value::Union(u) => json!({"t": "union", "m": u.member, "v": u.value.as_ref().map(|s| struct_json(s))}),
        Value::List(l) => json!({"t": "list", "e": l.elem, "v": l.items.iter().map(to_json).collect::<Vec<_>>()}),
        Value::Map(m) => json!({"t": "map", "k": m.key, "vt": m.val,
            "v": m.items.iter().map(|(k, v)| json!([to_json(k), to_json(v)])).collect::<Vec<_>>()}),
        Value::Variable(None) => json!({"t": "var", "id": null, "v": null}),
        Value::Variable(Some(var)) => json!({"t": "var", "id": var.tdf_id, "v": to_json(&var.value)}),
    }
}

fn struct_json(s: &Struct) -> Json {
    json!({"t": "struct", "f": s.fields.iter().map(|(t, v)| json!([tag_name(*t), to_json(v)])).collect::<Vec<_>>()})
}

/// First place two value trees differ, as a JSON-pointer-ish path.
fn diff(a: &Json, b: &Json, path: String) -> Option<String> {
    match (a, b) {
        (Json::Object(x), Json::Object(y)) => {
            for k in x.keys().chain(y.keys()) {
                if let Some(d) = diff(x.get(k).unwrap_or(&Json::Null), y.get(k).unwrap_or(&Json::Null), format!("{path}/{k}")) {
                    return Some(d);
                }
            }
            None
        }
        (Json::Array(x), Json::Array(y)) => {
            if x.len() != y.len() {
                return Some(format!("{path}: length {} vs {}", x.len(), y.len()));
            }
            x.iter().zip(y).enumerate().find_map(|(i, (p, q))| diff(p, q, format!("{path}/{i}")))
        }
        _ if a == b => None,
        _ => Some(format!("{path}: {a} vs {b}")),
    }
}

struct Rng(u64);
impl Rng {
    fn next(&mut self) -> u64 {
        self.0 ^= self.0 << 13;
        self.0 ^= self.0 >> 7;
        self.0 ^= self.0 << 17;
        self.0
    }
    fn below(&mut self, n: usize) -> usize {
        (self.next() % n.max(1) as u64) as usize
    }
}

fn varint(v: i128) -> Vec<u8> {
    let mut out = Vec::new();
    tdf::write_varint(v, &mut out);
    out
}

fn crafted() -> Vec<(&'static str, Vec<u8>)> {
    let f = |ty: u8| -> Vec<u8> {
        let mut v = tag("ABCD").to_vec();
        v.push(ty);
        v
    };
    let cat = |parts: &[&[u8]]| parts.concat();
    let nested = |unit: &[u8], n: usize| unit.repeat(n);
    vec![
        ("blob length 2^62", cat(&[&f(T_BLOB), &varint(1 << 62), b"xx"])),
        ("string length 2^40", cat(&[&f(T_STRING), &varint(1 << 40)])),
        ("negative blob length", cat(&[&f(T_BLOB), &varint(-5), b"xxxxx"])),
        ("list count 10^15", cat(&[&f(T_LIST), &[T_INT], &varint(1_000_000_000_000_000)])),
        ("list count u64::MAX", cat(&[&f(T_LIST), &[T_STRUCT], &varint(u64::MAX as i128)])),
        ("map count 10^12", cat(&[&f(T_MAP), &[T_INT, T_STRING], &varint(1_000_000_000_000)])),
        ("negative list count", cat(&[&f(T_LIST), &[T_INT], &varint(-1), &[0]])),
        ("structs nested 100000 deep", nested(&f(T_STRUCT), 100_000)),
        ("lists nested 100000 deep", cat(&[&f(T_LIST), &nested(&[T_LIST, 1], 100_000)])),
        ("maps nested 50000 deep", cat(&[&f(T_MAP), &nested(&[T_INT, T_MAP, 1, 0], 50_000)])),
        ("unions nested 50000 deep", cat(&[&f(T_UNION), &nested(&[0, 0xDA, 0x1B, 0x35, T_STRUCT, 0x86, 0x49, 0x32, T_UNION], 50_000)])),
        ("variables nested 50000 deep", cat(&[&f(T_VARIABLE), &nested(&[1, 0, 0x86, 0x49, 0x32, T_VARIABLE], 50_000)])),
        ("varint of 20 bytes", cat(&[&f(T_INT), &[0xFF; 19], &[0x01]])),
        ("varint that never ends", cat(&[&f(T_INT), &[0x80; 64]])),
        ("type byte 11 (TIMEVALUE)", cat(&[&f(11), &[0]])),
        ("type byte 200", cat(&[&f(200), &[0]])),
        ("object type component 70000", cat(&[&f(T_OBJECT_TYPE), &varint(70_000), &[0]])),
        ("object id above i64", cat(&[&f(T_OBJECT_ID), &[0, 0], &varint(u64::MAX as i128)])),
        ("tdf id above u32", cat(&[&f(T_VARIABLE), &[1], &varint(1 << 40), &tag("ABCD"), &[T_INT, 0, 0]])),
        ("variable without terminator", cat(&[&f(T_VARIABLE), &[1, 0], &tag("ABCD"), &[T_INT, 0, 7]])),
        ("1M-value list of ints", cat(&[&f(T_LIST), &[T_INT], &varint(1_000_000), &vec![0u8; 1_000_000]])),
        ("struct without terminator", cat(&[&f(T_STRUCT), &f(T_INT), &[5]])),
        ("float cut short", cat(&[&f(T_FLOAT), &[0x3F, 0x80]])),
        ("two stray bytes after the body", cat(&[&f(T_INT), &[5], &[0, 0]])),
    ]
}

fn main() {
    let args: Vec<String> = std::env::args().collect();
    let manifest = PathBuf::from(env!("CARGO_MANIFEST_DIR"));
    let fixtures = args.get(1).map(PathBuf::from).unwrap_or_else(|| manifest.join("fixtures"));
    let report_path = args.get(2).map(PathBuf::from)
        .unwrap_or_else(|| manifest.join("../../../../out/blaze-proto/check.json"));
    let read = |name: &str| std::fs::read_to_string(fixtures.join(name)).unwrap_or_else(|e| panic!("{name}: {e}"));
    let schema = Schema::from_json(&read("schema.json")).expect("schema.json");
    let limits = Limits::default();
    let mut failures: Vec<String> = Vec::new();

    // ---- golden TDF ----
    let mut goldens = Vec::new();
    let mut golden_ok = 0;
    let (mut typed_ok, mut typed_defaults, mut typed_defaults_ok) = (0, 0, 0);
    let mut csharp_roundtrip_differs = Vec::new();
    for line in read("golden.jsonl").lines().filter(|l| !l.is_empty()) {
        let case: Json = serde_json::from_str(line).expect("golden line");
        let name = case["name"].as_str().unwrap().to_string();
        let bytes = std::fs::read(fixtures.join(case["file"].as_str().unwrap())).expect("golden bin");
        if case["csharp_roundtrip"] == false {
            csharp_roundtrip_differs.push(name.clone());
        }
        match decode(&bytes, Some(&schema), case["type"].as_str(), &limits) {
            Err(e) => failures.push(format!("{name}: decode failed: {e}")),
            Ok(s) => {
                let got = struct_json(&s);
                if let Some(d) = diff(&got, &case["value"], String::new()) {
                    failures.push(format!("{name}: value differs at {d}"));
                } else if encode(&s) != bytes {
                    failures.push(format!("{name}: re-encoded bytes differ"));
                } else {
                    golden_ok += 1;
                }
                // The generated struct: decoded and re-encoded, and (default cases) its Default
                // against C#'s default instance.
                let ty = case["type"].as_str().unwrap_or("");
                match blaze_proto::types::roundtrip(ty, &s) {
                    None => failures.push(format!("{name}: no generated type {ty}")),
                    Some(Err(e)) => failures.push(format!("{name}: typed decode failed: {e}")),
                    Some(Ok(t)) if encode(&t) != bytes => failures.push(format!("{name}: typed re-encode differs")),
                    Some(Ok(_)) => typed_ok += 1,
                }
                if name.ends_with("-default") {
                    typed_defaults += 1;
                    if blaze_proto::types::default_struct(ty).map(|d| encode(&d)) != Some(bytes.clone()) {
                        failures.push(format!("{name}: the generated Default encodes differently"));
                    } else {
                        typed_defaults_ok += 1;
                    }
                }
            }
        }
        goldens.push((name, bytes));
    }

    // ---- golden frames ----
    let mut frames_ok = 0;
    let mut frame_count = 0;
    for line in read("frames.jsonl").lines().filter(|l| !l.is_empty()) {
        frame_count += 1;
        let case: Json = serde_json::from_str(line).expect("frame line");
        let name = case["name"].as_str().unwrap();
        let bytes = std::fs::read(fixtures.join(case["file"].as_str().unwrap())).expect("frame bin");
        let Ok(Some((h, hlen, plen))) = Header::parse(&bytes, 1 << 20) else {
            failures.push(format!("frame {name}: no header"));
            continue;
        };
        let got = json!({"component": h.component, "command": h.command, "error_code": h.error_code, "msg_type": h.msg_type,
            "user_index": h.user_index, "options": h.options, "msg_num": h.msg_num, "context": h.context.to_string(),
            "header_len": hlen, "payload_len": plen});
        let want: serde_json::Map<String, Json> = case.as_object().unwrap().iter()
            .filter(|(k, _)| *k != "name" && *k != "file").map(|(k, v)| (k.clone(), v.clone())).collect();
        let mut again = Vec::new();
        h.write(&bytes[hlen..], &mut again);
        if let Some(d) = diff(&got, &Json::Object(want), String::new()) {
            failures.push(format!("frame {name}: header differs at {d}"));
        } else if hlen + plen != bytes.len() || again != bytes {
            failures.push(format!("frame {name}: re-encoded bytes differ"));
        } else {
            frames_ok += 1;
        }
    }
    // A header claiming 4 GiB is refused before any payload is read.
    let mut huge = vec![0xFF, 0xFF, 0, 1, 0, 1, 0, 0, 0, (OPT_JUMBO << 4), 0, 1, 0xFF, 0xFF];
    huge.truncate(14);
    let frame_refused = matches!(Header::parse(&huge, 1 << 20), Err(FrameError::TooLarge { len: 0xFFFF_FFFF, .. }));
    if !frame_refused {
        failures.push("a 4 GiB jumbo frame header was not refused".into());
    }

    // ---- malformed: truncations and mutations of every golden case ----
    let mut panics = 0usize;
    let mut decodes = 0usize;
    let mut refused = 0usize;
    let mut worst_ratio = 0f64;
    let mut try_decode = |input: &[u8], ty: Option<&str>, panics: &mut usize| -> Option<Result<Struct, DecodeError>> {
        let (r, peak) = peak_during(|| catch_unwind(AssertUnwindSafe(|| decode(input, Some(&schema), ty, &limits))));
        decodes += 1;
        // Values plus vectors: bounded by a fixed multiple of the input (each value takes >= 1 byte).
        let ratio = peak as f64 / (input.len().max(16)) as f64;
        worst_ratio = worst_ratio.max(ratio);
        match r {
            Err(_) => {
                *panics += 1;
                None
            }
            Ok(r) => {
                if r.is_err() {
                    refused += 1;
                }
                Some(r)
            }
        }
    };
    let types: Vec<Option<String>> = read("golden.jsonl").lines().filter(|l| !l.is_empty())
        .map(|l| serde_json::from_str::<Json>(l).unwrap()["type"].as_str().map(String::from)).collect();
    let mut rng = Rng(0x9E37_79B9_7F4A_7C15);
    for ((_, bytes), ty) in goldens.iter().zip(&types) {
        for cut in 0..bytes.len() {
            try_decode(&bytes[..cut], ty.as_deref(), &mut panics);
        }
        for _ in 0..64 {
            let mut m = bytes.clone();
            match rng.below(4) {
                0 if !m.is_empty() => { let i = rng.below(m.len()); m[i] ^= 1 << rng.below(8); }
                1 => { let i = rng.below(m.len() + 1); m.insert(i, rng.next() as u8); }
                2 if !m.is_empty() => { let i = rng.below(m.len()); m.remove(i); }
                _ if !m.is_empty() => { let i = rng.below(m.len()); m[i] = 0xFF; }
                _ => {}
            }
            try_decode(&m, ty.as_deref(), &mut panics);
        }
    }

    // ---- malformed: crafted attacks ----
    let mut attacks = Vec::new();
    for (name, input) in crafted() {
        let (r, peak) = peak_during(|| catch_unwind(AssertUnwindSafe(|| decode(&input, None, None, &limits))));
        let outcome = match &r {
            Err(_) => { panics += 1; "PANIC".to_string() }
            Ok(Ok(_)) => "decoded".to_string(),
            Ok(Err(e)) => format!("refused: {e}"),
        };
        // Everything here must be refused except the 1M-value list, which the node limit refuses.
        if !matches!(r, Ok(Err(_))) {
            failures.push(format!("attack '{name}' was not refused: {outcome}"));
        }
        attacks.push(json!({"attack": name, "input_bytes": input.len(), "peak_heap_bytes": peak, "outcome": outcome}));
    }

    if panics > 0 {
        failures.push(format!("{panics} decodes panicked"));
    }
    // ponytail: 64x input is a loose bound (a Value is 40 bytes); tighten with a compact Value.
    if worst_ratio > 64.0 {
        failures.push(format!("peak heap reached {worst_ratio:.1}x the input size"));
    }

    let report = json!({
        "golden_tdf_cases": goldens.len(), "golden_tdf_ok": golden_ok,
        "typed_roundtrip_ok": typed_ok, "typed_default_cases": typed_defaults, "typed_default_ok": typed_defaults_ok,
        "golden_frames": frame_count, "golden_frames_ok": frames_ok,
        "csharp_own_roundtrip_differs": csharp_roundtrip_differs,
        "malformed_decodes": decodes, "malformed_refused": refused, "panics": panics,
        "worst_peak_heap_per_input_byte": (worst_ratio * 10.0).round() / 10.0,
        "jumbo_4gib_frame_refused": frame_refused,
        "attacks": attacks, "limits": {"max_depth": limits.max_depth, "max_nodes": limits.max_nodes},
        "failures": failures,
    });
    if let Some(dir) = report_path.parent() {
        let _ = std::fs::create_dir_all(dir);
    }
    std::fs::write(&report_path, serde_json::to_string_pretty(&report).unwrap()).expect("write report");
    println!("golden TDF {golden_ok}/{} ok, frames {frames_ok}/{frame_count} ok", goldens.len());
    println!("typed structs: {typed_ok}/{} round trips ok, {typed_defaults_ok}/{typed_defaults} defaults as C#'s", goldens.len());
    println!("malformed: {decodes} decodes, {refused} refused, {panics} panics, worst peak heap {worst_ratio:.1}x input");
    for a in &attacks {
        println!("  {}: {}", a["attack"].as_str().unwrap(), a["outcome"].as_str().unwrap());
    }
    for f in failures.iter().take(40) {
        println!("FAIL {f}");
    }
    println!("report: {}", report_path.display());
    std::process::exit(if failures.is_empty() { 0 } else { 1 });
}

const OPT_JUMBO: u8 = blaze_proto::frame::OPT_JUMBO_FRAME;
