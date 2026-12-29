use std::env;
use std::path::PathBuf;
use std::process::Command;

fn main() {
    println!("cargo:rerun-if-changed=assets/app.rc");
    println!("cargo:rerun-if-changed=assets/deskpulse.ico");

    let target_os = env::var("CARGO_CFG_TARGET_OS").unwrap_or_default();
    if target_os != "windows" {
        return;
    }

    let out_dir = PathBuf::from(env::var("OUT_DIR").unwrap());
    let manifest_dir = PathBuf::from(env::var("CARGO_MANIFEST_DIR").unwrap());
    let rc_path = manifest_dir.join("assets").join("app.rc");
    let target_env = env::var("CARGO_CFG_TARGET_ENV").unwrap_or_default();

    if target_env == "gnu" {
        let obj = out_dir.join("deskpulse_res.o");
        let status = Command::new("windres")
            .args([
                "-I",
                manifest_dir.join("assets").to_str().unwrap(),
                rc_path.to_str().unwrap(),
                "-O",
                "coff",
                "-o",
                obj.to_str().unwrap(),
            ])
            .status();
        if let Ok(s) = status {
            if s.success() {
                println!("cargo:rustc-link-arg={}", obj.display());
            }
        }
    } else if target_env == "msvc" {
        let res = out_dir.join("deskpulse_res.res");
        let status = Command::new("rc")
            .args([
                "/fo",
                res.to_str().unwrap(),
                rc_path.to_str().unwrap(),
            ])
            .status();
        if let Ok(s) = status {
            if s.success() {
                println!("cargo:rustc-link-arg={}", res.display());
            }
        }
    }
}
