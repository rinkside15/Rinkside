//! tools/tunables/*.py: the engine tunables schema the overlay renders. Like the Python
//! scripts they take no paths: they read and write <repo>/tools/tunables/data (args::repo_root).
use crate::args::{self, die, repo_root};
use crate::pyjson::{dumps, float_repr, loads, loads_items, text_mode, Value};
use std::path::Path;

/// The tunables data the scripts read and write: tools/tunables/data.
fn data_dir(repo: &Path) -> std::path::PathBuf {
    repo.join("tools").join("tunables").join("data")
}

fn load(p: &Path) -> Value {
    let text = String::from_utf8(args::read(p)).unwrap_or_else(|e| die(&format!("{}: {e}", args::pystr(p))));
    loads(&text).unwrap_or_else(|e| die(&format!("{}: {e}", args::pystr(p))))
}

/// `load` for a top-level array read entry by entry (see `pyjson::loads_items`).
fn load_items(p: &Path, what: &str, f: impl FnMut(Value)) {
    let text = String::from_utf8(args::read(p)).unwrap_or_else(|e| die(&format!("{}: {e}", args::pystr(p))));
    if !loads_items(&text, f).unwrap_or_else(|e| die(&format!("{}: {e}", args::pystr(p)))) {
        die(&format!("{what} is not a list"));
    }
}

/// `str.isspace`: Rust's White_Space plus the ASCII separators \x1c-\x1f.
fn py_space(c: char) -> bool {
    c.is_whitespace() || ('\x1c'..='\x1f').contains(&c)
}

fn py_strip(s: &str) -> &str {
    s.trim_matches(py_space)
}

/// `str(v)`.
fn py_str(v: &Value) -> String {
    match v {
        Value::Str(s) => s.clone(),
        Value::Int(i) => i.to_string(),
        Value::Float(f) => float_repr(*f).replace("Infinity", "inf").replace("NaN", "nan"),
        Value::Null => "None".into(),
        Value::Bool(b) => if *b { "True".into() } else { "False".into() },
        other => dumps(other, None, false),
    }
}

/// `repr(str)` for the plain names these scripts print.
fn py_repr(s: &str) -> String {
    let q = if s.contains('\'') && !s.contains('"') { '"' } else { '\'' };
    let mut o = String::from(q);
    for c in s.chars() {
        match c {
            '\\' => o.push_str("\\\\"),
            '\n' => o.push_str("\\n"),
            '\r' => o.push_str("\\r"),
            '\t' => o.push_str("\\t"),
            c if c == q => { o.push('\\'); o.push(c) }
            c => o.push(c),
        }
    }
    o.push(q);
    o
}

/// collections.Counter: counts in first-seen order.
#[derive(Default)]
struct Counter(Vec<(String, usize)>);

impl Counter {
    fn add(&mut self, k: &str) {
        match self.0.iter_mut().find(|(x, _)| x == k) {
            Some(e) => e.1 += 1,
            None => self.0.push((k.to_string(), 1)),
        }
    }
    /// `dict(counter)` printed.
    fn repr(&self) -> String {
        let items: Vec<String> = self.0.iter().map(|(k, n)| format!("{}: {n}", py_repr(k))).collect();
        format!("{{{}}}", items.join(", "))
    }
    fn most_common(&self) -> Vec<(String, usize)> {
        let mut v = self.0.clone();
        v.sort_by(|a, b| b.1.cmp(&a.1)); // stable: ties keep first-seen order
        v
    }
}

/// `format(x, "g")`: 6 significant digits, trailing zeros dropped, exponent form outside
/// 1e-4..1e6.
fn py_g(x: f64) -> String {
    if x.is_nan() {
        return "nan".into();
    }
    if x.is_infinite() {
        return if x > 0.0 { "inf".into() } else { "-inf".into() };
    }
    if x == 0.0 {
        return if x.is_sign_negative() { "-0".into() } else { "0".into() };
    }
    let e = format!("{:.5e}", x);
    let (mant, exp) = e.split_once('e').unwrap();
    let exp: i32 = exp.parse().unwrap();
    let strip = |s: String| if s.contains('.') { s.trim_end_matches('0').trim_end_matches('.').to_string() } else { s };
    if (-4..6).contains(&exp) {
        strip(format!("{:.*}", (5 - exp) as usize, x))
    } else {
        format!("{}e{}{:02}", strip(mant.to_string()), if exp < 0 { '-' } else { '+' }, exp.abs())
    }
}

