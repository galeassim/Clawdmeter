//! All providers at once: the limits T3 Code caches for Claude, Codex and
//! Antigravity (Gemini), for the device's "All providers" screen.
//!
//! T3 Code writes `~/.t3/caches/{claudeAgent,codex,antigravity}.json` while it
//! runs, each with a `usageLimits` object: `checkedAt`, `windows[]` (`id`,
//! `label`, `kind` "session" / "weekly", `usedPercent`, `resetsAt`) and
//! `resetCredits` (`availableCount`, `nextExpiresAt`). Reading them needs no
//! sign-in and no network. Nothing else in those files is read or logged.
//!
//! The device gets one extra write, separate from the main payload so the
//! main payload's size and keys stay as they are:
//! `{"mp":[{"p":"cl","w":1,"wr":8292,"wf":0,"rc":5,"rn":"Dec 10","a":3},...]}`.

use std::path::{Path, PathBuf};

use chrono::{DateTime, Datelike, Local, TimeZone, Utc};
use serde::Serialize;
use serde_json::Value;

use crate::payload::minutes_left;
use crate::usage::{Provider, UsageReading, Window};

/// A source older than this (s) is stale: the device dims its row, and a
/// fresher reading of Clawdmeter's own is used instead when there is one.
pub const STALE_SECS: i64 = 15 * 60;

/// The providers on the screen, in order.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Source {
    /// Claude Code (`claudeAgent.json`).
    Claude,
    /// OpenAI Codex (`codex.json`).
    Codex,
    /// Google Antigravity / Gemini (`antigravity.json`).
    Gemini,
}

impl Source {
    /// Every provider, in screen order.
    pub const ALL: [Source; 3] = [Source::Claude, Source::Codex, Source::Gemini];

    /// The cache file's name.
    pub fn file_name(self) -> &'static str {
        match self {
            Source::Claude => "claudeAgent.json",
            Source::Codex => "codex.json",
            Source::Gemini => "antigravity.json",
        }
    }

    /// The `p` code the firmware knows.
    pub fn code(self) -> &'static str {
        match self {
            Source::Claude => "cl",
            Source::Codex => "cx",
            Source::Gemini => "gm",
        }
    }

    /// Clawdmeter's own provider, when it polls this one too.
    pub fn provider(self) -> Option<Provider> {
        match self {
            Source::Claude => Some(Provider::Claude),
            Source::Codex => Some(Provider::Codex),
            Source::Gemini => None,
        }
    }
}

/// One provider's limits.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Limits {
    /// The 5-hour window, when the provider has one.
    pub session: Option<Window>,
    /// The weekly window (all models).
    pub week: Option<Window>,
    /// Claude's Fable weekly window.
    pub fable: Option<Window>,
    /// Reset credits held, when known.
    pub resets_held: Option<u32>,
    /// When the soonest held reset credit expires.
    pub resets_next: Option<DateTime<Utc>>,
    /// When the numbers were read.
    pub checked_at: DateTime<Utc>,
}

/// `~/.t3/caches`.
pub fn default_dir() -> Option<PathBuf> {
    dirs::home_dir().map(|h| h.join(".t3").join("caches"))
}

fn time(v: &Value) -> Option<DateTime<Utc>> {
    v.as_str().and_then(|s| DateTime::parse_from_rfc3339(s).ok()).map(|t| t.with_timezone(&Utc))
}

fn window(v: &Value) -> Option<Window> {
    let pct = v.get("usedPercent")?.as_f64()?;
    Some(Window { pct: pct.max(0.0).round() as u32, resets_at: v.get("resetsAt").and_then(time) })
}

/// Parse one cache file's text. `None` when it has no usable limits (T3's
/// `unavailable`, an odd shape or no windows).
pub fn parse(text: &str) -> Option<Limits> {
    let root: Value = serde_json::from_str(text).ok()?;
    let ul = root.get("usageLimits")?;
    let checked_at = ul.get("checkedAt").and_then(time)?;
    let windows = ul.get("windows")?.as_array()?;
    let is = |w: &Value, key: &str, needle: &str| {
        w.get(key).and_then(Value::as_str).is_some_and(|s| s.to_ascii_lowercase().contains(needle))
    };
    let fable_like = |w: &Value| is(w, "id", "fable") || is(w, "label", "fable");
    // Of a kind: Gemini's own buckets before the third-party ones, never Fable.
    let pick = |kind: &str| {
        let of_kind: Vec<&Value> =
            windows.iter().filter(|w| w.get("kind").and_then(Value::as_str) == Some(kind) && !fable_like(w)).collect();
        of_kind.iter().find(|w| is(w, "id", "gemini")).or(of_kind.first()).and_then(|w| window(w))
    };
    let session = pick("session");
    let week = pick("weekly");
    let fable = windows.iter().find(|w| fable_like(w)).and_then(window);
    if session.is_none() && week.is_none() {
        return None;
    }
    let rc = ul.get("resetCredits");
    Some(Limits {
        session,
        week,
        fable,
        resets_held: rc.and_then(|r| r.get("availableCount")).and_then(Value::as_u64).map(|n| n.min(999) as u32),
        resets_next: rc.and_then(|r| r.get("nextExpiresAt")).and_then(time),
        checked_at,
    })
}

