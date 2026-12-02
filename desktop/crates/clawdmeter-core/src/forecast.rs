//! Burn-rate forecast: when each provider's limit runs out at the current
//! pace, from the readings the app already gets (the `mp` limits).
//!
//! * One series per provider and window (5-hour, weekly) of (read at, % used).
//! * The pace is the rise over a recent stretch: the last hour for the
//!   5-hour window, the last 6 hours for the weekly one.
//! * Nothing is said until there are [`MIN_SAMPLES`] readings spanning at
//!   least 20 minutes (5-hour) or 2 hours (weekly).
//! * A new window (the % drops, or the reset time moves) starts the series over.
//! * The history is saved, so a restart keeps it.

use std::collections::{BTreeMap, VecDeque};
use std::path::Path;

use chrono::{TimeZone, Utc};
use serde::{Deserialize, Serialize};

use crate::t3cache::{Limits, Source};

/// Readings needed before a forecast is shown.
pub const MIN_SAMPLES: usize = 4;
/// A provider "has room" with at least this much left in every window.
pub const ROOM_LEFT_PCT: u32 = 30;

/// A limit window.
#[derive(Debug, Clone, Copy, PartialEq, Eq, PartialOrd, Ord, Serialize, Deserialize)]
pub enum Win {
    /// The 5-hour window.
    Session,
    /// The weekly window.
    Week,
}

impl Win {
    fn span_min(self) -> i64 {
        match self {
            Win::Session => 20 * 60,
            Win::Week => 2 * 3600,
        }
    }
    fn lookback(self) -> i64 {
        match self {
            Win::Session => 3600,
            Win::Week => 6 * 3600,
        }
    }
    /// Without a known reset, a run-out further off than this isn't one.
    fn length(self) -> i64 {
        match self {
            Win::Session => 5 * 3600,
            Win::Week => 7 * 86400,
        }
    }
    /// Run-out times are rounded to this, so the text doesn't twitch.
    fn round(self) -> i64 {
        match self {
            Win::Session => 5 * 60,
            Win::Week => 3600,
        }
    }
    /// "5-hour", "Week".
    pub fn short(self) -> &'static str {
        match self {
            Win::Session => "5-hour",
            Win::Week => "Week",
        }
    }
    /// "5-hour", "weekly".
    pub fn long(self) -> &'static str {
        match self {
            Win::Session => "5-hour",
            Win::Week => "weekly",
        }
    }
}

#[derive(Debug, Clone, Default, Serialize, Deserialize)]
struct Series {
    /// (unix s read at, % used)
    samples: VecDeque<(i64, u32)>,
    /// The window's reset, unix s, when known.
    resets_at: Option<i64>,
}

impl Series {
    fn observe(&mut self, at: i64, pct: u32, resets_at: Option<i64>, now: i64, w: Win) {
        let moved = match (self.resets_at, resets_at) {
            (Some(a), Some(b)) => (a - b).abs() > 30 * 60,
            _ => false,
        };
        let dropped = self.samples.back().is_some_and(|&(_, p)| p > pct + 2);
        if moved || dropped {
            self.samples.clear();
        }
        if resets_at.is_some() {
            self.resets_at = resets_at;
        }
        if self.samples.back().is_none_or(|&(t, _)| at > t) {
            self.samples.push_back((at, pct));
        }
        while self.samples.front().is_some_and(|&(t, _)| now - t > w.lookback()) {
            self.samples.pop_front();
        }
    }

    fn forecast(&self, now: i64, w: Win) -> Option<Outlook> {
        if self.samples.len() < MIN_SAMPLES {
            return None;
        }
        let (&(t0, p0), &(t1, p1)) = (self.samples.front()?, self.samples.back()?);
        if t1 - t0 < w.span_min() {
            return None;
        }
        // A reset that has passed: the window is over, nothing to say.
        if self.resets_at.is_some_and(|r| r <= now) {
            return None;
        }
        if p1 >= 100 {
            return Some(Outlook::Out(now));
        }
        if p1 <= p0 {
            return Some(Outlook::Lasts);
        }
        let rate = (p1 - p0) as f64 / (t1 - t0) as f64; // % per second
        let out = t1 + ((100 - p1) as f64 / rate) as i64;
        let limit = self.resets_at.unwrap_or(now + w.length());
        if out >= limit {
            return Some(Outlook::Lasts);
        }
        let r = w.round();
        Some(Outlook::Out(((out + r / 2) / r * r).max(now)))
    }
}

