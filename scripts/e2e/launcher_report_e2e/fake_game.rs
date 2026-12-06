// Stands in for nhllegacy.exe: imports dllinit_fail.dll, so Windows stops it with
// 0xC0000142 before main runs. For scripts/e2e/launcher_report_test.mjs.
#[link(name = "dllinit_fail", kind = "raw-dylib")]
extern "C" {
    fn rinkside_probe() -> i32;
}

fn main() {
    std::process::exit(unsafe { rinkside_probe() });
}
