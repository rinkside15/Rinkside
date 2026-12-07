// A DLL whose DllMain refuses to load: any program importing it dies in the Windows loader
// with 0xC0000142 (STATUS_DLL_INIT_FAILED), the error a player gets when a broken runtime
// DLL or an injected one fails at the game's start. For scripts/e2e/launcher_report_test.mjs.
#[no_mangle]
pub extern "C" fn rinkside_probe() -> i32 {
    1
}

#[no_mangle]
pub extern "system" fn DllMain(_module: *mut u8, reason: u32, _reserved: *mut u8) -> i32 {
    const DLL_PROCESS_ATTACH: u32 = 1;
    (reason != DLL_PROCESS_ATTACH) as i32
}
