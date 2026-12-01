//! Approve from the board: Claude Code's permission prompts, answered on the
//! device.
//!
//! `clawdmeter hook ask` runs on `PermissionRequest`. When the device is
//! connected it writes `<state>/asks/<id>.json` (tool, a short summary,
//! project, session) and waits up to [`WAIT_SECS`] for `<id>.ans` (`allow`
//! or `deny`), or for the request file to go away.
//!
//! Claude Code doesn't wait for this hook: its own prompt shows as usual and
//! the first answer wins, so nothing is slower. The hook also fires for calls
//! that end up approved without asking anyone, so the device shows a request
//! only once Claude Code says it is waiting on the user (a `Notification` for
//! that session, the attention alert's signal), and the daemon drops it as
//! soon as the session moves on (`PostToolUse`, `UserPromptSubmit`, `Stop`),
//! wherever it was answered. See [`Gate`].
//!
//! The daemon shows the oldest ready request (`{"ask":{...}}`), clears it
//! (`{"ask":null}`) when none is, and writes the answer file when the device
//! sends `{"ans":<id>,"ok":bool}`. Nothing is approved without a tap. The
//! request file holds the summary only while it is open.

use std::fs;
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

use serde::{Deserialize, Serialize};
use serde_json::{json, Value};

/// How long the hook waits for a tap before Claude Code asks in the terminal.
pub const WAIT_SECS: u64 = 120;
/// A request older than this is abandoned (its hook gave up).
pub const STALE_SECS: i64 = WAIT_SECS as i64 + 5;
/// Summary length on the device.
const SUMMARY_MAX: usize = 110;

/// One open permission prompt.
#[derive(Debug, Clone, Default, PartialEq, Eq, Serialize, Deserialize)]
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
    /// Session id (to match its hook events; never sent to the device).
    #[serde(default)]
    pub s: String,
    /// A question's full text (empty for a permission prompt): the key its
    /// answer goes back under.
    #[serde(default, skip_serializing_if = "String::is_empty")]
    pub q: String,
    /// A question's option labels, in order (empty for a permission prompt).
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub o: Vec<String>,
}

/// What the device answered.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Answer {
    /// Allow the permission prompt.
    Allow,
    /// Deny the permission prompt.
    Deny,
    /// A question's option, by index.
    Pick(usize),
}

/// Option label length on the device.
const OPTION_MAX: usize = 40;

/// Per session: when Claude Code last said it waits on the user, and when
/// the session last moved on (from events.log).
#[derive(Debug, Default)]
pub struct Gate {
    sessions: std::collections::HashMap<String, (i64, i64)>,
}

impl Gate {
    /// Note one hook event.
    pub fn on_event(&mut self, kind: clawdmeter_core::events::HookKind, session: &str, ts: i64) {
        use clawdmeter_core::events::HookKind;
        if session.is_empty() {
            return;
        }
        if self.sessions.len() > 256 {
            self.sessions.clear();
        }
        let e = self.sessions.entry(session.to_owned()).or_default();
        match kind {
            HookKind::Notification => e.0 = e.0.max(ts),
            HookKind::PostToolUse | HookKind::UserPromptSubmit | HookKind::Stop => e.1 = e.1.max(ts),
            _ => {}
        }
    }

    /// The session moved on after `r` was asked: it was answered elsewhere.
    pub fn resolved(&self, r: &Request) -> bool {
        self.sessions.get(&r.s).is_some_and(|e| e.1 > r.at)
    }

    /// Claude Code is waiting on the user for `r`.
    pub fn waiting(&self, r: &Request) -> bool {
        self.sessions.get(&r.s).is_some_and(|e| e.0 >= r.at)
    }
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
    shorten_to(s, SUMMARY_MAX)
}

