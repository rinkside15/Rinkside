fn main() {
    let config = slint_build::CompilerConfiguration::new()
        .with_style("fluent-dark".into())
        // Images live inside the program, so a release is just the program.
        .embed_resources(slint_build::EmbedResourcesKind::EmbedFiles);
    slint_build::compile_with_config("ui/app.slint", config).expect("compiling the launcher's .slint files");

    // The RinkSide icon on the Windows program (Explorer, taskbar).
    // Only for Windows programs (not a Linux build cross-compiled on Windows).
    #[cfg(windows)]
    if std::env::var("CARGO_CFG_TARGET_OS").as_deref() == Ok("windows") {
        let mut res = winresource::WindowsResource::new();
        res.set_icon("../../../../res/rinkside.ico");
        res.set("ProductName", "RinkSide");
        res.set("FileDescription", "RinkSide - NHL Legacy online");
        res.compile().expect("compiling the Windows resources");
    }
}