fn num(v: Option<&Value>) -> String {
    match v {
        None | Some(Value::Null) => String::new(),
        Some(Value::Int(i)) => py_g(*i as f64),
        Some(Value::Float(f)) => py_g(*f),
        Some(Value::Bool(b)) => py_g(*b as i32 as f64),
        Some(other) => die(&format!("ValueError: Unknown format code 'g' for {}", py_str(other))),
    }
}

fn as_f64(v: Option<&Value>) -> Option<f64> {
    match v? {
        Value::Int(i) => Some(*i as f64),
        Value::Float(f) => Some(*f),
        Value::Bool(b) => Some(*b as i32 as f64),
        _ => None,
    }
}

// ---- build_schema.py ----

const BOOL_PREFIXES: [&str; 13] = ["gIs", "gHas", "gEnable", "gEnabled", "gUse", "gAllow", "gCan", "gShould", "gDoes", "gForce", "gShow", "gDisable", "gWants"];
const INT_WORDS: [&str; 9] = ["Num", "Count", "Frames", "Ticks", "Index", "Iterations", "Steps", "Level", "Frame"];

/// Spaces at the zero-width positions where `at(prev, cur, next)` holds (re.sub of a
/// lookbehind/lookahead pattern with " ").
fn split_at(s: &str, at: impl Fn(char, char, Option<char>) -> bool) -> String {
    let c: Vec<char> = s.chars().collect();
    let mut o = String::new();
    for i in 0..c.len() {
        if i > 0 && at(c[i - 1], c[i], c.get(i + 1).copied()) {
            o.push(' ');
        }
        o.push(c[i]);
    }
    o
}

fn humanize(name: &str) -> String {
    let s = name.strip_prefix('g').unwrap_or(name).replace('_', " ");
    let (lo, up, dig) = (|c: char| c.is_ascii_lowercase(), |c: char| c.is_ascii_uppercase(), |c: char| c.is_ascii_digit());
    let s = split_at(&s, |p, c, _| (lo(p) || dig(p)) && up(c));
    let s = split_at(&s, |p, c, _| p.is_ascii_alphabetic() && dig(c));
    let s = split_at(&s, |p, c, n| up(p) && up(c) && n.is_some_and(lo));
    let mut o = String::new();
    let mut space = false;
    for c in s.chars() {
        if py_space(c) {
            space = true;
        } else {
            if space {
                o.push(' ');
            }
            space = false;
            o.push(c);
        }
    }
    if space {
        o.push(' ');
    }
    py_strip(&o).to_string()
}

fn alnum_lower(s: &str) -> String {
    s.to_lowercase().chars().filter(|c| c.is_ascii_lowercase() || c.is_ascii_digit()).collect()
}

fn good_pool_label(label: &str, name: &str) -> bool {
    let n = label.chars().count();
    if label.is_empty() || !(3..=60).contains(&n) {
        return false;
    }
    if !label.contains(' ') {
        let (compact, nm) = (alnum_lower(label), alnum_lower(name));
        if nm.contains(&compact) || compact.contains(&nm) {
            return false;
        }
    }
    true
}

fn category_ok(cat: &str) -> bool {
    if cat.is_empty() || !cat.contains('/') || cat.contains('(') || cat.matches(' ').count() >= 2 {
        return false;
    }
    static ASSET: std::sync::LazyLock<regex::Regex> =
        std::sync::LazyLock::new(|| regex::Regex::new(r"\.(fsh|big|dds|fxo|swf|lua|rw4)(/|$)").unwrap());
    !ASSET.is_match(cat)
}

