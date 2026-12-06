//! ReLink's store, the files of the GitHub release `build-tools` (docs/dev/reference/releases.md, "tools.lock"): a
//! tool's archive downloaded, asked after and uploaded, with curl (as the builder's other downloads: crate::runtimes).
//! Also a release API read the same way ([`json`], [`download_checked`]: `relink-packager release fetch-bases`).
//! Anyone downloads and asks with no account; an upload takes a token that writes the repository's releases
//! (`RELEASE_TOKEN`).

use super::lock::{Part, RELEASE, REPO};
use std::io::Write;
use std::path::{Path, PathBuf};
use std::process::Stdio;

fn curl() -> Result<PathBuf, String> {
    crate::runtimes::downloader("curl", std::env::var_os("PATH"), &[]).ok_or_else(|| "no curl on this PC".into())
}

/// The network, for an install: [`download`].
#[derive(Debug)]
pub struct Net;

impl build_tools::Host for Net {
    fn get(&self, url: &str, to: &Path, most: u64, _: &dyn Fn(u64)) -> Result<(), String> {
        download(url, to, most)
    }
}

/// `url` into `to`, refused past `most` bytes.
pub fn download(url: &str, to: &Path, most: u64) -> Result<(), String> {
    let output = build_core::child::output(
        build_core::child::command(curl()?)
            .args(crate::runtimes::CURL)
            .args(["-A", "relink-tools", "--max-filesize", &most.to_string(), "-o"])
            .arg(to)
            .arg(url),
    )
    .map_err(|e| format!("curl did not start: {e}"))?;
    if !output.status.success() {
        return Err(format!(
            "{url}: curl failed ({}): {}",
            output.status,
            String::from_utf8_lossy(&output.stderr).trim()
        ));
    }
    // (older curls hold --max-filesize to the Content-Length alone: an answer with none is measured here)
    if std::fs::metadata(to).map_or(0, |m| m.len()) > most {
        let _ = std::fs::remove_file(to);
        return Err(format!("{url}: the answer is over {most} bytes"));
    }
    Ok(())
}

/// How many times an ask of the server is made in all, and how long before each try again (10 s, then 20 s).
const TRIES: u64 = 3;

fn wait_before(n: u64) {
    if n > 0 {
        std::thread::sleep(std::time::Duration::from_secs(10 * n));
    }
}

/// `url`'s JSON (anonymous, https only), asked again up to three times in all, 10 s then 20 s apart, when the answer
/// fails or is not JSON; the last try's error.
pub fn json(url: &str) -> Result<serde_json::Value, String> {
    let mut last = String::new();
    for n in 0..TRIES {
        wait_before(n);
        let out = build_core::child::output(
            build_core::child::command(curl()?)
                .args(crate::runtimes::CURL_SAFE)
                .args(["-fsSL", "--max-time", "120", "-A", "relink-tools", "-H", "Accept: application/json"])
                .arg(url),
        );
        last = match out {
            Ok(o) if o.status.success() => match serde_json::from_slice(&o.stdout) {
                Ok(v) => return Ok(v),
                Err(e) => format!("{url}: not JSON ({e})"),
            },
            Ok(o) => format!("{url}: curl failed ({})", o.status),
            Err(e) => format!("curl did not start: {e}"),
        };
    }
    Err(last)
}

/// `url` into `to` (through `to.part`, removed whatever happens), checked to be `size` bytes with this SHA-256; nothing
/// downloaded when `to` has those bytes already.
pub fn download_checked(url: &str, to: &Path, sha256: &str, size: u64) -> Result<(), String> {
    if crate::sha256_file(to).is_ok_and(|(sha, n)| sha == sha256 && n == size) {
        return Ok(());
    }
    if let Some(parent) = to.parent() {
        std::fs::create_dir_all(parent).map_err(|e| format!("{}: {e}", parent.display()))?;
    }
    let mut part = to.as_os_str().to_owned();
    part.push(".part");
    let part = PathBuf::from(part);
    let got = download(url, &part, size).and_then(|()| crate::sha256_file(&part)).and_then(|(sha, n)| {
        if sha == sha256 && n == size {
            std::fs::rename(&part, to).map_err(|e| format!("{}: {e}", to.display()))
        } else {
            Err(format!("{url}: {n} bytes, SHA-256 {sha}; {size} bytes, {sha256} wanted"))
        }
    });
    let _ = std::fs::remove_file(&part);
    got
}

