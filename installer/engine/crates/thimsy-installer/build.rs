//! Windows identity resources for thimsy-installer.exe.
//!
//! Defender's ML models convicted the anonymous, unsigned engine
//! binary (Trojan:Win32/Bearfoos.A!ml, 2026-12-31). Version-info and
//! a manifest don't replace code signing, but a binary that states
//! who made it, what it is, and that it runs asInvoker scores like
//! software instead of a dropper, and gives false-positive
//! submissions a stable identity to attach to. Identity strings
//! match the Flutter app (installer/app/windows/runner/Runner.rc).

fn main() {
    // build.rs runs on the host; the resources belong to the target.
    println!("cargo:rerun-if-changed=build.rs");
    println!("cargo:rerun-if-changed=Cargo.toml");
    if std::env::var("CARGO_CFG_TARGET_OS").as_deref() != Ok("windows") {
        return;
    }
    let version = std::env::var("CARGO_PKG_VERSION").unwrap_or_else(|_| "0.1.0".into());
    let mut parts = version.split('.').map(|p| p.parse::<u64>().unwrap_or(0));
    let packed = (parts.next().unwrap_or(0) << 48)
        | (parts.next().unwrap_or(0) << 32)
        | (parts.next().unwrap_or(0) << 16);
    let file_version = format!("{version}.0");

    let mut res = winresource::WindowsResource::new();
    res.set("CompanyName", "org.thimsy")
        .set("ProductName", "Thimsy Installer")
        .set("FileDescription", "Thimsy Installer engine")
        .set("InternalName", "thimsy-installer")
        .set("OriginalFilename", "thimsy-installer.exe")
        .set("LegalCopyright", "Copyright (C) 2026 org.thimsy. All rights reserved.")
        .set("FileVersion", &file_version)
        .set("ProductVersion", &file_version)
        .set_version_info(winresource::VersionInfo::FILEVERSION, packed)
        .set_version_info(winresource::VersionInfo::PRODUCTVERSION, packed)
        // asInvoker: the engine must never auto-elevate; the driver-fix
        // step requests elevation explicitly for its own helper calls.
        .set_manifest(&format!(
            r#"<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0">
  <assemblyIdentity version="{file_version}" name="org.thimsy.thimsy-installer"/>
  <trustInfo xmlns="urn:schemas-microsoft-com:asm.v3">
    <security>
      <requestedPrivileges>
        <requestedExecutionLevel level="asInvoker" uiAccess="false"/>
      </requestedPrivileges>
    </security>
  </trustInfo>
  <compatibility xmlns="urn:schemas-microsoft-com:compatibility.v1">
    <application>
      <supportedOS Id="{{8e0f7a12-bfb3-4fe8-b9a5-48fd50a15a9a}}"/>
      <supportedOS Id="{{1f676c76-80e1-4239-95bb-83d0f6d0da78}}"/>
      <supportedOS Id="{{4a2f28e3-53b9-4441-ba9c-d69d4a4a6e38}}"/>
      <supportedOS Id="{{35138b9a-5d96-4fbd-8e2d-a2440225f93a}}"/>
    </application>
  </compatibility>
  <application xmlns="urn:schemas-microsoft-com:asm.v3">
    <windowsSettings>
      <longPathAware xmlns="http://schemas.microsoft.com/SMI/2016/WindowsSettings">true</longPathAware>
    </windowsSettings>
  </application>
</assembly>
"#,
        ));
    // Fail the build rather than ship anonymous again: identity
    // resources are the point of this file.
    res.compile().expect("embed Windows identity resources");
}