fn panel_and_section(cat: &str) -> (String, String) {
    if !category_ok(cat) {
        return ("Misc".into(), String::new());
    }
    let segs: Vec<&str> = cat.split('/').collect();
    if segs[0] == "AI" && segs.len() > 1 {
        return (segs[1].into(), segs[2..].join("/"));
    }
    (segs[0].into(), segs[1..].join("/"))
}

/// Any `word` in `name` with no ASCII letter before it and `after(next char)` true.
fn word_at(name: &str, word: &str, after: impl Fn(Option<char>) -> bool) -> bool {
    name.match_indices(word).any(|(i, _)| {
        let before = name[..i].chars().next_back();
        !before.is_some_and(|c| c.is_ascii_alphabetic()) && after(name[i + word.len()..].chars().next())
    })
}

fn infer_type(name: &str, i32v: Option<&Value>, bits: Option<&Value>, f32v: Option<&Value>) -> &'static str {
    for p in BOOL_PREFIXES {
        if let Some(rest) = name.strip_prefix(p) {
            if rest.is_empty() || rest.chars().next().unwrap().is_uppercase() {
                return "bool";
            }
        }
    }
    for w in INT_WORDS {
        if word_at(name, w, |c| c.is_none_or(|c| c.is_ascii_uppercase() || c.is_ascii_digit())) {
            return "int";
        }
    }
    let bits_set = match bits {
        None | Some(Value::Null) => false,
        Some(b) => as_f64(Some(b)) != Some(0.0),
    };
    if bits_set {
        let plausible_f = as_f64(f32v).is_some_and(|f| (1e-4..1e7).contains(&f.abs()));
        let small_int = as_f64(i32v).is_some_and(|i| -1_000_000.0 < i && i < 1_000_000.0);
        if !plausible_f && small_int {
            return "int";
        }
    }
    "float"
}

fn infer_widget(name: &str, typ: &str) -> (&'static str, Value, Value, Value) {
    let (int, float) = (|i: i64| Value::Int(i as i128), Value::Float);
    if typ == "bool" {
        return ("checkbox", Value::Null, Value::Null, Value::Null);
    }
    let not_lower = |c: Option<char>| !c.is_some_and(|c| c.is_ascii_lowercase());
    if ["Chance", "Pct", "Percent", "Probability"].iter().any(|w| name.match_indices(w).any(|(i, _)| not_lower(name[i + w.len()..].chars().next()))) {
        return if typ == "int" { ("slider", int(0), int(100), int(1)) } else { ("slider", float(0.0), float(1.0), float(0.01)) };
    }
    if name.match_indices("Level").any(|(i, _)| not_lower(name[i + 5..].chars().next())) {
        return ("slider", int(0), int(20), int(1));
    }
    if typ == "int" {
        return ("stepper", Value::Null, Value::Null, int(1));
    }
    ("stepper", Value::Null, Value::Null, Value::Null)
}

fn text_of(v: Option<&Value>) -> String {
    match v {
        None | Some(Value::Null) => String::new(),
        Some(v) => py_str(v),
    }
}

fn pad(s: &str, w: usize) -> String {
    format!("{s}{}", " ".repeat(w.saturating_sub(s.chars().count())))
}