/// Whether a tool's copy is in the store.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum InStore {
    /// There, with the size and SHA-256 the package API lists for it.
    There {
        /// Its size, if listed.
        size: Option<u64>,
        /// Its SHA-256, if listed.
        sha256: Option<String>,
    },
    /// Not there: the server answered, and its version's list has no such file (or there is no such version).
    Missing,
    /// The server could not be asked (no network, an error of its own, an answer that is not the list), every try:
    /// why, the last time. Not the same as missing: nothing is known.
    Unreached(String),
}

/// The release's API address: its files, each with its size and SHA-256 (`digest`), and its id.
fn release_api() -> String {
    format!("https://api.github.com/repos/{REPO}/releases/tags/{RELEASE}")
}

/// The release's API answer as `<body>\n<HTTP status>` (anonymous), asked up to three times in all as [`json`] is
/// when it can't be reached; `Err` when it never said anything.
fn ask_release() -> Result<Vec<u8>, String> {
    let api = release_api();
    let c = curl().map_err(|_| "no curl on this PC".to_string())?;
    let mut last = String::new();
    for n in 0..TRIES {
        wait_before(n);
        // (no -f: a 404, no such release, is an answer, not a failure)
        let out = build_core::child::output(
            build_core::child::command(&c)
                .args(crate::runtimes::CURL_SAFE)
                .args(["-sSL", "--max-time", "60", "-A", "relink-tools", "-H", "Accept: application/vnd.github+json"])
                .args(["-w", "\n%{http_code}"])
                .arg(&api),
        )
        .map_err(|e| format!("curl did not start: {e}"))?;
        let text = String::from_utf8_lossy(&out.stdout);
        match text.rsplit_once('\n').map(|(_, c)| c.trim()).unwrap_or("") {
            "" | "000" => last = format!("{api}: not reached"),
            c if c.starts_with('5') => last = format!("{api}: HTTP {c}"),
            _ => return Ok(out.stdout),
        }
    }
    Err(last)
}

/// Whether a tool's copy is in the store, from the release's list of its files (anonymous).
pub fn exists(p: &Part) -> InStore {
    let Some(file) = p.in_store() else { return InStore::Missing };
    match ask_release() {
        Ok(out) => answer(&out, file).unwrap_or_else(|why| InStore::Unreached(format!("{}: {why}", release_api()))),
        Err(why) => InStore::Unreached(why),
    }
}

/// What the release API's answer (`<body>\n<HTTP status>`) says of `file`; `Err` when it says nothing (no answer, the
/// server's own error, a body that is not a release).
fn answer(out: &[u8], file: &str) -> Result<InStore, String> {
    let text = String::from_utf8_lossy(out);
    let (body, code) = text.rsplit_once('\n').unwrap_or(("", &text));
    match code.trim() {
        "404" => Ok(InStore::Missing),
        "200" => {
            let Ok(release) = serde_json::from_str::<serde_json::Value>(body) else {
                return Err("an answer that is not a release".into());
            };
            let Some(files) = release["assets"].as_array() else {
                return Err("an answer that is not a release".into());
            };
            Ok(files.iter().find(|f| f["name"].as_str() == Some(file)).map_or(InStore::Missing, |f| InStore::There {
                size: f["size"].as_u64(),
                sha256: f["digest"].as_str().and_then(|d| d.strip_prefix("sha256:")).map(str::to_string),
            }))
        }
        "000" | "" => Err("not reached".into()),
        c => Err(format!("HTTP {c}")),
    }
}

/// The release's id, from its API answer.
fn release_id(out: &[u8]) -> Result<u64, String> {
    let text = String::from_utf8_lossy(out);
    let (body, code) = text.rsplit_once('\n').unwrap_or(("", &text));
    match code.trim() {
        "200" => serde_json::from_str::<serde_json::Value>(body)
            .ok()
            .and_then(|v| v["id"].as_u64())
            .ok_or_else(|| "an answer that is not a release".to_string()),
        "404" => Err(format!("{REPO} has no release {RELEASE}: make it first (a prerelease, never the latest)")),
        c => Err(format!("HTTP {c}")),
    }
}

