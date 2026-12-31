mod post;
mod release;
mod send;

use std::process::ExitCode;

pub type Result<T> = std::result::Result<T, Box<dyn std::error::Error>>;

const USAGE: &str = "usage: entiny-release <command>
  release-version [version-file]
  release-commits <base> <head>
  release-notes [out dir]
  release-github [out dir | --changelog <file>]
  release-site [out dir]
  release-send [out dir] [--ci-only] [--dry-run]
  changelog-release";

pub fn root() -> Result<std::path::PathBuf> {
    let start = std::env::current_dir()?;
    start
        .ancestors()
        .find(|dir| dir.join("upstream-commit").is_file() || dir.join("series").is_file())
        .map(std::path::Path::to_path_buf)
        .ok_or_else(|| "run inside the repository: upstream-commit not found".into())
}

pub fn read(path: &std::path::Path) -> Result<String> {
    let bytes = std::fs::read(path).map_err(|e| format!("{}: {e}", path.display()))?;
    Ok(match String::from_utf8(bytes) {
        Ok(text) => text,
        Err(error) => String::from_utf8_lossy(error.as_bytes()).into_owned(),
    })
}

pub fn hex(bytes: &[u8]) -> String {
    use std::fmt::Write;
    let mut out = String::with_capacity(bytes.len() * 2);
    for byte in bytes {
        write!(out, "{byte:02x}").unwrap();
    }
    out
}

pub fn warn(message: &str) {
    eprintln!("warn: {message}");
}

fn run() -> Result<ExitCode> {
    let args = std::env::args().skip(1).collect::<Vec<_>>();
    let Some((command, rest)) = args.split_first() else {
        return Err(USAGE.into());
    };
    let root = root()?;
    let passed = match command.as_str() {
        "release-version" => release::version(&root, rest),
        "release-commits" => release::commits(rest),
        "release-notes" => release::notes(&root, rest),
        "release-github" => release::github(rest),
        "release-site" => release::site(rest),
        "release-send" => send::run(rest),
        "changelog-release" => release::changelog(&root),
        _ => Err(USAGE.into()),
    }?;
    Ok(if passed {
        ExitCode::SUCCESS
    } else {
        ExitCode::FAILURE
    })
}

fn main() -> ExitCode {
    run().unwrap_or_else(|error| {
        eprintln!("entiny-release: {error}");
        ExitCode::FAILURE
    })
}
