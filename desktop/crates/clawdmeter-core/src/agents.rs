//! The agents view (`ag` write): every recent Claude Code and Codex session
//! and whether it is working, waiting on the user, or done.
//!
//! * Claude Code: the hook's `events.log` (see [`crate::events`]). A prompt
//!   or a tool call is working, a `Notification` or the question tool is
//!   waiting (unless the turn had already stopped: that is the idle nudge),
//!   `Stop` is done. The title is the session's last `customTitle` in its
//!   transcript, else the folder it runs in.
//! * Codex: `~/.codex/agent-status/<id>.json` (`busy`, `waiting`, `idle`),
//!   titled from `~/.codex/session_index.jsonl`.
//!
//! Sessions drop off once quiet for long: working [`WORKING_FOR`], waiting
//! [`WAITING_FOR`], done [`DONE_FOR`] (a killed session never says so).
//!
//! Stuck sessions: each working row carries how long it has gone without a
//! sign of life, and whether its last [`LOOP_REPEATS`] tool calls were the
//! same command failing (from the transcript's tail). The device holds the
//! threshold and the off switch, and nudges.

use std::collections::{HashMap, HashSet};
use std::fs;
use std::io::{Read, Seek, SeekFrom};
use std::path::{Path, PathBuf};
use std::time::SystemTime;

use crate::events::{EventTail, HookEvent, HookKind};

/// A working session with no event for this long is gone (s). Past the
/// device's longest stuck threshold (60 min), so a stuck row stays to be seen.
pub const WORKING_FOR: i64 = 65 * 60;
/// A working session with no transcript behind it drops off sooner: Codex
/// leaves `busy` records with no transcript that never end (s).
pub const UNTRACED_WORKING_FOR: i64 = 30 * 60;
/// The same command failing this many times in a row is a loop.
pub const LOOP_REPEATS: usize = 3;
/// A working row reports its quiet minutes from here (the device's shortest
/// stuck threshold).
pub const QUIET_FROM_MIN: i64 = 10;
/// The quiet-minutes value that means "looping".
pub const LOOPING: i64 = 255;
/// Transcript tail read for the loop check (bytes).
const LOOP_TAIL: u64 = 256 * 1024;
/// A waiting session drops off after this long (s).
pub const WAITING_FOR: i64 = 3 * 60 * 60;
/// A finished session shows this long (s).
pub const DONE_FOR: i64 = 30 * 60;
/// Rows the device shows.
pub const MAX_ROWS: usize = 7;
/// Characters of a title sent (device fonts are ASCII).
pub const TITLE_MAX: usize = 30;

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
/// Where a session is.
pub enum State {
    /// Needs the user: a permission, a question.
    Waiting,
    /// Running a turn.
    Working,
    /// The turn finished.
    Done,
}

impl State {
    fn code(self) -> &'static str {
        match self {
            State::Waiting => "w",
            State::Working => "r",
            State::Done => "d",
        }
    }
    fn order(self) -> u8 {
        match self {
            State::Waiting => 0,
            State::Working => 1,
            State::Done => 2,
        }
    }
    fn keep_for(self) -> i64 {
        match self {
            State::Waiting => WAITING_FOR,
            State::Working => WORKING_FOR,
            State::Done => DONE_FOR,
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
/// Which CLI runs the session.
pub enum Tool {
    /// Claude Code.
    Claude,
    /// Codex.
    Codex,
}

impl Tool {
    fn code(self) -> &'static str {
        match self {
            Tool::Claude => "cl",
            Tool::Codex => "cx",
        }
    }
}

#[derive(Debug, Clone, PartialEq, Eq)]
/// One session as the device shows it.
pub struct Agent {
    /// Claude Code or Codex.
    pub tool: Tool,
    /// Session id.
    pub id: String,
    /// Short ASCII title.
    pub title: String,
    /// Waiting, working or done.
    pub state: State,
    /// When it entered this state (unix s).
    pub since: i64,
    /// Its last sign of life (unix s).
    pub last: i64,
    /// Its last [`LOOP_REPEATS`] tool calls were one command failing.
    pub looping: bool,
    /// A transcript backs `last`, so a long quiet spell means something.
    pub traced: bool,
}

/// One Claude session's state from its hook events, in order.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ClaudeSession {
    /// Current state.
    pub state: State,
    /// When it entered it (unix s).
    pub since: i64,
    /// Last event (unix s).
    pub last: i64,
    /// Config dir (account) it runs under.
    pub account: Option<PathBuf>,
}

/// Apply one hook event to the per-session map.
pub fn apply_event(map: &mut HashMap<String, ClaudeSession>, ev: &HookEvent) {
    if ev.session.is_empty() {
        return;
    }
    let prev = map.get(&ev.session).map(|s| s.state);
    let next = match ev.kind {
        HookKind::UserPromptSubmit | HookKind::PostToolUse => State::Working,
        HookKind::PreToolUse => State::Waiting,
        // After Stop a notification is the idle nudge, not a request.
        HookKind::Notification if prev == Some(State::Done) => State::Done,
        HookKind::Notification => State::Waiting,
        HookKind::Stop => State::Done,
        HookKind::Other(_) => return,
    };
    let e = map.entry(ev.session.clone()).or_insert(ClaudeSession {
        state: next,
        since: ev.ts,
        last: ev.ts,
        account: None,
    });
    if e.state != next {
        e.state = next;
        e.since = ev.ts;
    }
    e.last = e.last.max(ev.ts);
    if ev.account.is_some() {
        e.account = ev.account.clone();
    }
}