/// The archive at `path` put in the store as `t`'s copy (POST to the release's uploads). A copy there already (422) is
/// kept when it is the same: its bytes cannot change.
pub fn put(path: &Path, t: &Part, mut say: impl FnMut(&str)) -> Result<(), String> {
    let file = t.in_store().ok_or("no address in the store")?.to_string();
    let token = crate::env("RELEASE_TOKEN")
        .filter(|t| !t.is_empty())
        .ok_or_else(|| format!("RELEASE_TOKEN is needed (a token that writes {REPO}'s releases)"))?;
    let id = release_id(&ask_release()?)?;
    let to = format!("https://uploads.github.com/repos/{REPO}/releases/{id}/assets?name={file}");
    // (the token by stdin, never on the command line: `-H @-`)
    let mut post = build_core::child::command(curl()?);
    post.args(crate::runtimes::CURL_SAFE)
        .args(["-sS", "-X", "POST", "--max-time", "1800", "-A", "relink-tools"])
        .args(["-H", "@-", "-H", "Accept: application/vnd.github+json", "-H", "Content-Type: application/zstd"])
        .arg("--upload-file")
        .arg(path)
        .args(["-w", "\n%{http_code}"])
        .arg(&to)
        .stdin(Stdio::piped())
        .stdout(Stdio::piped())
        .stderr(Stdio::piped());
    let mut child = build_core::child::spawn(&mut post).map_err(|e| format!("curl did not start: {e}"))?;
    if let Some(mut stdin) = child.stdin.take() {
        stdin.write_all(format!("Authorization: Bearer {token}\n").as_bytes()).map_err(|e| e.to_string())?;
    }
    let out = child.wait_with_output().map_err(|e| e.to_string())?;
    for line in String::from_utf8_lossy(&out.stderr).lines() {
        say(line);
    }
    let text = String::from_utf8_lossy(&out.stdout);
    let (body, code) = text.rsplit_once('\n').unwrap_or(("", &text));
    match code.trim() {
        "200" | "201" => say(&format!("uploaded {file}")),
        "422" => {
            let (size, sha) = match exists(t) {
                InStore::There { size, sha256 } => (size, sha256),
                _ => (None, None),
            };
            if size != Some(t.size) || sha.as_deref() != Some(t.sha256.as_str()) {
                return Err(format!(
                    "{file} is in the release already with other bytes ({size:?} bytes, SHA-256 {sha:?}): a new \
                     version, then"
                ));
            }
            say(&format!("{file} is in the release already"));
        }
        c => return Err(format!("POST {file}: HTTP {c} {}", body.chars().take(300).collect::<String>())),
    }
    Ok(())
}

#[cfg(test)]
pub(crate) mod tests {
    use super::*;
    use crate::tools::lock::Tool;

    /// A tool of one archive of ours, as `dev tools add` writes one.
    pub(crate) fn tool(name: &str, version: &str, system: &str, sha: &str, size: u64) -> Tool {
        let mut t = Tool {
            name: name.into(),
            version: version.into(),
            system: system.into(),
            dest: format!("tools/{name}"),
            parts: vec![],
        };
        let urls = t.store_urls(sha);
        t.parts.push(Part { sha256: sha.into(), size, prefix: "-".into(), urls });
        t
    }

    #[test]
    fn missing_and_unreached_are_told_apart() {
        let f = "llvm-linux-x64-1-abc.tar.zst";
        let release = format!(
            r#"{{"id":42,"assets":[{{"name":"{f}","size":12,"digest":"sha256:abc"}},{{"name":"x","size":1}}]}}"#
        );
        assert_eq!(
            answer(format!("{release}\n200").as_bytes(), f),
            Ok(InStore::There { size: Some(12), sha256: Some("abc".into()) })
        );
        assert_eq!(answer(format!("{release}\n200").as_bytes(), "y"), Ok(InStore::Missing));
        assert_eq!(answer(b"{\"message\":\"Not Found\"}\n404", f), Ok(InStore::Missing));
        assert!(answer(b"\n000", f).is_err(), "not reached");
        assert!(answer(b"<html>bad gateway</html>\n502", f).is_err());
        assert!(answer(b"<html>a login page</html>\n200", f).is_err(), "not a release");
        assert_eq!(release_id(format!("{release}\n200").as_bytes()), Ok(42));
        assert!(release_id(b"{}\n404").unwrap_err().contains("make it first"));
    }
}
