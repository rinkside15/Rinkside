//! rinkside-data: RinkSide's data tools. `rinkside-data <tool> <the Python script's arguments>`
//! does what `python tools/<tool>.py <arguments>` does, with byte-identical output
//! (documentation/tools/datatools-rust.md; `datatools-golden` checks it).
use rinkside_datatools::args;
mod art_pack;
mod branding;
use rinkside_datatools::gmc_template;
mod import_trace;
use rinkside_datatools::pyjson;
mod roster_pack;
use rinkside_datatools::roster_xbox;
mod tunables;
mod ui_patch;
mod zlib;

const TOOLS: &[(&str, fn(&[String]))] = &[
    ("art_pack", art_pack::main),
    ("gen_import_trace", import_trace::main),
    ("gmc_template", gmc_template::main),
    ("make_branding_wordmark", branding::main),
    ("roster_pack", roster_pack::main),
    ("roster_xbox", roster_xbox::main),
    ("tunables_build_schema", tunables::build_schema),
    ("tunables_emit_runtime", tunables::emit_runtime),
    ("tunables_merge_refined", tunables::merge_refined),
    ("tunables_prep_chunks", tunables::prep_chunks),
    ("ui_patch", ui_patch::main),
];

fn main() {
    let argv: Vec<String> = std::env::args().skip(1).collect();
    let names: Vec<&str> = TOOLS.iter().map(|t| t.0).collect();
    match argv.first().and_then(|n| TOOLS.iter().find(|t| t.0 == n)) {
        Some((_, run)) => run(&argv[1..]),
        None => {
            eprintln!("usage: rinkside-data <tool> [arguments]\ntools: {}", names.join(", "));
            std::process::exit(2);
        }
    }
}