/// A title the device can draw: first line, ASCII, trimmed to [`TITLE_MAX`].
pub fn clean_title(s: &str) -> String {
    let line = s.lines().find(|l| !l.trim().is_empty()).unwrap_or("").trim();
    let mut out = String::new();
    for c in line.chars() {
        let c = match c {
            '\u{2018}' | '\u{2019}' => '\'',
            '\u{201c}' | '\u{201d}' => '"',
            '\u{2013}' | '\u{2014}' => '-',
            '\t' => ' ',
            c if c.is_ascii() && !c.is_ascii_control() => c,
            _ => continue,
        };
        out.push(c);
    }
    let out = out.trim().to_owned();
    if out.chars().count() > TITLE_MAX {
        let cut: String = out.chars().take(TITLE_MAX - 3).collect();
        format!("{}...", cut.trim_end())
    } else {
        out
    }
}

/// The last directory name of a path (`C:\Dev\BizTrakker` -> `BizTrakker`).
fn folder_name(p: &str) -> String {
    p.trim_end_matches(['\\', '/']).rsplit(['\\', '/']).next().unwrap_or("").to_owned()
}

/// Read up to `n` bytes from the end of a file.
fn read_tail(path: &Path, n: u64) -> Option<String> {
    let mut f = fs::File::open(path).ok()?;
    let len = f.metadata().ok()?.len();
    f.seek(SeekFrom::Start(len.saturating_sub(n))).ok()?;
    let mut buf = Vec::new();
    f.take(n).read_to_end(&mut buf).ok()?;
    Some(String::from_utf8_lossy(&buf).into_owned())
}

fn read_head(path: &Path, n: u64) -> Option<String> {
    let f = fs::File::open(path).ok()?;
    let mut buf = Vec::new();
    f.take(n).read_to_end(&mut buf).ok()?;
    Some(String::from_utf8_lossy(&buf).into_owned())
}

/// The value of the last `"key":"..."` in `s` (JSON string, unescaped).
fn last_string_field(s: &str, key: &str) -> Option<String> {
    let pat = format!("\"{key}\":\"");
    // Parse one JSON string from its opening quote; what follows is ignored.
    let at = s.rfind(&pat)? + pat.len() - 1;
    serde_json::Deserializer::from_str(&s[at..]).into_iter::<String>().next()?.ok()
}

/// A Claude transcript's title: its last `customTitle`, else its folder.
pub fn claude_title(transcript: &Path) -> Option<String> {
    let tail = read_tail(transcript, 256 * 1024)?;
    if let Some(t) = last_string_field(&tail, "customTitle").filter(|t| !t.trim().is_empty()) {
        return Some(clean_title(&t));
    }
    let head = read_head(transcript, 64 * 1024).unwrap_or_default();
    let cwd = last_string_field(&head, "cwd").or_else(|| last_string_field(&tail, "cwd"))?;
    Some(clean_title(&folder_name(&cwd)))
}

/// A tool call's identity: the tool and its exact input.
fn call_key(name: &str, input: &str) -> String {
    format!("{name}\u{0}{input}")
}

/// Completed tool calls in a Claude transcript tail, oldest first:
/// (call, failed). A call is its tool and input; failed is the result's
/// `is_error` (a Bash command that exits non-zero sets it).
pub fn claude_calls(tail: &str) -> Vec<(String, bool)> {
    let mut open: HashMap<String, String> = HashMap::new();
    let mut out = Vec::new();
    for line in tail.lines() {
        let Ok(v) = serde_json::from_str::<serde_json::Value>(line) else { continue };
        let Some(blocks) = v.pointer("/message/content").and_then(|c| c.as_array()) else { continue };
        for b in blocks {
            let id = |k: &str| b.get(k).and_then(|i| i.as_str()).map(str::to_owned);
            match b.get("type").and_then(|t| t.as_str()) {
                Some("tool_use") => {
                    if let Some(i) = id("id") {
                        let name = b.get("name").and_then(|n| n.as_str()).unwrap_or("");
                        let input = b.get("input").map(|x| x.to_string()).unwrap_or_default();
                        open.insert(i, call_key(name, &input));
                    }
                }
                Some("tool_result") => {
                    if let Some(k) = id("tool_use_id").and_then(|i| open.remove(&i)) {
                        out.push((k, b.get("is_error").and_then(|e| e.as_bool()).unwrap_or(false)));
                    }
                }
                _ => {}
            }
        }
    }
    out
}

/// A Codex tool output that failed: a script error, or a non-zero exit code.
fn codex_failed(text: &str) -> bool {
    if text.trim_start().starts_with("Script error:") {
        return true;
    }
    let Some(at) = text.rfind("exit_code") else { return false };
    let rest = text[at + "exit_code".len()..].trim_start_matches(['"', '\'', ':', ' ', '=']);
    let end = rest.char_indices().find(|&(i, c)| !(c.is_ascii_digit() || (i == 0 && c == '-'))).map_or(rest.len(), |(i, _)| i);
    rest[..end].parse::<i64>().is_ok_and(|code| code != 0)
}