/// Read one provider's cache file from `dir`.
pub fn read(dir: &Path, source: Source) -> Option<Limits> {
    parse(&std::fs::read_to_string(dir.join(source.file_name())).ok()?)
}

/// Clawdmeter's own reading as [`Limits`].
pub fn from_reading(r: &UsageReading, read_at: i64, now: DateTime<Utc>) -> Limits {
    let resets = r.resets.as_ref().map(|c| c.at(now));
    Limits {
        session: r.session.clone(),
        week: r.week.clone(),
        fable: r.fable().filter(|_| r.provider == Provider::Claude).cloned(),
        resets_held: resets.as_ref().map(|c| c.held),
        resets_next: resets.as_ref().and_then(|c| c.next_expiry()),
        checked_at: Utc.timestamp_opt(read_at, 0).single().unwrap_or(now),
    }
}

/// T3's numbers while fresh; otherwise whichever of the two is newer.
pub fn choose(t3: Option<Limits>, own: Option<Limits>, now: DateTime<Utc>) -> Option<Limits> {
    match (t3, own) {
        (Some(t), _) if (now - t.checked_at).num_seconds() <= STALE_SECS => Some(t),
        (Some(t), Some(o)) => Some(if o.checked_at > t.checked_at { o } else { t }),
        (t, o) => t.or(o),
    }
}

/// One row of the `mp` write.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct Row {
    /// Provider: "cl", "cx" or "gm".
    pub p: &'static str,
    /// 5-hour % used; absent when the provider has no 5-hour window.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub s: Option<u32>,
    /// Minutes to the 5-hour reset, -1 unknown.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub sr: Option<i64>,
    /// Weekly % used.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub w: Option<u32>,
    /// Minutes to the weekly reset, -1 unknown.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub wr: Option<i64>,
    /// Fable weekly % used (Claude only).
    #[serde(skip_serializing_if = "Option::is_none")]
    pub wf: Option<u32>,
    /// Reset credits held.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub rc: Option<u32>,
    /// The soonest held credit's expiry, host-local ("Dec 1").
    #[serde(skip_serializing_if = "Option::is_none")]
    pub rn: Option<String>,
    /// Age of the numbers in whole minutes.
    pub a: i64,
    /// The burn-rate forecast for the box ("Week out Thu 3 PM").
    #[serde(skip_serializing_if = "Option::is_none")]
    pub fo: Option<String>,
    /// 1: the forecast runs out before the reset.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub fx: Option<u8>,
}

/// The `mp` write.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct Multi {
    /// One row per provider with numbers, in screen order.
    pub mp: Vec<Row>,
    /// Clawd's pointer to the provider with headroom.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub hd: Option<String>,
}

impl Multi {
    /// Compact JSON.
    pub fn to_json(&self) -> String {
        serde_json::to_string(self).expect("multi payload serializes")
    }
}

/// One provider's row, dates in `tz`.
pub fn row_in<Tz: TimeZone>(source: Source, l: &Limits, now: DateTime<Utc>, tz: &Tz) -> Row
where
    Tz::Offset: std::fmt::Display,
{
    let mins = |w: &Window| w.resets_at.map_or(-1, |t| minutes_left((t - now).num_seconds()));
    Row {
        p: source.code(),
        s: l.session.as_ref().map(|w| w.pct),
        sr: l.session.as_ref().map(mins),
        w: l.week.as_ref().map(|w| w.pct),
        wr: l.week.as_ref().map(mins),
        wf: l.fable.as_ref().map(|w| w.pct),
        rc: l.resets_held,
        rn: l.resets_next.filter(|_| l.resets_held.is_some_and(|n| n > 0)).map(|t| {
            let d = t.with_timezone(tz);
            format!("{} {}", d.format("%b"), d.day())
        }),
        a: ((now - l.checked_at).num_seconds().max(0)) / 60,
        fo: None,
        fx: None,
    }
}