/// What a window's pace says.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Outlook {
    /// It runs out at this time (unix s), before its reset.
    Out(i64),
    /// It lasts until its reset.
    Lasts,
}

/// One provider's forecast: its soonest run-out, else that it lasts.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Forecast {
    /// The provider.
    pub source: Source,
    /// The window that runs out first (or the last one looked at, when it lasts).
    pub win: Win,
    /// What its pace says.
    pub outlook: Outlook,
}

/// Provider display name.
pub fn name(s: Source) -> &'static str {
    match s {
        Source::Claude => "Claude",
        Source::Codex => "Codex",
        Source::Gemini => "Gemini",
    }
}

/// "3 PM", "3:40 PM" (or "15:00", "15:40"), with the weekday ("Thu 3 PM")
/// unless it's today.
pub fn when<Tz: TimeZone>(at: i64, now: i64, tz: &Tz, twelve: bool) -> String
where
    Tz::Offset: std::fmt::Display,
{
    let (Some(t), Some(n)) = (Utc.timestamp_opt(at, 0).single(), Utc.timestamp_opt(now, 0).single()) else {
        return String::new();
    };
    let (t, n) = (t.with_timezone(tz), n.with_timezone(tz));
    let time = if twelve {
        if t.format("%M").to_string() == "00" {
            t.format("%-I %p").to_string()
        } else {
            t.format("%-I:%M %p").to_string()
        }
    } else {
        t.format("%H:%M").to_string()
    };
    if t.date_naive() == n.date_naive() {
        time
    } else {
        format!("{} {time}", t.format("%a"))
    }
}

impl Forecast {
    /// For the board's box: "Week out Thu 3 PM", "Lasts to reset".
    pub fn short<Tz: TimeZone>(&self, now: i64, tz: &Tz, twelve: bool) -> String
    where
        Tz::Offset: std::fmt::Display,
    {
        match self.outlook {
            Outlook::Out(t) if t <= now => format!("{} limit reached", self.win.short()),
            Outlook::Out(t) => format!("{} out {}", self.win.short(), when(t, now, tz, twelve)),
            Outlook::Lasts => "Lasts to reset".into(),
        }
    }

    /// A sentence: "Claude weekly runs out Thu 3 PM", "Codex lasts to its reset".
    pub fn sentence<Tz: TimeZone>(&self, now: i64, tz: &Tz, twelve: bool) -> String
    where
        Tz::Offset: std::fmt::Display,
    {
        let n = name(self.source);
        match self.outlook {
            Outlook::Out(t) if t <= now => format!("{n} {} limit is reached", self.win.long()),
            Outlook::Out(t) => format!("{n} {} runs out {}", self.win.long(), when(t, now, tz, twelve)),
            Outlook::Lasts => format!("{n} lasts to its reset at this pace"),
        }
    }

    /// It runs out before its reset.
    pub fn runs_out(&self) -> bool {
        matches!(self.outlook, Outlook::Out(_))
    }
}

/// Every provider's readings.
#[derive(Debug, Clone, Default, Serialize, Deserialize)]
pub struct Forecaster {
    series: BTreeMap<String, Series>,
}

fn key(s: Source, w: Win) -> String {
    format!("{}-{}", s.code(), if w == Win::Session { "s" } else { "w" })
}

impl Forecaster {
    /// Load the saved history; empty when there is none.
    pub fn load(path: &Path) -> Self {
        std::fs::read_to_string(path).ok().and_then(|t| serde_json::from_str(&t).ok()).unwrap_or_default()
    }

    /// Save the history.
    pub fn save(&self, path: &Path) -> std::io::Result<()> {
        std::fs::write(path, serde_json::to_string(self).unwrap_or_default())
    }