/// Completed tool calls in a Codex rollout tail, oldest first: (call, failed).
pub fn codex_calls(tail: &str) -> Vec<(String, bool)> {
    let mut open: HashMap<String, String> = HashMap::new();
    let mut out = Vec::new();
    for line in tail.lines() {
        let Ok(v) = serde_json::from_str::<serde_json::Value>(line) else { continue };
        let Some(p) = v.get("payload") else { continue };
        let field = |k: &str| p.get(k).and_then(|x| x.as_str()).unwrap_or("");
        match field("type") {
            "custom_tool_call" => {
                open.insert(field("call_id").to_owned(), call_key(field("name"), field("input")));
            }
            "function_call" => {
                open.insert(field("call_id").to_owned(), call_key(field("name"), field("arguments")));
            }
            "custom_tool_call_output" | "function_call_output" => {
                let Some(k) = open.remove(field("call_id")) else { continue };
                let text = match p.get("output") {
                    Some(serde_json::Value::String(t)) => t.clone(),
                    Some(serde_json::Value::Array(items)) => items
                        .iter()
                        .filter_map(|i| i.get("text").and_then(|t| t.as_str()))
                        .collect::<Vec<_>>()
                        .join("\n"),
                    _ => String::new(),
                };
                out.push((k, codex_failed(&text)));
            }
            _ => {}
        }
    }
    out
}

/// A Claude transcript tail whose last message is the user's interrupt (Esc
/// sends no `Stop`, so the hooks still say working).
pub fn claude_interrupted(tail: &str) -> bool {
    let mut last = false;
    for line in tail.lines() {
        let Ok(v) = serde_json::from_str::<serde_json::Value>(line) else { continue };
        let kind = v.get("type").and_then(|t| t.as_str()).unwrap_or("");
        if kind != "user" && kind != "assistant" {
            continue;
        }
        let text = match v.pointer("/message/content") {
            Some(serde_json::Value::String(t)) => t.clone(),
            Some(serde_json::Value::Array(b)) => {
                b.iter().filter_map(|x| x.get("text").and_then(|t| t.as_str())).collect::<Vec<_>>().join(" ")
            }
            _ => String::new(),
        };
        last = kind == "user" && text.trim_start().starts_with("[Request interrupted by user");
    }
    last
}

/// A Codex rollout tail whose last turn ended (completed or aborted) though
/// the status still says busy.
pub fn codex_turn_ended(tail: &str) -> bool {
    let mut ended = false;
    for line in tail.lines() {
        if !line.contains("\"event_msg\"") {
            continue;
        }
        let Ok(v) = serde_json::from_str::<serde_json::Value>(line) else { continue };
        match v.pointer("/payload/type").and_then(|t| t.as_str()) {
            Some("task_started") => ended = false,
            Some("task_complete" | "turn_aborted") => ended = true,
            _ => {}
        }
    }
    ended
}

/// The last [`LOOP_REPEATS`] calls are one command, failing each time.
pub fn looping(calls: &[(String, bool)]) -> bool {
    let Some(last) = calls.len().checked_sub(LOOP_REPEATS).map(|i| &calls[i..]) else { return false };
    last.iter().all(|(k, failed)| *failed && *k == last[0].0)
}

/// Codex `agent-status` record.
#[derive(Debug, serde::Deserialize)]
struct CodexStatus {
    status: String,
    #[serde(rename = "sessionId")]
    session_id: String,
    #[serde(default)]
    cwd: String,
    #[serde(rename = "updatedAt")]
    updated_at: String,
    #[serde(rename = "transcriptPath", default)]
    transcript_path: String,
}

/// Codex marks a session `waiting` on a permission request and never clears
/// it when the request is answered: the next status write is the turn's
/// Stop. A transcript line newer than the request means it was answered.
/// Returns when, if so.
pub fn answered_after(transcript_tail: &str, asked_at: i64) -> Option<i64> {
    let ts = last_string_field(transcript_tail, "timestamp")?;
    let at = chrono::DateTime::parse_from_rfc3339(&ts).ok()?.timestamp();
    (at > asked_at + 2).then_some(at)
}

/// Codex thread names by id, from `session_index.jsonl` (the last one wins).
pub fn codex_names(index: &str) -> HashMap<String, String> {
    #[derive(serde::Deserialize)]
    struct Line {
        id: String,
        thread_name: Option<String>,
    }
    let mut out = HashMap::new();
    for line in index.lines() {
        if let Ok(l) = serde_json::from_str::<Line>(line) {
            if let Some(n) = l.thread_name.filter(|n| !n.trim().is_empty()) {
                out.insert(l.id, n);
            }
        }
    }
    out
}

