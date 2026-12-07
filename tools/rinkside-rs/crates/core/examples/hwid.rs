//! Prints this machine's hardware ID parts and where each came from, and writes them as JSON to
//! the path given (an artifact to compare between runs: the value must not change between runs,
//! reboots or a changed MAC address override). `cargo run -p rinkside-core --example hwid -- out.json`
fn main() {
    let sources = rinkside_core::hwid::sources();
    let parts = rinkside_core::hwid::parts();
    for (kind, source) in &sources {
        let hash = parts.iter().find(|(k, _)| k == kind).map_or("-", |(_, h)| h.as_str());
        println!("{kind:4} {hash:32}  {source}");
    }
    println!("header: {}", rinkside_core::hwid::header_value());
    #[cfg(windows)]
    {
        let (pcp, tbs) = rinkside_core::hwid::tpm_paths();
        println!("tpm by PCP_EKPUB: {}", pcp.as_deref().unwrap_or("-"));
        println!("tpm by TBS:       {}", tbs.as_deref().unwrap_or("-"));
    }
    if let Some(path) = std::env::args().nth(1) {
        let json = serde_json::json!({
            "header": rinkside_core::hwid::header_value(),
            "parts": parts.iter().map(|(k, h)| (k.to_string(), serde_json::Value::from(h.clone()))).collect::<serde_json::Map<_, _>>(),
            "sources": sources.iter().map(|(k, s)| (k.to_string(), serde_json::Value::from(*s))).collect::<serde_json::Map<_, _>>(),
        });
        std::fs::write(&path, serde_json::to_string_pretty(&json).unwrap_or_default()).expect("write the artifact");
    }
}
