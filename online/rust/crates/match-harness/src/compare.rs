//! `compare A.json B.json`: every number in bench report A next to the same one in B, with B/A.

use crate::util::R;
use serde_json::Value;
use std::collections::BTreeMap;

/// Numeric leaves as dotted paths ("workloads.public_reads.rps"); arrays of objects with a
/// "name" are keyed by it so reordering doesn't mismatch.
fn flatten(v: &Value, prefix: &str, out: &mut BTreeMap<String, f64>) {
    match v {
        Value::Number(n) => {
            out.insert(prefix.to_string(), n.as_f64().unwrap_or(0.0));
        }
        Value::Object(m) => {
            for (k, x) in m {
                flatten(x, &if prefix.is_empty() { k.clone() } else { format!("{prefix}.{k}") }, out);
            }
        }
        Value::Array(a) => {
            for (i, x) in a.iter().enumerate() {
                let key = x.get("name").and_then(Value::as_str).map(str::to_string).unwrap_or_else(|| i.to_string());
                flatten(x, &format!("{prefix}.{key}"), out);
            }
        }
        _ => {}
    }
}

pub fn run(a: &str, b: &str) -> R {
    let read = |p: &str| -> R<Value> { Ok(serde_json::from_slice(&std::fs::read(p)?)?) };
    let (va, vb) = (read(a)?, read(b)?);
    // Machine facts and per-run samples aren't results worth a row.
    let skip = |k: &str| k.starts_with("machine.") || k.contains(".runs.") || k.contains("samples");
    let (mut fa, mut fb) = (BTreeMap::new(), BTreeMap::new());
    flatten(va.get("results").unwrap_or(&va), "", &mut fa);
    flatten(vb.get("results").unwrap_or(&vb), "", &mut fb);
    let name = |v: &Value| v.get("impl").and_then(Value::as_str).unwrap_or("?").to_string();
    println!("| Metric | {} (A) | {} (B) | B/A |\n|---|---|---|---|", name(&va), name(&vb));
    for (k, x) in fa.iter().filter(|(k, _)| !skip(k)) {
        let Some(y) = fb.get(k) else { continue };
        let ratio = if *x != 0.0 { format!("{:.2}x", y / x) } else { "-".into() };
        println!("| {k} | {} | {} | {ratio} |", fmt(*x), fmt(*y));
    }
    Ok(())
}

fn fmt(x: f64) -> String {
    if x.abs() >= 100.0 || x.fract() == 0.0 { format!("{x:.0}") } else { format!("{x:.3}") }
}
