//! Approve from the board: Claude Code's permission prompts, answered on the
//! device.
//!
//! `clawdmeter hook ask` runs on `PermissionRequest`. When the device is
//! connected it writes `<state>/asks/<id>.json` (tool, a short summary,
//! project) and waits up to [`WAIT_SECS`] for `<id>.ans` (`allow` or
//! `deny`). The daemon shows the oldest open request on the device
//! (`{"ask":{...}}`), clears it (`{"ask":null}`) when none is open, and
//! writes the answer file when the device sends `{"ans":<id>,"ok":bool}`.
//!
//! Nothing is approved without a tap: no device, no answer in time, or any
//! error, and the hook prints nothing, so Claude Code asks in the terminal
//! as usual. The request file holds the summary only while it is open.

use std::fs;
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

use serde::{Deserialize, Serialize};
use serde_json::{json, Value};

/// How long the hook waits for a tap before Claude Code asks in the terminal.
pub const WAIT_SECS: u64 = 30;
/// A request older than this is abandoned (its hook gave up).
pub const STALE_SECS: i64 = WAIT_SECS as i64 + 5;
/// Summary length on the device.
const SUMMARY_MAX: usize = 110;

/// One open permission prompt.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct Request {
    /// Unique per prompt.
    pub id: u32,
    /// Tool name (`Bash`, `Edit`, an MCP tool).
    pub t: String,
    /// What it wants to do, shortened.
    pub m: String,
    /// Project (the folder name).
    pub p: String,
    /// When it was asked (unix seconds).
    pub at: i64,
}

/// `<state>/asks`.
pub fn dir(state: &Path) -> PathBuf {
    state.join("asks")
}

fn req_file(state: &Path, id: u32) -> PathBuf {
    dir(state).join(format!("{id}.json"))
}

fn ans_file(state: &Path, id: u32) -> PathBuf {
    dir(state).join(format!("{id}.ans"))
}

fn shorten(s: &str) -> String {
    let one: String = s.split_whitespace().collect::<Vec<_>>().join(" ");
    if one.chars().count() <= SUMMARY_MAX {
        return one;
    }
    let mut out: String = one.chars().take(SUMMARY_MAX - 3).collect();
    out.push_str("...");
    out
}

fn file_name(p: &str) -> &str {
    p.rsplit(['/', '\\']).find(|s| !s.is_empty()).unwrap_or(p)
}

/// The request a `PermissionRequest` hook input describes (id and time left
/// for the caller).
pub fn describe(v: &Value) -> Option<(String, String, String)> {
    let tool = v.get("tool_name")?.as_str()?.to_owned();
    let input = v.get("tool_input");
    let field = |k: &str| input.and_then(|i| i.get(k)).and_then(Value::as_str);
    let what = if let Some(c) = field("command") {
        c.to_owned()
    } else if let Some(p) = field("file_path").or_else(|| field("notebook_path")) {
        file_name(p).to_owned()
    } else if let Some(u) = field("url") {
        u.to_owned()
    } else if let Some(d) = field("description").or_else(|| field("prompt")) {
        d.to_owned()
    } else {
        String::new()
    };
    let project = v.get("cwd").and_then(Value::as_str).map(file_name).unwrap_or("").to_owned();
    let tool = tool.strip_prefix("mcp__").map_or(tool.clone(), |t| t.rsplit("__").next().unwrap_or(t).to_owned());
    Some((shorten(&tool), shorten(&what), shorten(&project)))
}

/// Claude Code would have asked a person. PermissionRequest also runs for a
/// call that can't prompt and would be auto-denied (`dontAsk`); the device
/// stays out of those, so it never adds an approval the app wouldn't ask for.
pub fn would_prompt(v: &Value) -> bool {
    !matches!(v.get("permission_mode").and_then(Value::as_str), Some("dontAsk" | "bypassPermissions"))
}

/// The hook's answer for Claude Code.
pub fn decision_json(allow: bool) -> String {
    let decision = if allow {
        json!({ "behavior": "allow" })
    } else {
        json!({ "behavior": "deny", "message": "Denied on the Clawdmeter." })
    };
    json!({ "hookSpecificOutput": { "hookEventName": "PermissionRequest", "decision": decision } }).to_string()
}

/// The device is connected right now (the tray's status file is fresh).
fn device_connected(state: &Path, now: i64) -> bool {
    let Ok(text) = fs::read_to_string(state.join("app-status.json")) else { return false };
    let Ok(s) = serde_json::from_str::<crate::ipc::StatusSnapshot>(&text) else { return false };
    s.alive(now) && s.link == "connected"
}

/// Run the hook: `Some(allow)` once the device answers, `None` to leave it to
/// the terminal.
pub fn hook(input: &str, state: &Path, now: i64, wait: Duration) -> Option<bool> {
    let v: Value = serde_json::from_str(input).ok()?;
    if !would_prompt(&v) {
        return None;
    }
    let (t, m, p) = describe(&v)?;
    if !device_connected(state, now) {
        return None;
    }
    fs::create_dir_all(dir(state)).ok()?;
    let id = std::process::id() ^ (now as u32).rotate_left(16);
    let req = Request { id, t, m, p, at: now };
    let tmp = dir(state).join(format!("{id}.tmp"));
    fs::write(&tmp, serde_json::to_vec(&req).ok()?).ok()?;
    fs::rename(&tmp, req_file(state, id)).ok()?;
    let answer = wait_answer(state, id, wait);
    let _ = fs::remove_file(req_file(state, id));
    let _ = fs::remove_file(ans_file(state, id));
    answer
}