pub fn build_schema(argv: &[String]) {
    let repo = repo_root("tunables/build_schema.py");
    let cat = load(&data_dir(&repo).join("tunable_values_runtime.json"));
    let out = data_dir(&repo).join("tunables_schema.json");
    let (mut schema, mut panels, mut src) = (Vec::new(), Counter::default(), Counter::default());
    for e in cat.as_list().unwrap_or_else(|| die("catalog is not a list")) {
        let name = e.get("name").and_then(Value::as_str).unwrap_or_else(|| die("KeyError: 'name'")).to_string();
        let typ = infer_type(&name, e.get("value_i32"), e.get("value_bits"), e.get("value_f32"));
        let (widget, lo, hi, step) = infer_widget(&name, typ);
        let pool = text_of(e.get("label"));
        let (label, source) = if good_pool_label(&pool, &name) { (pool, "pool-label") } else { (humanize(&name), "humanized") };
        let (panel, section) = panel_and_section(&text_of(e.get("category")));
        panels.add(&panel);
        src.add(source);
        schema.push(Value::Obj(vec![
            ("name".into(), name.into()), ("panel".into(), panel.into()), ("section".into(), section.into()),
            ("label".into(), label.into()), ("type".into(), typ.into()), ("widget".into(), widget.into()),
            ("min".into(), lo), ("max".into(), hi), ("step".into(), step), ("source".into(), source.into()),
        ]));
    }
    let schema = Value::List(schema);
    args::write(&out, &text_mode(&dumps(&schema, Some(0), true)));
    let schema = schema.as_list().unwrap();
    println!("wrote {}  ({} entries)", args::pystr(Path::new("tools/tunables/data/tunables_schema.json")), schema.len());
    println!("label source: {}", src.repr());
    let (mut t, mut w) = (Counter::default(), Counter::default());
    for s in schema {
        t.add(s.get("type").unwrap().as_str().unwrap());
        w.add(s.get("widget").unwrap().as_str().unwrap());
    }
    println!("types:  {}", t.repr());
    println!("widgets:{}", w.repr());
    println!("\n{} panels:", panels.0.len());
    for (p, c) in panels.most_common() {
        println!("  {c:5}  {p}");
    }
    let sample = argv.first().map(String::as_str).unwrap_or("Goalie");
    println!("\n=== sample: panel '{sample}' (first 25) ===");
    let mut shown = 0;
    for s in schema {
        let g =|k: &str| s.get(k).unwrap();
        if g("panel").as_str() != Some(sample) {
            continue;
        }
        let rng = if g("widget").as_str() == Some("slider") { format!(" [{}..{}]", py_str(g("min")), py_str(g("max"))) } else { String::new() };
        let section = g("section").as_str().unwrap();
        let sec = if section.is_empty() { String::new() } else { format!("  <{section}>") };
        println!("  {} {} {}{rng}{sec}  ({})", pad(g("label").as_str().unwrap(), 38), pad(g("type").as_str().unwrap(), 5),
                 pad(g("widget").as_str().unwrap(), 7), g("name").as_str().unwrap());
        shown += 1;
        if shown >= 25 {
            break;
        }
    }
}

// ---- emit_runtime.py ----

fn clean(v: &Value) -> String {
    py_strip(&py_str(v).replace(['\t', '\r', '\n'], " ")).to_string()
}

pub fn emit_runtime(argv: &[String]) {
    let _ = argv;
    let repo = repo_root("tunables/emit_runtime.py");
    let d = load(&data_dir(&repo).join("tunables_schema.json"));
    let out = data_dir(&repo).join("tunables_schema.tsv");
    let mut lines = Vec::new();
    for e in d.as_list().unwrap_or_else(|| die("schema is not a list")) {
        let get = |k: &str, default: Value| clean(e.get(k).unwrap_or(&default));
        let name = py_str(e.get("name").unwrap_or_else(|| die("KeyError: 'name'")));
        let typ = match e.get("type").and_then(Value::as_str) { Some("float") => "f", Some("int") => "i", Some("bool") => "b", _ => "f" };
        let widget = match e.get("widget").and_then(Value::as_str) { Some("checkbox") => "c", Some("slider") => "s", Some("stepper") => "t", _ => "t" };
        lines.push([
            name.clone(), get("panel", "Misc".into()), get("section", "".into()), get("label", Value::Str(name)),
            typ.into(), widget.into(), num(e.get("min")), num(e.get("max")), num(e.get("step")),
            get("unit", "".into()), get("help", "".into()),
        ].join("\t"));
    }
    let data = text_mode(&(lines.join("\n") + "\n"));
    args::write(&out, &data);
    println!("wrote {}  ({} lines, {} KB)", args::pystr(Path::new("tools/tunables/data/tunables_schema.tsv")), lines.len(), data.len() / 1024);
}

// ---- merge_refined.py ----