    /// Add a provider's limits. True when a new reading was kept.
    pub fn observe(&mut self, s: Source, l: &Limits, now: i64) -> bool {
        let at = l.checked_at.timestamp();
        let mut added = false;
        for (w, win) in [(Win::Session, &l.session), (Win::Week, &l.week)] {
            if let Some(win) = win {
                let series = self.series.entry(key(s, w)).or_default();
                let before = series.samples.len();
                let last = series.samples.back().copied();
                series.observe(at, win.pct, win.resets_at.map(|t| t.timestamp()), now, w);
                added |= series.samples.len() != before || series.samples.back().copied() != last;
            }
        }
        added
    }

    /// One provider's forecast, `None` until there's enough to go on.
    pub fn forecast(&self, s: Source, now: i64) -> Option<Forecast> {
        let mut best: Option<Forecast> = None;
        for w in [Win::Session, Win::Week] {
            let Some(o) = self.series.get(&key(s, w)).and_then(|x| x.forecast(now, w)) else { continue };
            let f = Forecast { source: s, win: w, outlook: o };
            best = Some(match (best, o) {
                (None, _) => f,
                (Some(b), Outlook::Out(t)) => match b.outlook {
                    Outlook::Out(bt) if bt <= t => b,
                    _ => f,
                },
                (Some(b), Outlook::Lasts) => b,
            });
        }
        best
    }
}

/// When one provider runs out before its reset and another has room, the
/// pointer Clawd gives: "Claude weekly runs out Thu 3 PM. Codex has room."
/// `left`: each provider's least % left across its windows (None: no numbers).
pub fn headroom_hint<Tz: TimeZone>(
    forecasts: &[Forecast],
    left: &[(Source, Option<u32>)],
    now: i64,
    tz: &Tz,
    twelve: bool,
) -> Option<String>
where
    Tz::Offset: std::fmt::Display,
{
    let short = forecasts
        .iter()
        .filter(|f| f.runs_out())
        .min_by_key(|f| if let Outlook::Out(t) = f.outlook { t } else { i64::MAX })?;
    let room = left
        .iter()
        .filter(|(s, l)| {
            *s != short.source
                && l.is_some_and(|l| l >= ROOM_LEFT_PCT)
                && !forecasts.iter().any(|f| f.source == *s && f.runs_out())
        })
        .max_by_key(|(_, l)| *l)?;
    Some(format!("{}. {} has room.", short.sentence(now, tz, twelve), name(room.0)))
}