fn wait_answer(state: &Path, id: u32, wait: Duration) -> Option<bool> {
    let until = Instant::now() + wait;
    while Instant::now() < until {
        if let Ok(a) = fs::read_to_string(ans_file(state, id)) {
            return match a.trim() {
                "allow" => Some(true),
                "deny" => Some(false),
                _ => None,
            };
        }
        std::thread::sleep(Duration::from_millis(200));
    }
    None
}

/// The oldest open request; stale ones are removed.
pub fn oldest(state: &Path, now: i64) -> Option<Request> {
    let mut open: Vec<Request> = Vec::new();
    for e in fs::read_dir(dir(state)).ok()?.flatten() {
        let path = e.path();
        if path.extension().and_then(|x| x.to_str()) != Some("json") {
            continue;
        }
        match fs::read(&path).ok().and_then(|b| serde_json::from_slice::<Request>(&b).ok()) {
            Some(r) if now - r.at <= STALE_SECS => open.push(r),
            _ => {
                let _ = fs::remove_file(&path);
            }
        }
    }
    open.into_iter().min_by_key(|r| (r.at, r.id))
}

/// Record the device's answer for the waiting hook (only for an open request).
pub fn answer(state: &Path, id: u32, allow: bool) -> bool {
    req_file(state, id).exists() && fs::write(ans_file(state, id), if allow { "allow" } else { "deny" }).is_ok()
}

/// The device write: the request to show, or `{"ask":null}` to clear it.
pub fn device_json(r: Option<&Request>) -> String {
    match r {
        Some(r) => json!({ "ask": { "id": r.id, "t": r.t, "m": r.m, "p": r.p } }).to_string(),
        None => json!({ "ask": null }).to_string(),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn describes_tools() {
        let v = json!({"tool_name":"Bash","tool_input":{"command":"git  push\n origin main"},"cwd":"C:\\Dev\\BizTrakker"});
        assert_eq!(describe(&v), Some(("Bash".into(), "git push origin main".into(), "BizTrakker".into())));
        let v = json!({"tool_name":"Edit","tool_input":{"file_path":"/home/m/src/main.rs"},"cwd":"/home/m/proj/"});
        assert_eq!(describe(&v), Some(("Edit".into(), "main.rs".into(), "proj".into())));
        let v = json!({"tool_name":"mcp__github__create_pr","tool_input":{}});
        assert_eq!(describe(&v).unwrap().0, "create_pr");
        let long = "x".repeat(300);
        assert_eq!(describe(&json!({"tool_name":"Bash","tool_input":{"command":long}})).unwrap().1.chars().count(), SUMMARY_MAX);
    }

    #[test]
    fn only_where_a_person_would_be_asked() {
        assert!(would_prompt(&json!({"permission_mode":"default"})));
        assert!(would_prompt(&json!({"permission_mode":"acceptEdits"})));
        assert!(would_prompt(&json!({})));
        assert!(!would_prompt(&json!({"permission_mode":"dontAsk"})));
        assert!(!would_prompt(&json!({"permission_mode":"bypassPermissions"})));
    }

    #[test]
    fn decisions() {
        let a: Value = serde_json::from_str(&decision_json(true)).unwrap();
        assert_eq!(a["hookSpecificOutput"]["decision"]["behavior"], "allow");
        assert_eq!(a["hookSpecificOutput"]["hookEventName"], "PermissionRequest");
        let d: Value = serde_json::from_str(&decision_json(false)).unwrap();
        assert_eq!(d["hookSpecificOutput"]["decision"]["behavior"], "deny");
    }

    #[test]
    fn round_trip() {
        let state = std::env::temp_dir().join(format!("cm-ask-{}", std::process::id()));
        let _ = fs::remove_dir_all(&state);
        fs::create_dir_all(dir(&state)).unwrap();
        let now = 1_000_000;
        // No device: the terminal decides, and nothing is left behind.
        let input = r#"{"tool_name":"Bash","tool_input":{"command":"ls"},"cwd":"/p"}"#;
        assert_eq!(hook(input, &state, now, Duration::from_millis(10)), None);
        assert!(oldest(&state, now).is_none());
        // The daemon side: oldest first, stale dropped, answers only for open ones.
        let r1 = Request { id: 1, t: "Bash".into(), m: "ls".into(), p: "p".into(), at: now - 2 };
        let r2 = Request { id: 2, at: now - 1, ..r1.clone() };
        let old = Request { id: 3, at: now - STALE_SECS - 1, ..r1.clone() };
        for r in [&r1, &r2, &old] {
            fs::write(req_file(&state, r.id), serde_json::to_vec(r).unwrap()).unwrap();
        }
        assert_eq!(oldest(&state, now), Some(r1.clone()));
        assert!(!req_file(&state, 3).exists());
        assert!(answer(&state, 1, true));
        assert!(!answer(&state, 9, true));
        assert_eq!(wait_answer(&state, 1, Duration::from_millis(50)), Some(true));
        assert_eq!(device_json(Some(&r1)), r#"{"ask":{"id":1,"t":"Bash","m":"ls","p":"p"}}"#);
        assert_eq!(device_json(None), r#"{"ask":null}"#);
        let _ = fs::remove_dir_all(&state);
    }
}
