fn main() {
    let config = slint_build::CompilerConfiguration::new()
        .with_style("fluent-dark".into())
        .embed_resources(slint_build::EmbedResourcesKind::EmbedFiles);
    slint_build::compile_with_config("ui/setup.slint", config).expect("compiling the setup's .slint files");

    // Only for Windows programs (not a Linux build cross-compiled on Windows).
    #[cfg(windows)]
    if std::env::var("CARGO_CFG_TARGET_OS").as_deref() == Ok("windows") {
        let mut res = winresource::WindowsResource::new();
        res.set_icon("../../../../res/rinkside.ico");
        res.set("ProductName", "RinkSide Setup");
        res.set("FileDescription", "RinkSide Setup");
        res.compile().expect("compiling the Windows resources");
    }
}