pub fn merge_refined(argv: &[String]) {
    let _ = argv;
    let repo = repo_root("tunables/merge_refined.py");
    let docs = data_dir(&repo);
    let Value::List(auto) = load(&docs.join("tunables_schema.auto.json")) else { die("auto schema is not a list") };
    // {name: entry} (a repeated name: its last entry, at its first place) and the names in order.
    let mut order: Vec<usize> = Vec::new();
    let mut base: Vec<Value> = Vec::new();
    let mut index: std::collections::HashMap<String, usize> = std::collections::HashMap::new();
    for e in auto {
        let name = py_str(e.get("name").unwrap_or_else(|| die("KeyError: 'name'")));
        let i = *index.entry(name).or_insert_with(|| { base.push(Value::Null); base.len() - 1 });
        base[i] = e;
        order.push(i);
    }
    let dir = docs.join("tunables_chunks");
    let mut files: Vec<String> = std::fs::read_dir(&dir)
        .map(|rd| rd.flatten().map(|e| e.file_name().to_string_lossy().into_owned()).collect())
        .unwrap_or_default();
    files.retain(|n| { let l = args::case_key(n); l.starts_with("chunk_") && l.ends_with(".refined.json") });
    files.sort_by_key(|n| args::case_key(n));
    let (mut refined, mut bad) = (0, 0);
    for f in &files {
        let text = String::from_utf8_lossy(&args::read(&dir.join(f))).into_owned();
        let data = match loads(&text) {
            Ok(d) => d,
            Err(ex) => {
                println!("  ! {f}: parse error ({ex})");
                continue;
            }
        };
        let empty = Vec::new();
        for r in data.get("entries").and_then(Value::as_list).unwrap_or(&empty) {
            let Some(&i) = r.get("name").and_then(Value::as_str).and_then(|n| index.get(n)) else {
                bad += 1;
                continue;
            };
            let ent = &mut base[i];
            if let Some(t) = r.get("type").and_then(Value::as_str).filter(|t| ["bool", "int", "float"].contains(t)) {
                ent.set("type", t.into());
            }
            if let Some(w) = r.get("widget").and_then(Value::as_str).filter(|w| ["checkbox", "slider", "stepper"].contains(w)) {
                ent.set("widget", w.into());
            }
            for k in ["label", "unit", "help"] {
                if let Some(s) = r.get(k).and_then(Value::as_str) {
                    if !py_strip(s).is_empty() {
                        ent.set(k, py_strip(s).into());
                    }
                }
            }
            for k in ["min", "max", "step"] {
                if let Some(v) = r.get(k) {
                    ent.set(k, v.clone());
                }
            }
            ent.set("source", "refined".into());
            refined += 1;
        }
    }
    // The entries in order; one named twice is listed twice (cloned only then).
    let mut uses = vec![0usize; base.len()];
    order.iter().for_each(|&i| uses[i] += 1);
    let merged: Vec<Value> = order.iter().map(|&i| {
        uses[i] -= 1;
        if uses[i] == 0 { std::mem::replace(&mut base[i], Value::Null) } else { base[i].clone() }
    }).collect();
    let merged = Value::List(merged);
    args::write(&docs.join("tunables_schema.json"), &text_mode(&dumps(&merged, Some(0), true)));
    let merged = merged.as_list().unwrap();
    let (mut src, mut typ, mut wid) = (Counter::default(), Counter::default(), Counter::default());
    for e in merged {
        src.add(&e.get("source").map(py_str).unwrap_or_else(|| "auto".into()));
        typ.add(&py_str(e.get("type").unwrap_or_else(|| die("KeyError: 'type'"))));
        wid.add(&e.get("widget").map(py_str).unwrap_or_else(|| "?".into()));
    }
    println!("wrote {}  ({} entries)", args::pystr(Path::new("tools/tunables/data/tunables_schema.json")), merged.len());
    println!("refined files: {}  entries refined: {refined}  unknown-name skipped: {bad}", files.len());
    println!("source: {}", src.repr());
    println!("types:  {}", typ.repr());
    println!("widgets:{}", wid.repr());
    let fb: Vec<String> = merged.iter().filter(|e| e.get("source").and_then(Value::as_str) != Some("refined"))
        .map(|e| py_str(e.get("name").unwrap())).collect();
    if !fb.is_empty() {
        let first: Vec<String> = fb.iter().take(8).map(|n| py_repr(n)).collect();
        println!("\n{} entries kept auto values (fallback). first few: [{}]", fb.len(), first.join(", "));
    }
}