/// The least % left across a provider's windows.
pub fn least_left(l: &Limits) -> Option<u32> {
    [&l.session, &l.week].iter().filter_map(|w| w.as_ref()).map(|w| 100u32.saturating_sub(w.pct)).min()
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::usage::Window;
    use chrono::{DateTime, FixedOffset};

    const T0: i64 = 1_796_400_000; // a Thursday-ish anchor; only differences matter

    fn limits(at: i64, s: Option<u32>, w: Option<u32>, w_reset: i64) -> Limits {
        let t = |x: i64| Utc.timestamp_opt(x, 0).single();
        Limits {
            session: s.map(|p| Window { pct: p, resets_at: t(at + 3 * 3600) }),
            week: w.map(|p| Window { pct: p, resets_at: t(w_reset) }),
            fable: None,
            resets_held: None,
            resets_next: None,
            checked_at: t(at).unwrap(),
        }
    }

    #[test]
    fn quiet_until_enough_readings() {
        let mut f = Forecaster::default();
        let reset = T0 + 5 * 86400;
        for i in 0..3 {
            f.observe(Source::Claude, &limits(T0 + i * 3600, None, Some(50 + i as u32 * 2), reset), T0 + i * 3600);
        }
        assert_eq!(f.forecast(Source::Claude, T0 + 2 * 3600), None, "3 readings");
        f.observe(Source::Claude, &limits(T0 + 3 * 3600, None, Some(56), reset), T0 + 3 * 3600);
        assert!(f.forecast(Source::Claude, T0 + 3 * 3600).is_some());
    }

    #[test]
    fn weekly_runs_out_before_reset() {
        let mut f = Forecaster::default();
        let reset = T0 + 5 * 86400;
        // 2 % an hour from 60 %: 100 % in 20 h, well before the reset.
        for i in 0..5 {
            let at = T0 + i * 1800;
            f.observe(Source::Claude, &limits(at, None, Some(60 + i as u32), reset), at);
        }
        let now = T0 + 4 * 1800;
        let fc = f.forecast(Source::Claude, now).unwrap();
        assert_eq!(fc.win, Win::Week);
        let Outlook::Out(t) = fc.outlook else { panic!("{fc:?}") };
        assert!((t - (now + 18 * 3600)).abs() <= 1800, "{}", t - now);
        assert!(fc.short(now, &Utc, true).starts_with("Week out "));
    }

    #[test]
    fn slow_pace_lasts_and_reset_starts_over() {
        let mut f = Forecaster::default();
        let reset = T0 + 86400;
        for i in 0..5 {
            let at = T0 + i * 1800;
            f.observe(Source::Codex, &limits(at, None, Some(10 + i as u32 / 2), reset), at);
        }
        let fc = f.forecast(Source::Codex, T0 + 4 * 1800).unwrap();
        assert_eq!(fc.outlook, Outlook::Lasts);
        assert_eq!(fc.short(T0, &Utc, true), "Lasts to reset");
        // A new week: the series starts over, so nothing to say yet.
        let at = T0 + 5 * 1800;
        f.observe(Source::Codex, &limits(at, None, Some(0), reset + 7 * 86400), at);
        assert_eq!(f.forecast(Source::Codex, at), None);
    }

    #[test]
    fn session_out_is_soonest() {
        let mut f = Forecaster::default();
        let reset = T0 + 5 * 86400;
        // Session 10 % per 10 min from 40 %: out in an hour, before its 3 h reset.
        for i in 0..4 {
            let at = T0 + i * 600;
            f.observe(Source::Claude, &limits(at, Some(40 + i as u32 * 10), Some(50), reset), at);
        }
        let now = T0 + 1800;
        let fc = f.forecast(Source::Claude, now).unwrap();
        assert_eq!(fc.win, Win::Session);
        assert!(fc.runs_out());
    }

    #[test]
    fn when_reads_naturally() {
        let tz = FixedOffset::west_opt(6 * 3600).unwrap();
        // 2026-12-03 15:00 local = 21:00 UTC; "now" a day earlier.
        let at = DateTime::parse_from_rfc3339("2026-12-03T21:00:00Z").unwrap().timestamp();
        assert_eq!(when(at, at - 86400, &tz, true), "Thu 3 PM");
        assert_eq!(when(at + 40 * 60, at - 3600, &tz, true), "3:40 PM");
        assert_eq!(when(at, at - 3600, &tz, false), "15:00");
    }

    #[test]
    fn hint_points_to_headroom() {
        let now = DateTime::parse_from_rfc3339("2026-12-02T21:00:00Z").unwrap().timestamp();
        let out = now + 86400;
        let fs = [
            Forecast { source: Source::Claude, win: Win::Week, outlook: Outlook::Out(out) },
            Forecast { source: Source::Codex, win: Win::Week, outlook: Outlook::Lasts },
        ];
        let left = [(Source::Claude, Some(20)), (Source::Codex, Some(76)), (Source::Gemini, None)];
        assert_eq!(
            headroom_hint(&fs, &left, now, &Utc, true).as_deref(),
            Some("Claude weekly runs out Thu 9 PM. Codex has room.")
        );
        // Nobody with room: no hint.
        let tight = [(Source::Claude, Some(20)), (Source::Codex, Some(10)), (Source::Gemini, None)];
        assert_eq!(headroom_hint(&fs, &tight, now, &Utc, true), None);
    }

    #[test]
    fn history_survives_a_restart() {
        let mut f = Forecaster::default();
        f.observe(Source::Gemini, &limits(T0, Some(5), Some(5), T0 + 86400), T0);
        let p = std::env::temp_dir().join(format!("clawdmeter-forecast-{}.json", std::process::id()));
        f.save(&p).unwrap();
        let g = Forecaster::load(&p);
        assert_eq!(g.series.len(), 2);
        let _ = std::fs::remove_file(&p);
    }
}
