fn main() {
    println!("cargo:rerun-if-changed=../../assets/IDCam.ico");
    if std::env::var("CARGO_CFG_TARGET_OS").as_deref() != Ok("windows") {
        return;
    }

    let icon = std::path::Path::new(env!("CARGO_MANIFEST_DIR")).join("../../assets/IDCam.ico");
    if let Err(error) = winresource::WindowsResource::new()
        .set_icon(&icon.to_string_lossy())
        .compile()
    {
        panic!("failed to embed IDCam Windows icon: {error}");
    }
}