// ---- prep_chunks.py ----

const CHUNK: usize = 130;

pub fn prep_chunks(argv: &[String]) {
    let _ = argv;
    let repo = repo_root("tunables/prep_chunks.py");
    let docs = data_dir(&repo);
    // Both files are parsed one entry at a time and cut down to the fields a row uses: whole
    // trees of the two files were the peak memory.
    let mut parts: Vec<(String, String, String, [Value; 5])> = Vec::new();
    load_items(&docs.join("tunables_schema.json"), "schema", |mut s| {
        let mut g = |k: &str| s.get_mut(k).map(|v| std::mem::replace(v, Value::Null)).unwrap_or_else(|| die(&format!("KeyError: '{k}'")));
        let (name_v, panel, section, label, typ) = (g("name"), g("panel"), g("section"), g("label"), g("type"));
        parts.push((py_str(&panel), py_str(&section), py_str(&name_v), [name_v, panel, section, label, typ]));
    });
    let mut cat: std::collections::HashMap<String, Value> = std::collections::HashMap::new();
    load_items(&docs.join("tunable_values_runtime.json"), "catalog", |mut e| {
        let name = py_str(e.get("name").unwrap_or_else(|| die("KeyError: 'name'")));
        if let Value::Obj(o) = &mut e {
            o.retain(|(k, _)| matches!(k.as_str(), "category" | "value_i32" | "value_f32" | "value_bits" | "located"));
        }
        cat.insert(name, e);
    });
    let empty = Value::Obj(vec![]);
    let mut rows: Vec<(String, String, String, Value)> = Vec::with_capacity(parts.len());
    for (panel_s, section_s, name, [name_v, panel, section, label, typ]) in parts {
        let c = cat.get(&name).unwrap_or(&empty);
        let cg = |k: &str| c.get(k).cloned().unwrap_or(Value::Null);
        let row = Value::Obj(vec![
            ("name".into(), name_v), ("category".into(), c.get("category").cloned().unwrap_or_else(|| "".into())),
            ("panel".into(), panel), ("section".into(), section), ("current_label".into(), label),
            ("guess_type".into(), typ), ("i32".into(), cg("value_i32")), ("f32".into(), cg("value_f32")),
            ("bits".into(), cg("value_bits")), ("located".into(), cg("located")),
        ]);
        rows.push((panel_s, section_s, name, row));
    }
    rows.sort_by(|a, b| (&a.0, &a.1, &a.2).cmp(&(&b.0, &b.1, &b.2)));
    let outdir = docs.join("tunables_chunks");
    args::mkdirs(&outdir);
    for e in std::fs::read_dir(&outdir).unwrap().flatten() {
        let n = args::case_key(&e.file_name().to_string_lossy());
        if n.starts_with("chunk_") && n.ends_with(".json") {
            std::fs::remove_file(e.path()).unwrap_or_else(|err| die(&format!("{n}: {err}")));
        }
    }
    let mut n = 0;
    for part in rows.chunks(CHUNK) {
        let mut panels: Vec<String> = part.iter().map(|r| r.0.clone()).collect();
        panels.sort();
        panels.dedup();
        let doc = Value::Obj(vec![
            ("chunk_id".into(), (n as i64).into()),
            ("panels".into(), Value::List(panels.into_iter().map(Value::Str).collect())),
            ("entries".into(), Value::List(part.iter().map(|r| r.3.clone()).collect())),
        ]);
        args::write(&outdir.join(format!("chunk_{n:03}.json")), &text_mode(&dumps(&doc, Some(0), true)));
        n += 1;
    }
    println!("{} tunables -> {n} chunks of {CHUNK} in {}", rows.len(), args::pystr(Path::new("tools/tunables/data/tunables_chunks")));
}