/// One Codex status file as an agent (unfiltered by age).
pub fn codex_agent(json: &str, names: &HashMap<String, String>) -> Option<Agent> {
    let s: CodexStatus = serde_json::from_str(json).ok()?;
    let state = match s.status.as_str() {
        "busy" => State::Working,
        "waiting" => State::Waiting,
        "idle" => State::Done,
        _ => return None,
    };
    let at = chrono::DateTime::parse_from_rfc3339(&s.updated_at).ok()?.timestamp();
    let mut state = state;
    let mut last = at;
    let mut is_looping = false;
    let path = Path::new(s.transcript_path.trim_start_matches(r"\\?\"));
    if state == State::Waiting && !s.transcript_path.is_empty() {
        if let Some(t) = read_tail(path, 16 * 1024).and_then(|tail| answered_after(&tail, at)) {
            state = State::Working;
            last = t;
        }
    }
    let mut traced = false;
    if state == State::Working && !s.transcript_path.is_empty() {
        // Codex rewrites its status only per turn; the transcript grows per call.
        if let Some(m) = fs::metadata(path).and_then(|m| m.modified()).ok() {
            let m = m.duration_since(SystemTime::UNIX_EPOCH).map_or(0, |d| d.as_secs() as i64);
            last = last.max(m);
        }
        if let Some(tail) = read_tail(path, LOOP_TAIL) {
            traced = true;
            if codex_turn_ended(&tail) {
                state = State::Done;
            } else {
                is_looping = looping(&codex_calls(&tail));
            }
        }
    }
    let title = names.get(&s.session_id).map(|n| clean_title(n)).filter(|t| !t.is_empty())
        .unwrap_or_else(|| clean_title(&folder_name(&s.cwd)));
    Some(Agent { tool: Tool::Codex, id: s.session_id, title, state, since: at, last, looping: is_looping, traced })
}

/// Waiting first, then working, then done; newest first within each.
pub fn rank(agents: &mut Vec<Agent>, now: i64) {
    agents.retain(|a| {
        let keep = if a.state == State::Working && !a.traced { UNTRACED_WORKING_FOR } else { a.state.keep_for() };
        now - a.last <= keep
    });
    agents.sort_by(|a, b| a.state.order().cmp(&b.state.order()).then(b.since.cmp(&a.since)));
    agents.truncate(MAX_ROWS);
}

/// The list's id (`g`): the device sends it back with a tapped row, so a
/// tap on a list that has since changed is ignored. Stable across restarts.
pub fn list_id(agents: &[Agent]) -> u16 {
    let mut h: u32 = 0x811c_9dc5;
    for a in agents {
        for b in a.tool.code().bytes().chain(a.id.bytes()).chain([0]) {
            h = (h ^ u32::from(b)).wrapping_mul(0x0100_0193);
        }
    }
    (h % 10_000) as u16
}

/// The process a Claude Code session runs in, from Claude Code's own
/// `<config>/sessions/<pid>.json` files (`pid`, `sessionId`). The newest
/// file wins when a session was resumed in another process.
pub fn claude_pid(sessions_dir: &Path, session: &str) -> Option<u32> {
    fs::read_dir(sessions_dir)
        .ok()?
        .flatten()
        .filter(|d| d.path().extension().is_some_and(|e| e == "json"))
        .filter_map(|d| {
            let at = d.metadata().and_then(|m| m.modified()).ok()?;
            let v: serde_json::Value = serde_json::from_str(&fs::read_to_string(d.path()).ok()?).ok()?;
            (v.get("sessionId")?.as_str()? == session).then_some(())?;
            Some((at, u32::try_from(v.get("pid")?.as_u64()?).ok()?))
        })
        .max()
        .map(|(_, pid)| pid)
}

/// The app that started a Codex session: the `originator` in the first line
/// (`session_meta`) of its transcript, e.g. "T3 Code", "Codex Desktop",
/// "codex-tui". None while the session has no transcript yet.
pub fn codex_originator(status_json: &str) -> Option<String> {
    let s: CodexStatus = serde_json::from_str(status_json).ok()?;
    let path = s.transcript_path.trim_start_matches(r"\\?\");
    if path.is_empty() {
        return None;
    }
    let mut first = String::new();
    std::io::BufRead::read_line(&mut std::io::BufReader::new(fs::File::open(path).ok()?), &mut first).ok()?;
    let v: serde_json::Value = serde_json::from_str(&first).ok()?;
    Some(v.get("payload")?.get("originator")?.as_str()?.to_owned())
}

/// A working row's stuck signal: [`LOOPING`], or its quiet minutes from
/// [`QUIET_FROM_MIN`]; none otherwise.
pub fn quiet_signal(a: &Agent, now: i64) -> Option<i64> {
    if a.state != State::Working || !a.traced {
        return None;
    }
    if a.looping {
        return Some(LOOPING);
    }
    let quiet = (now - a.last).max(0) / 60;
    (quiet >= QUIET_FROM_MIN).then_some(quiet.min(LOOPING - 1))
}

/// The `ag` write. `chime`: a session newly waits or finishes.
pub fn to_json(agents: &[Agent], now: i64, chime: bool, jump: bool) -> String {
    let rows: Vec<serde_json::Value> = agents
        .iter()
        .map(|a| {
            let mut row = serde_json::json!([a.tool.code(), a.state.code(), ((now - a.since).max(0) / 60), a.title]);
            if let (Some(q), Some(r)) = (quiet_signal(a, now), row.as_array_mut()) {
                r.push(q.into());
            }
            row
        })
        .collect();
    let mut v = serde_json::json!({ "ag": rows, "g": list_id(agents) });
    if chime {
        v["c"] = 1.into();
    }
    if jump {
        v["j"] = 1.into();
    }
    v.to_string()
}

/// What changed since the last look: a session newly waiting (`jump`) and
/// whether to chime. Claude's own waits already chime through the alert.
pub fn changes(prev: &HashMap<(Tool, String), State>, now: &[Agent]) -> (bool, bool) {
    let mut chime = false;
    let mut jump = false;
    for a in now {
        let was = prev.get(&(a.tool, a.id.clone())).copied();
        if was == Some(a.state) {
            continue;
        }
        match a.state {
            State::Waiting => {
                jump = true;
                chime |= a.tool == Tool::Codex;
            }
            State::Done if was.is_some() => chime = true,
            _ => {}
        }
    }
    (chime, jump)
}

/// What a working Claude session's transcript tail says.
#[derive(Debug, Clone, Copy, Default)]
struct Tail {
    looping: bool,
    interrupted: bool,
    traced: bool,
}

/// Follows both sources; [`Tracker::poll`] returns the ranked sessions.
pub struct Tracker {
    tail: EventTail,
    claude: HashMap<String, ClaudeSession>,
    titles: HashMap<String, (String, Option<SystemTime>)>,
    loops: HashMap<String, (Tail, Option<SystemTime>)>,
    codex_home: Option<PathBuf>,
    codex_names: HashMap<String, String>,
    codex_names_at: Option<SystemTime>,
    home: PathBuf,
    prev: Option<HashMap<(Tool, String), State>>,
}

impl Tracker {
    /// Follow `events_log` from now, seeded with its recent history.
    pub fn new(events_log: &Path, home: &Path) -> Self {
        let (tail, seed) = EventTail::open(events_log);
        let mut claude = HashMap::new();
        for ev in &seed {
            apply_event(&mut claude, ev);
        }
        let codex_home = std::env::var_os("CODEX_HOME").map(PathBuf::from).or_else(|| Some(home.join(".codex")));
        Tracker {
            tail,
            claude,
            titles: HashMap::new(),
            loops: HashMap::new(),
            codex_home,
            codex_names: HashMap::new(),
            codex_names_at: None,
            home: home.to_path_buf(),
            prev: None,
        }
    }

    fn claude_transcript(&self, id: &str, account: Option<&Path>) -> Option<PathBuf> {
        let config = account.map(Path::to_path_buf).unwrap_or_else(|| self.home.join(".claude"));
        let file = format!("{id}.jsonl");
        fs::read_dir(config.join("projects"))
            .ok()
            .into_iter()
            .flatten()
            .flatten()
            .map(|d| d.path().join(&file))
            .find(|p| p.is_file())
    }

    /// A working Claude session's transcript check, redone when it changes.
    fn claude_tail(&mut self, id: &str, account: Option<&Path>) -> Tail {
        let Some(path) = self.claude_transcript(id, account) else { return Tail::default() };
        let mtime = fs::metadata(&path).and_then(|m| m.modified()).ok();
        if let Some((t, at)) = self.loops.get(id) {
            if *at == mtime {
                return *t;
            }
        }
        let t = read_tail(&path, LOOP_TAIL).map_or(Tail::default(), |tail| Tail {
            looping: looping(&claude_calls(&tail)),
            interrupted: claude_interrupted(&tail),
            traced: true,
        });
        self.loops.insert(id.to_owned(), (t, mtime));
        t
    }

    fn claude_title(&mut self, id: &str, account: Option<&Path>) -> String {
        let Some(path) = self.claude_transcript(id, account) else { return "Claude session".into() };
        let mtime = fs::metadata(&path).and_then(|m| m.modified()).ok();
        if let Some((t, at)) = self.titles.get(id) {
            if *at == mtime {
                return t.clone();
            }
        }
        let t = claude_title(&path).filter(|t| !t.is_empty()).unwrap_or_else(|| "Claude session".into());
        self.titles.insert(id.to_owned(), (t.clone(), mtime));
        t
    }

    fn codex(&mut self) -> Vec<Agent> {
        let Some(home) = self.codex_home.clone() else { return Vec::new() };
        let index = home.join("session_index.jsonl");
        let at = fs::metadata(&index).and_then(|m| m.modified()).ok();
        if at != self.codex_names_at {
            self.codex_names = fs::read_to_string(&index).map(|s| codex_names(&s)).unwrap_or_default();
            self.codex_names_at = at;
        }
        let cutoff = SystemTime::now() - std::time::Duration::from_secs(WAITING_FOR as u64);
        fs::read_dir(home.join("agent-status"))
            .ok()
            .into_iter()
            .flatten()
            .flatten()
            .filter(|d| d.metadata().and_then(|m| m.modified()).is_ok_and(|t| t >= cutoff))
            .filter_map(|d| fs::read_to_string(d.path()).ok())
            .filter_map(|s| codex_agent(&s, &self.codex_names))
            .collect()
    }

    /// The process a Claude session runs in (its account's `sessions/`).
    pub fn claude_pid(&self, id: &str) -> Option<u32> {
        let config = self.claude.get(id).and_then(|s| s.account.clone()).unwrap_or_else(|| self.home.join(".claude"));
        claude_pid(&config.join("sessions"), id)
    }

    /// The app that started a Codex session (see [`codex_originator`]).
    pub fn codex_originator(&self, id: &str) -> Option<String> {
        let file = self.codex_home.as_ref()?.join("agent-status").join(format!("{id}.json"));
        codex_originator(&fs::read_to_string(file).ok()?)
    }

    /// The sessions to show, plus (chime, jump) for this look.
    pub fn poll(&mut self, now: i64) -> (Vec<Agent>, bool, bool) {
        for ev in self.tail.poll() {
            apply_event(&mut self.claude, &ev);
        }
        self.claude.retain(|_, s| now - s.last <= WAITING_FOR);
        let live: Vec<(String, ClaudeSession)> = self
            .claude
            .iter()
            .filter(|(_, s)| now - s.last <= s.state.keep_for())
            .map(|(k, s)| (k.clone(), s.clone()))
            .collect();
        self.loops.retain(|id, _| live.iter().any(|(k, s)| k == id && s.state == State::Working));
        let mut agents: Vec<Agent> = live
            .into_iter()
            .map(|(id, s)| {
                let tail = if s.state == State::Working { self.claude_tail(&id, s.account.as_deref()) } else { Tail::default() };
                // An interrupted turn is over; the next prompt says working again.
                let (state, since) = if tail.interrupted { (State::Done, s.last) } else { (s.state, s.since) };
                Agent {
                    tool: Tool::Claude,
                    title: self.claude_title(&id, s.account.as_deref()),
                    id,
                    state,
                    since,
                    last: s.last,
                    looping: tail.looping && !tail.interrupted,
                    traced: tail.traced,
                }
            })
            .collect();
        agents.extend(self.codex());
        rank(&mut agents, now);
        let (chime, jump) = match &self.prev {
            Some(prev) => changes(prev, &agents),
            None => (false, false),
        };
        let seen: HashSet<_> = agents.iter().map(|a| (a.tool, a.id.clone())).collect();
        let mut prev = self.prev.take().unwrap_or_default();
        prev.retain(|k, _| seen.contains(k));
        for a in &agents {
            prev.insert((a.tool, a.id.clone()), a.state);
        }
        self.prev = Some(prev);
        (agents, chime, jump)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::events::parse_line;

    fn feed(lines: &[&str]) -> HashMap<String, ClaudeSession> {
        let mut m = HashMap::new();
        for l in lines {
            apply_event(&mut m, &parse_line(l).unwrap());
        }
        m
    }

    #[test]
    fn claude_states_follow_the_hooks() {
        let m = feed(&["100 UserPromptSubmit a", "110 PostToolUse a", "120 Notification a"]);
        assert_eq!(m["a"].state, State::Waiting);
        assert_eq!(m["a"].since, 120);
        let m = feed(&["100 UserPromptSubmit a", "150 PostToolUse a"]);
        assert_eq!((m["a"].state, m["a"].since, m["a"].last), (State::Working, 100, 150));
        // The idle nudge after Stop keeps it done.
        let m = feed(&["100 UserPromptSubmit a", "200 Stop a", "260 Notification a"]);
        assert_eq!((m["a"].state, m["a"].since), (State::Done, 200));
        let m = feed(&["100 PreToolUse b", "130 PostToolUse b"]);
        assert_eq!(m["b"].state, State::Working);
    }

    #[test]
    fn titles_are_ascii_and_short() {
        assert_eq!(clean_title("Fix \u{201c}login\u{201d} \u{2014} now"), "Fix \"login\" - now");
        assert_eq!(clean_title("\n  Act as the implementation sub-agent for this task.\nmore"), "Act as the implementation s...");
        assert_eq!(clean_title("Clawdmeter: Claude + Codex"), "Clawdmeter: Claude + Codex");
    }

    #[test]
    fn last_field_unescapes() {
        let s = r#"{"customTitle":"old"} {"customTitle":"New \"one\""}"#;
        assert_eq!(last_string_field(s, "customTitle").as_deref(), Some("New \"one\""));
        assert_eq!(folder_name("C:\\Dev\\BizTrakker\\"), "BizTrakker");
    }

    #[test]
    fn codex_status_reads() {
        let names = codex_names("{\"id\":\"x\",\"thread_name\":\"Scan commits\",\"updated_at\":\"t\"}\n");
        let a = codex_agent(r#"{"status":"waiting","sessionId":"x","cwd":"C:\\Dev\\B","event":"PermissionRequest","updatedAt":"2026-11-30T13:13:26.7-06:00"}"#, &names).unwrap();
        assert_eq!((a.state, a.title.as_str()), (State::Waiting, "Scan commits"));
        let b = codex_agent(r#"{"status":"busy","sessionId":"y","cwd":"C:\\Dev\\B","updatedAt":"2026-11-30T13:13:26Z"}"#, &names).unwrap();
        assert_eq!((b.state, b.title.as_str()), (State::Working, "B"));
    }

    #[test]
    fn answered_permission_is_not_waiting() {
        let asked = chrono::DateTime::parse_from_rfc3339("2026-11-30T14:29:03-06:00").unwrap().timestamp();
        let later = "{\"timestamp\":\"2026-11-30T20:28:00Z\"}\n{\"timestamp\":\"2026-11-30T20:29:40.074Z\",\"type\":\"x\"}";
        assert_eq!(answered_after(later, asked), Some(asked + 37));
        let quiet = "{\"timestamp\":\"2026-11-30T20:29:03.5Z\"}";
        assert_eq!(answered_after(quiet, asked), None);
        assert_eq!(answered_after("", asked), None);
    }

    fn ag(tool: Tool, id: &str, state: State, since: i64) -> Agent {
        Agent { tool, id: id.into(), title: id.into(), state, since, last: since, looping: false, traced: true }
    }

    #[test]
    fn claude_loop_is_one_command_failing() {
        let use_ = |id: &str, cmd: &str| format!(r#"{{"type":"assistant","message":{{"content":[{{"type":"tool_use","id":"{id}","name":"Bash","input":{{"command":"{cmd}"}}}}]}}}}"#);
        let res = |id: &str, err: bool| format!(r#"{{"type":"user","message":{{"content":[{{"type":"tool_result","tool_use_id":"{id}","is_error":{err},"content":"x"}}]}}}}"#);
        let mut t = vec!["partial line from the cut".to_owned(), use_("a", "ls"), res("a", false)];
        for i in 0..3 {
            t.push(use_(&format!("b{i}"), "cargo build"));
            t.push(res(&format!("b{i}"), true));
        }
        let calls = claude_calls(&t.join("\n"));
        assert_eq!(calls.len(), 4);
        assert!(looping(&calls));
        // A different command breaks it; so does a success.
        t.push(use_("c", "cargo test"));
        t.push(res("c", true));
        assert!(!looping(&claude_calls(&t.join("\n"))));
        let ok = [use_("d", "x"), res("d", true), use_("e", "x"), res("e", false), use_("f", "x"), res("f", true)];
        assert!(!looping(&claude_calls(&ok.join("\n"))));
        assert!(!looping(&[]));
    }

    #[test]
    fn interrupts_and_ended_turns_are_not_working() {
        let user = |t: &str| format!(r#"{{"type":"user","message":{{"role":"user","content":[{{"type":"text","text":"{t}"}}]}}}}"#);
        let asst = r#"{"type":"assistant","message":{"content":[{"type":"text","text":"ok"}]}}"#;
        let meta = r#"{"type":"last-prompt"}"#;
        assert!(claude_interrupted(&[asst.to_owned(), user("[Request interrupted by user]"), meta.to_owned()].join("\n")));
        assert!(!claude_interrupted(&[user("[Request interrupted by user]"), user("go on")].join("\n")));
        assert!(!claude_interrupted(&[user("fix it"), asst.to_owned()].join("\n")));
        let ev = |t: &str| format!(r#"{{"type":"event_msg","payload":{{"type":"{t}"}}}}"#);
        assert!(codex_turn_ended(&[ev("task_started"), ev("turn_aborted"), ev("item_completed")].join("\n")));
        assert!(!codex_turn_ended(&[ev("task_complete"), ev("task_started"), ev("token_count")].join("\n")));
    }

    #[test]
    fn codex_loop_reads_exit_codes() {
        assert!(codex_failed("{\"exit_code\": 1, \"out\": \"\"}"));
        assert!(codex_failed("Script error: boom"));
        assert!(codex_failed("exit_code=-1"));
        assert!(!codex_failed("{\"exit_code\":0}"));
        assert!(!codex_failed("no marker"));
        let call = |id: &str| format!(r#"{{"type":"response_item","payload":{{"type":"custom_tool_call","call_id":"{id}","name":"exec","input":"npm test"}}}}"#);
        let out = |id: &str, code: i32| format!(r#"{{"type":"response_item","payload":{{"type":"custom_tool_call_output","call_id":"{id}","output":[{{"type":"input_text","text":"exit_code: {code}"}}]}}}}"#);
        let t: Vec<String> = (0..3).flat_map(|i| [call(&i.to_string()), out(&i.to_string(), 2)]).collect();
        assert!(looping(&codex_calls(&t.join("\n"))));
        let t: Vec<String> = (0..3).flat_map(|i| [call(&i.to_string()), out(&i.to_string(), i)]).collect();
        assert!(!looping(&codex_calls(&t.join("\n"))));
    }

    #[test]
    fn rows_carry_the_stuck_signal() {
        let now = 100_000;
        let mut quiet = ag(Tool::Claude, "q", State::Working, now - 3600);
        quiet.last = now - 25 * 60;
        let fresh = ag(Tool::Claude, "f", State::Working, now - 3600);
        let mut lp = ag(Tool::Codex, "l", State::Working, now - 60);
        lp.looping = true;
        let mut waiting = ag(Tool::Claude, "w", State::Waiting, now - 3600);
        waiting.looping = true;
        assert_eq!(quiet_signal(&quiet, now), Some(25));
        assert_eq!(quiet_signal(&fresh, now), Some(60));
        assert_eq!(quiet_signal(&lp, now), Some(LOOPING));
        assert_eq!(quiet_signal(&waiting, now), None);
        let mut recent = fresh.clone();
        recent.last = now - 5 * 60;
        assert_eq!(quiet_signal(&recent, now), None);
        let mut untraced = quiet.clone();
        untraced.traced = false;
        assert_eq!(quiet_signal(&untraced, now), None);
        // An untraced working row drops at the old 30 minutes.
        let mut v = vec![untraced.clone(), quiet.clone()];
        v[0].last = now - UNTRACED_WORKING_FOR - 1;
        rank(&mut v, now);
        assert_eq!(v.len(), 1);
        let j = to_json(&[quiet, lp, recent], now, false, false);
        assert!(j.contains(r#"["cl","r",60,"q",25]"#), "{j}");
        assert!(j.contains(r#"["cx","r",1,"l",255]"#), "{j}");
        assert!(j.contains(r#"["cl","r",60,"f"]"#), "{j}");
    }

    #[test]
    fn rank_orders_and_drops_stale() {
        let now = 10_000;
        let mut v = vec![
            ag(Tool::Claude, "done", State::Done, now - 60),
            ag(Tool::Codex, "work", State::Working, now - 30),
            ag(Tool::Claude, "wait", State::Waiting, now - 600),
            ag(Tool::Claude, "old", State::Done, now - DONE_FOR - 1),
        ];
        rank(&mut v, now);
        let ids: Vec<_> = v.iter().map(|a| a.id.as_str()).collect();
        assert_eq!(ids, ["wait", "work", "done"]);
        let j = to_json(&v, now, true, false);
        let g = list_id(&v);
        assert_eq!(j, format!(r#"{{"ag":[["cl","w",10,"wait"],["cx","r",0,"work"],["cl","d",1,"done"]],"g":{g},"c":1}}"#));
        assert!(j.len() < 500);
    }

    #[test]
    fn changes_chime_and_jump() {
        let mut prev = HashMap::new();
        prev.insert((Tool::Codex, "a".to_string()), State::Working);
        prev.insert((Tool::Claude, "b".to_string()), State::Working);
        let now = vec![ag(Tool::Codex, "a", State::Waiting, 0), ag(Tool::Claude, "b", State::Working, 0)];
        assert_eq!(changes(&prev, &now), (true, true));
        let now = vec![ag(Tool::Claude, "b", State::Waiting, 0)];
        assert_eq!(changes(&prev, &now), (false, true));
        let now = vec![ag(Tool::Claude, "b", State::Done, 0)];
        assert_eq!(changes(&prev, &now), (true, false));
        // A session first seen already done doesn't chime.
        let now = vec![ag(Tool::Claude, "new", State::Done, 0)];
        assert_eq!(changes(&prev, &now), (false, false));
    }

    #[test]
    fn list_id_follows_the_rows() {
        let a = |id: &str| Agent { tool: Tool::Claude, id: id.into(), title: String::new(), state: State::Working, since: 0, last: 0, looping: false, traced: true };
        assert_eq!(list_id(&[a("x"), a("y")]), list_id(&[a("x"), a("y")]));
        assert_ne!(list_id(&[a("x"), a("y")]), list_id(&[a("y"), a("x")]));
        assert!(list_id(&[a("x")]) < 10_000);
    }

    #[test]
    fn claude_pid_reads_the_sessions_files() {
        let dir = std::env::temp_dir().join(format!("clawdmeter-pid-{}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        fs::write(dir.join("41.json"), r#"{"pid":41,"sessionId":"aa","cwd":"x"}"#).unwrap();
        fs::write(dir.join("42.json"), r#"{"pid":42,"sessionId":"bb"}"#).unwrap();
        fs::write(dir.join("42.key"), "not json").unwrap();
        assert_eq!(claude_pid(&dir, "aa"), Some(41));
        assert_eq!(claude_pid(&dir, "bb"), Some(42));
        assert_eq!(claude_pid(&dir, "cc"), None);
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn codex_originator_reads_the_transcript() {
        let dir = std::env::temp_dir().join(format!("clawdmeter-orig-{}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        let t = dir.join("rollout.jsonl");
        fs::write(&t, "{\"type\":\"session_meta\",\"payload\":{\"id\":\"x\",\"originator\":\"T3 Code\",\"source\":\"vscode\"}}\n{}\n").unwrap();
        let status = serde_json::json!({"status":"busy","sessionId":"x","cwd":"C:\\a","transcriptPath":t,"updatedAt":"2026-12-01T10:00:00-06:00"});
        assert_eq!(codex_originator(&status.to_string()).as_deref(), Some("T3 Code"));
        let none = serde_json::json!({"status":"busy","sessionId":"x","cwd":"C:\\a","transcriptPath":"","updatedAt":"2026-12-01T10:00:00-06:00"});
        assert_eq!(codex_originator(&none.to_string()), None);
        let _ = fs::remove_dir_all(&dir);
    }
}
