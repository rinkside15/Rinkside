//! Medians over a workload's runs, and the benchmark's report.md.

use serde_json::{json, Map, Value};

/// Other processes' CPU above this share of the machine makes the run "noisy".
const NOISY_PCT: f64 = 10.0;

pub fn med(v: &[f64]) -> f64 {
    let mut v = v.to_vec();
    v.sort_by(|a, b| a.partial_cmp(b).unwrap());
    if v.is_empty() { 0.0 } else { v[v.len() / 2] }
}

/// Each numeric field's median over the runs (nested objects too); the runs kept beside.
pub fn median(name: &str, runs: Vec<Value>) -> Value {
    fn merge(objs: &[&Map<String, Value>]) -> Map<String, Value> {
        let mut out = Map::new();
        for (k, v) in objs[0] {
            let all: Vec<&Value> = objs.iter().filter_map(|o| o.get(k)).collect();
            out.insert(k.clone(), match v {
                Value::Number(_) => json!(med(&all.iter().filter_map(|x| x.as_f64()).collect::<Vec<_>>())),
                Value::Object(_) => Value::Object(merge(&all.iter().filter_map(|x| x.as_object()).collect::<Vec<_>>())),
                other => other.clone(),
            });
        }
        out
    }
    let objs: Vec<&Map<String, Value>> = runs.iter().filter_map(|r| r.as_object()).collect();
    let mut m = merge(&objs);
    m.insert("name".into(), json!(name));
    m.insert("runs".into(), Value::Array(runs.clone()));
    Value::Object(m)
}

fn num(v: &Value, k: &str) -> String {
    match v.get(k).and_then(Value::as_f64) {
        Some(x) if x.abs() >= 100.0 => format!("{x:.0}"),
        Some(x) => format!("{x:.2}"),
        None => "-".into(),
    }
}

pub fn report(doc: &Value) -> String {
    let r = &doc["results"];
    let mach = &doc["machine"];
    let mut md = format!("# Match server benchmark: {} (provisional)\n\nProduction settings, {} run(s) a workload, medians. \
        One connection a request. Commit {}{}.\n\nMachine: {}, {} logical cores, {} GB RAM, {}; {}; {}.\n\n\
        Startup to first HTTP 200: **{:.3} s**. Idle 10 s after start: working set {} MB, private {} MB.\n\n",
        doc["impl"].as_str().unwrap_or("?"), doc["settings"]["runs"], mach["commit"].as_str().unwrap_or("?"),
        if mach["dirty"] == json!(true) { " (uncommitted changes)" } else { "" },
        mach["cpu"].as_str().unwrap_or("?"), mach["logical_cores"], mach["ram_gb"], mach["os"].as_str().unwrap_or("?"),
        mach["python"].as_str().unwrap_or("?"), mach["rustc"].as_str().unwrap_or("?"),
        r["startup_s"].as_f64().unwrap_or(0.0), r["idle"]["working_set_mb"], r["idle"]["private_mb"]);
    md.push_str("| Workload | req or pkt /s | p50 ms | p95 ms | p99 ms | server CPU s / 1000 | peak WS MB | peak private MB | drop % | errors | harness CPU s | other CPU % |\n\
                 |---|---|---|---|---|---|---|---|---|---|---|---|\n");
    let mut noisy = Vec::new();
    for w in r["workloads"].as_array().into_iter().flatten() {
        let rate = if w.get("pps").is_some() { num(w, "pps") } else { num(w, "rps") };
        md.push_str(&format!("| {} | {} | {} | {} | {} | {} | {} | {} | {} | {} | {} | {} |\n", w["name"].as_str().unwrap_or("?"),
            rate, num(w, "p50_ms"), num(w, "p95_ms"), num(w, "p99_ms"), num(w, "cpu_s_per_1000"), num(w, "peak_working_set_mb"),
            num(w, "peak_private_mb"), num(w, "drop_pct"), num(w, "errors"), num(w, "harness_cpu_s"), num(w, "other_cpu_pct")));
        if w["other_cpu_pct"].as_f64().unwrap_or(0.0) > NOISY_PCT {
            noisy.push(w["name"].as_str().unwrap_or("?").to_string());
        }
    }
    md.push_str("\nHeld connections (memory with them open; open = rink streams answered 200 / polls connected; \
                 held = polls answered 204 only after their wait):\n\n\
                 | Workload | connections | open | held | base WS MB | held WS MB | held private MB | KB / connection |\n|---|---|---|---|---|---|---|---|\n");
    for w in r["workloads"].as_array().into_iter().flatten().filter(|w| w.get("connections").is_some()) {
        md.push_str(&format!("| {} | {} | {} | {} | {} | {} | {} | {} |\n", w["name"].as_str().unwrap_or("?"), num(w, "connections"),
            num(w, "answered_ok"), num(w, "held_full_wait"), num(w, "base_working_set_mb"), num(w, "held_working_set_mb"),
            num(w, "held_private_mb"), num(w, "kb_per_connection")));
    }
    if let Some(reg) = r["workloads"].as_array().into_iter().flatten().find(|w| w["name"] == "register_login") {
        md.push_str(&format!("\nregister_login: the row is the login (60, 4 at a time); register (30): {} /s, p50 {} ms, \
                              server CPU {} s / 1000.\n", num(&reg["register"], "rps"), num(&reg["register"], "p50_ms"),
                             num(&reg["register"], "cpu_s_per_1000")));
    }
    md.push_str(&format!("\nOther CPU % is the whole machine's busy time minus the server's and the harness's, as a share of all \
                          cores. {}\n", if noisy.is_empty() {
        "No workload saw other processes above 10 %.".to_string()
    } else {
        format!("**Noisy machine: other processes used over {NOISY_PCT:.0} % during {}. Treat these numbers as provisional; \
                 rerun on a quiet machine.**", noisy.join(", "))
    }));
    md
}