/// The `mp` write for `limits` (screen order), `None` when nothing is known.
pub fn multi(limits: &[(Source, Option<Limits>)], now: DateTime<Utc>) -> Option<Multi> {
    let mp: Vec<Row> = limits.iter().filter_map(|(s, l)| l.as_ref().map(|l| row_in(*s, l, now, &Local))).collect();
    (!mp.is_empty()).then_some(Multi { mp, hd: None })
}

#[cfg(test)]
mod tests {
    use super::*;

    fn at(s: &str) -> DateTime<Utc> {
        DateTime::parse_from_rfc3339(s).unwrap().with_timezone(&Utc)
    }

    const CLAUDE: &str = r#"{"usageLimits":{"checkedAt":"2026-11-30T15:40:00Z","windows":[
        {"id":"seven_day","label":"Weekly","kind":"weekly","usedPercent":1.4,"resetsAt":"2026-12-06T06:00:00Z","windowDurationMins":10080},
        {"id":"seven_day_fable","label":"Weekly · Fable","kind":"weekly","usedPercent":0,"resetsAt":"2026-12-06T06:00:00Z"}],
        "resetCredits":{"availableCount":5,"nextExpiresAt":"2026-12-10T22:00:00Z","nextCreditId":"x","options":[]}},
        "continuation":{"groupKey":"secret"}}"#;

    const GEMINI: &str = r#"{"usageLimits":{"checkedAt":"2026-11-30T15:40:00Z","windows":[
        {"id":"3p-5h","label":"Third-party 5h","kind":"session","usedPercent":40},
        {"id":"gemini-5h","label":"Gemini 5h","kind":"session","usedPercent":12.6,"resetsAt":"2026-11-30T18:00:00Z"},
        {"id":"3p-weekly","label":"Third-party weekly","kind":"weekly","usedPercent":50},
        {"id":"gemini-weekly","label":"Gemini weekly","kind":"weekly","usedPercent":3}]}}"#;

    #[test]
    fn claude_cache() {
        let l = parse(CLAUDE).unwrap();
        assert_eq!(l.week.as_ref().unwrap().pct, 1);
        assert_eq!(l.fable.as_ref().unwrap().pct, 0);
        assert!(l.session.is_none());
        assert_eq!(l.resets_held, Some(5));
        let r = row_in(Source::Claude, &l, at("2026-11-30T15:43:10Z"), &Utc);
        assert_eq!(r.a, 3);
        assert_eq!(r.rn.as_deref(), Some("Dec 10"));
        assert_eq!(r.wr, Some(minutes_left((at("2026-12-06T06:00:00Z") - at("2026-11-30T15:43:10Z")).num_seconds())));
        assert!(r.s.is_none() && r.sr.is_none());
    }

    #[test]
    fn gemini_prefers_its_own_buckets() {
        let l = parse(GEMINI).unwrap();
        assert_eq!(l.session.as_ref().unwrap().pct, 13);
        assert_eq!(l.week.as_ref().unwrap().pct, 3);
        let r = row_in(Source::Gemini, &l, at("2026-11-30T15:40:00Z"), &Utc);
        assert_eq!(r.sr, Some(140));
        assert_eq!(r.wr, Some(-1));
        assert!(r.rc.is_none() && r.wf.is_none());
    }

    #[test]
    fn unavailable_is_none() {
        assert!(parse(
            r#"{"usageLimits":{"checkedAt":"2026-11-30T15:40:00Z","windows":[],"unavailable":{"reason":"x"}}}"#
        )
        .is_none());
        assert!(parse("not json").is_none());
    }

    #[test]
    fn stale_t3_loses_to_newer_own_reading() {
        let now = at("2026-11-30T15:50:00Z");
        let t3 = parse(CLAUDE).unwrap();
        let own = Limits { checked_at: at("2026-11-30T15:59:00Z"), ..t3.clone() };
        assert_eq!(choose(Some(t3.clone()), Some(own.clone()), now), Some(t3.clone()));
        let later = at("2026-11-30T16:30:00Z");
        assert_eq!(choose(Some(t3.clone()), Some(own.clone()), later), Some(own));
        assert_eq!(choose(Some(t3.clone()), None, later), Some(t3));
    }

    #[test]
    fn json_is_small() {
        let now = at("2026-11-30T15:40:00Z");
        let l = parse(CLAUDE).unwrap();
        let g = parse(GEMINI).unwrap();
        let m = multi(&[(Source::Claude, Some(l.clone())), (Source::Codex, Some(l)), (Source::Gemini, Some(g))], now)
            .unwrap();
        let j = m.to_json();
        assert!(j.starts_with(r#"{"mp":[{"p":"cl","w":1,"#), "{j}");
        assert!(j.len() < 300, "{} bytes", j.len());
        assert!(!j.contains("secret"));
    }
}