fn shorten_to(s: &str, max: usize) -> String {
    let one: String = s.split_whitespace().collect::<Vec<_>>().join(" ");
    if one.chars().count() <= max {
        return one;
    }
    let mut out: String = one.chars().take(max - 3).collect();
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
    if tool == "AskUserQuestion" {
        let q = input.and_then(|i| i.get("questions")).and_then(|q| q.get(0));
        let text = |k: &str| q.and_then(|q| q.get(k)).and_then(Value::as_str);
        let project = v.get("cwd").and_then(Value::as_str).map(file_name).unwrap_or("");
        return Some((shorten(text("header").unwrap_or("Question")), shorten(text("question").unwrap_or("")), shorten(project)));
    }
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
///
/// A question (`AskUserQuestion`) also comes through here. The device answers
/// one with a single choice of 2 to 4 options ([`question`]); anything else
/// (several questions, multi-select) stays in the app.
pub fn would_prompt(v: &Value) -> bool {
    if v.get("tool_name").and_then(Value::as_str) == Some("AskUserQuestion") {
        // A question waits on the user in every mode, bypass included.
        return self::question(v).is_some();
    }
    !matches!(v.get("permission_mode").and_then(Value::as_str), Some("dontAsk" | "bypassPermissions"))
}

/// A question the device can answer: one question, single choice, 2 to 4
/// options. Its full text and option labels.
pub fn question(v: &Value) -> Option<(String, Vec<String>)> {
    if v.get("tool_name")?.as_str()? != "AskUserQuestion" {
        return None;
    }
    let [q] = v.get("tool_input")?.get("questions")?.as_array()?.as_slice() else { return None };
    if q.get("multiSelect").and_then(Value::as_bool) == Some(true) {
        return None;
    }
    let text = q.get("question")?.as_str()?.to_owned();
    let labels: Vec<String> = q
        .get("options")?
        .as_array()?
        .iter()
        .map(|o| o.get("label").and_then(Value::as_str).map(str::to_owned))
        .collect::<Option<_>>()?;
    (2..=4).contains(&labels.len()).then_some((text, labels))
}

/// Claude Code's decision for what the device answered: allow or deny a
/// permission prompt, or a question answered by its option's label.
fn decision(v: &Value, r: &Request, a: Answer) -> Option<String> {
    match a {
        Answer::Allow if r.o.is_empty() => Some(decision_json(true)),
        Answer::Deny => Some(decision_json(false)),
        Answer::Pick(i) => {
            let label = r.o.get(i)?;
            let mut input = v.get("tool_input")?.clone();
            let mut answers = serde_json::Map::new();
            answers.insert(r.q.clone(), Value::String(label.clone()));
            input.as_object_mut()?.insert("answers".into(), Value::Object(answers));
            let d = json!({ "behavior": "allow", "updatedInput": input });
            Some(json!({ "hookSpecificOutput": { "hookEventName": "PermissionRequest", "decision": d } }).to_string())
        }
        Answer::Allow => None,
    }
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

/// Run the hook: Claude Code's decision once the device answers, `None` to
/// leave it to the app.
pub fn hook(input: &str, state: &Path, now: i64, wait: Duration) -> Option<String> {
    let v: Value = serde_json::from_str(input).ok()?;
    let mode = v.get("permission_mode").and_then(Value::as_str).unwrap_or("-");
    let tool = v.get("tool_name").and_then(Value::as_str).unwrap_or("-");
    let sess: String = v.get("session_id").and_then(Value::as_str).unwrap_or("-").chars().take(8).collect();
    let trace = |what: &str| trace(state, now, &sess, tool, mode, what);
    if !would_prompt(&v) {
        trace("skipped: nothing the device can answer");
        return None;
    }
    let (t, m, p) = describe(&v)?;
    if !device_connected(state, now) {
        trace("skipped: device not connected");
        return None;
    }
    trace("waiting");
    fs::create_dir_all(dir(state)).ok()?;
    let id = std::process::id() ^ (now as u32).rotate_left(16);
    let s = v.get("session_id").and_then(Value::as_str).unwrap_or("").to_owned();
    let (q, o) = question(&v).unwrap_or_default();
    let req = Request { id, t, m, p, at: now, s, q, o };
    let tmp = dir(state).join(format!("{id}.tmp"));
    fs::write(&tmp, serde_json::to_vec(&req).ok()?).ok()?;
    fs::rename(&tmp, req_file(state, id)).ok()?;
    let answer = wait_answer(state, id, wait);
    trace(match answer {
        Some(Answer::Allow) => "allowed on the device",
        Some(Answer::Deny) => "denied on the device",
        Some(Answer::Pick(_)) => "answered on the device",
        None => "answered elsewhere or timed out",
    });
    let _ = fs::remove_file(req_file(state, id));
    let _ = fs::remove_file(ans_file(state, id));
    answer.and_then(|a| decision(&v, &req, a))
}

/// One line per hook run in `<state>/ask-trace.log` (tool name and outcome
/// only, never the command), kept under 64 KB.
fn trace(state: &Path, now: i64, sess: &str, tool: &str, mode: &str, what: &str) {
    use std::io::Write;
    let path = state.join("ask-trace.log");
    if fs::metadata(&path).is_ok_and(|m| m.len() > 64 * 1024) {
        let _ = fs::remove_file(&path);
    }
    if let Ok(mut f) = fs::OpenOptions::new().create(true).append(true).open(&path) {
        let _ = writeln!(f, "{now} {sess} {tool} {mode}: {what}");
    }
}

fn wait_answer(state: &Path, id: u32, wait: Duration) -> Option<Answer> {
    let until = Instant::now() + wait;
    while Instant::now() < until {
        if let Ok(a) = fs::read_to_string(ans_file(state, id)) {
            return match a.trim() {
                "allow" => Some(Answer::Allow),
                "deny" => Some(Answer::Deny),
                other => other.strip_prefix("pick ").and_then(|n| n.parse().ok()).map(Answer::Pick),
            };
        }
        if !req_file(state, id).exists() {
            return None; // answered elsewhere: the daemon dropped it
        }
        std::thread::sleep(Duration::from_millis(200));
    }
    None
}

/// The oldest request to show: Claude Code is waiting on the user for it.
/// Stale requests and ones answered elsewhere are removed.
pub fn next(state: &Path, now: i64, gate: &Gate) -> Option<Request> {
    let mut ready = Vec::new();
    for r in all(state, now) {
        if gate.resolved(&r) {
            let _ = fs::remove_file(req_file(state, r.id));
        } else if !r.o.is_empty() || gate.waiting(&r) {
            // A question always waits on the user; a permission prompt only
            // once Claude Code says so.
            ready.push(r);
        }
    }
    ready.into_iter().min_by_key(|r| (r.at, r.id))
}

/// The oldest open request; stale ones are removed.
pub fn oldest(state: &Path, now: i64) -> Option<Request> {
    all(state, now).into_iter().min_by_key(|r| (r.at, r.id))
}

fn all(state: &Path, now: i64) -> Vec<Request> {
    let mut open: Vec<Request> = Vec::new();
    let Ok(entries) = fs::read_dir(dir(state)) else { return open };
    for e in entries.flatten() {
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
    open
}

/// Record the device's answer for the waiting hook (only for an open
/// request). `pick`: the option tapped, for a question.
pub fn answer(state: &Path, id: u32, allow: bool, pick: Option<u8>) -> bool {
    let text = match pick {
        Some(i) => format!("pick {i}"),
        None => (if allow { "allow" } else { "deny" }).to_owned(),
    };
    req_file(state, id).exists() && fs::write(ans_file(state, id), text).is_ok()
}

/// The device write: the request to show, or `{"ask":null}` to clear it.
/// `chime`: the device chimes for it (the alert chime setting).
pub fn device_json(r: Option<&Request>, chime: bool) -> String {
    match r {
        Some(r) => {
            let mut ask = json!({ "id": r.id, "t": r.t, "m": r.m, "p": r.p, "c": chime });
            if !r.o.is_empty() {
                let o: Vec<String> = r.o.iter().map(|l| shorten_to(l, OPTION_MAX)).collect();
                ask["o"] = json!(o);
            }
            json!({ "ask": ask }).to_string()
        }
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
        assert!(!would_prompt(&json!({"permission_mode":"default","tool_name":"AskUserQuestion"})));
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
        let r1 = Request { id: 1, t: "Bash".into(), m: "ls".into(), p: "p".into(), at: now - 2, s: "a".into(), ..Default::default() };
        let r2 = Request { id: 2, at: now - 1, ..r1.clone() };
        let old = Request { id: 3, at: now - STALE_SECS - 1, ..r1.clone() };
        for r in [&r1, &r2, &old] {
            fs::write(req_file(&state, r.id), serde_json::to_vec(r).unwrap()).unwrap();
        }
        assert_eq!(oldest(&state, now), Some(r1.clone()));
        assert!(!req_file(&state, 3).exists());
        assert!(answer(&state, 1, true, None));
        assert!(!answer(&state, 9, true, None));
        assert_eq!(wait_answer(&state, 1, Duration::from_millis(50)), Some(Answer::Allow));
        assert_eq!(device_json(Some(&r1), false), r#"{"ask":{"id":1,"t":"Bash","m":"ls","p":"p","c":false}}"#);
        assert_eq!(device_json(None, true), r#"{"ask":null}"#);
        let _ = fs::remove_dir_all(&state);
    }

    #[test]
    fn answers_a_question() {
        let v = json!({"tool_name":"AskUserQuestion","permission_mode":"default","cwd":"/p","tool_input":{"questions":[
            {"question":"Which one?","header":"Pick","multiSelect":false,"options":[{"label":"Red","description":"r"},{"label":"Blue","description":"b"}]}]}});
        assert!(would_prompt(&v));
        let mut bypass = v.clone();
        bypass["permission_mode"] = json!("bypassPermissions");
        assert!(would_prompt(&bypass), "a question asks in every mode");
        assert_eq!(describe(&v), Some(("Pick".into(), "Which one?".into(), "p".into())));
        let (q, o) = question(&v).unwrap();
        let r = Request { id: 5, q, o, ..Default::default() };
        let out: Value = serde_json::from_str(&decision(&v, &r, Answer::Pick(1)).unwrap()).unwrap();
        let d = &out["hookSpecificOutput"]["decision"];
        assert_eq!(d["behavior"], "allow");
        assert_eq!(d["updatedInput"]["answers"]["Which one?"], "Blue");
        assert_eq!(d["updatedInput"]["questions"][0]["header"], "Pick");
        assert_eq!(decision(&v, &r, Answer::Pick(2)), None);
        assert_eq!(decision(&v, &r, Answer::Allow), None);
        assert!(device_json(Some(&r), true).ends_with(r#""c":true,"o":["Red","Blue"]}}"#));
        // Several questions, or multi-select: left to the app.
        let mut multi = v.clone();
        multi["tool_input"]["questions"][0]["multiSelect"] = json!(true);
        assert!(!would_prompt(&multi));
        let mut two = v.clone();
        let q0 = two["tool_input"]["questions"][0].clone();
        two["tool_input"]["questions"] = json!([q0.clone(), q0]);
        assert!(!would_prompt(&two));
    }

    #[test]
    fn shows_only_while_claude_waits() {
        use clawdmeter_core::events::HookKind;
        let state = std::env::temp_dir().join(format!("cm-gate-{}", std::process::id()));
        let _ = fs::remove_dir_all(&state);
        fs::create_dir_all(dir(&state)).unwrap();
        let now = 1_000_000;
        let r = Request { id: 7, t: "Bash".into(), m: "ls".into(), p: "p".into(), at: now - 1, s: "a".into(), ..Default::default() };
        fs::write(req_file(&state, 7), serde_json::to_vec(&r).unwrap()).unwrap();
        let mut g = Gate::default();
        // Approved without asking anyone: never shown.
        assert_eq!(next(&state, now, &g), None);
        // A prompt in another session, or from before this request: still hidden.
        g.on_event(HookKind::Notification, "b", now);
        g.on_event(HookKind::Notification, "a", now - 5);
        assert_eq!(next(&state, now, &g), None);
        // Claude Code waits on the user: shown.
        g.on_event(HookKind::Notification, "a", now);
        assert_eq!(next(&state, now, &g), Some(r.clone()));
        // Answered in the app: dropped, and the hook stops waiting.
        g.on_event(HookKind::PostToolUse, "a", now + 1);
        assert_eq!(next(&state, now + 1, &g), None);
        assert!(!req_file(&state, 7).exists());
        assert_eq!(wait_answer(&state, 7, Duration::from_secs(5)), None);
        let _ = fs::remove_dir_all(&state);
    }
}
