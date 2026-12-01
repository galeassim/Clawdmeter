//! Bring a session's window to the front: the agents page's row tap.
//!
//! A Claude Code session runs in a process with no window of its own (a
//! terminal, VS Code or the Claude app hosts it), so walk up its parents to
//! the first process that owns a visible top-level window and bring that
//! window forward. Codex sessions share an app-server per app, so a Codex
//! row brings forward the app that started it (its transcript's
//! `originator`). Windows only for now.

/// Which app a Codex `originator` names, by its window's process name.
pub fn codex_app_matches(originator: &str, exe: &str) -> bool {
    let o = originator.to_ascii_lowercase();
    let e = exe.to_ascii_lowercase();
    let gui = |e: &str| e.starts_with("t3 code") || e == "chatgpt.exe" || e.starts_with("code");
    if o.starts_with("t3") {
        e.starts_with("t3 code")
    } else if o.contains("desktop") {
        e == "chatgpt.exe" || e.contains("codex")
    } else if o.contains("vscode") {
        e.starts_with("code")
    } else {
        // The terminal UI, exec, the SDK: whatever terminal hosts it.
        !gui(&e)
    }
}

#[cfg(windows)]
mod win {
    use std::collections::HashMap;
    use windows_sys::Win32::Foundation::{CloseHandle, HWND, INVALID_HANDLE_VALUE, LPARAM, RECT};
    use windows_sys::Win32::System::Diagnostics::ToolHelp::{
        CreateToolhelp32Snapshot, PROCESSENTRY32W, Process32FirstW, Process32NextW, TH32CS_SNAPPROCESS,
    };
    use windows_sys::Win32::System::Threading::{AttachThreadInput, GetCurrentThreadId};
    use windows_sys::Win32::UI::Input::KeyboardAndMouse::{KEYEVENTF_KEYUP, VK_MENU, keybd_event};
    use windows_sys::Win32::UI::WindowsAndMessaging::{
        BringWindowToTop, EnumWindows, GW_OWNER, GetForegroundWindow, GetWindow, GetWindowTextLengthW,
        GetWindowRect, GetWindowThreadProcessId, IsIconic, IsWindowVisible, SW_RESTORE, SW_SHOW, SetForegroundWindow,
        ShowWindow,
    };
    use windows_sys::core::BOOL;

    /// Every process's parent and name, and the windows worth raising.
    pub struct Desktop {
        pub parent: HashMap<u32, u32>,
        pub name: HashMap<u32, String>,
        /// (process, window, visible): hidden ones are apps closed to the tray.
        windows: Vec<(u32, HWND, bool)>,
    }

    impl Desktop {
        pub fn now() -> Result<Self, String> {
            let mut parent = HashMap::new();
            let mut name = HashMap::new();
            // SAFETY: plain Win32 calls on a zeroed, sized PROCESSENTRY32W.
            unsafe {
                let snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
                if snap == INVALID_HANDLE_VALUE {
                    return Err("couldn't list processes".into());
                }
                let mut e: PROCESSENTRY32W = std::mem::zeroed();
                e.dwSize = size_of::<PROCESSENTRY32W>() as u32;
                let mut more = Process32FirstW(snap, &mut e) != 0;
                while more {
                    parent.insert(e.th32ProcessID, e.th32ParentProcessID);
                    let n = e.szExeFile.iter().position(|&c| c == 0).unwrap_or(e.szExeFile.len());
                    name.insert(e.th32ProcessID, String::from_utf16_lossy(&e.szExeFile[..n]));
                    more = Process32NextW(snap, &mut e) != 0;
                }
                CloseHandle(snap);
            }
            // Unowned, titled, sized top-level windows and their processes.
            unsafe extern "system" fn each(h: HWND, l: LPARAM) -> BOOL {
                // SAFETY: l is the Vec passed to EnumWindows below, alive for the call.
                unsafe {
                    let mut r: RECT = std::mem::zeroed();
                    GetWindowRect(h, &mut r);
                    let sized = r.right - r.left > 100 && r.bottom - r.top > 100;
                    if sized && GetWindow(h, GW_OWNER).is_null() && GetWindowTextLengthW(h) > 0 {
                        let mut p = 0u32;
                        GetWindowThreadProcessId(h, &mut p);
                        (*(l as *mut Vec<(u32, HWND, bool)>)).push((p, h, IsWindowVisible(h) != 0));
                    }
                }
                1
            }
            let mut windows: Vec<(u32, HWND, bool)> = Vec::new();
            // SAFETY: the callback only pushes into `windows`.
            unsafe { EnumWindows(Some(each), &mut windows as *mut _ as LPARAM) };
            Ok(Desktop { parent, name, windows })
        }

        /// The first process at or above `pid` that owns a visible window,
        /// and it; failing that, a hidden one (an app closed to the tray).
        pub fn host(&self, pid: u32) -> Option<(u32, HWND)> {
            self.find_up(pid, true).or_else(|| self.find_up(pid, false))
        }

        fn find_up(&self, pid: u32, visible: bool) -> Option<(u32, HWND)> {
            let mut p = pid;
            for _ in 0..16 {
                if let Some(&(_, h, _)) = self.windows.iter().find(|w| w.0 == p && (w.2 || !visible)) {
                    return Some((p, h));
                }
                match self.parent.get(&p) {
                    Some(&q) if q != 0 && q != p => p = q,
                    _ => return None,
                }
            }
            None
        }

        pub fn name_of(&self, pid: u32) -> String {
            self.name.get(&pid).cloned().unwrap_or_else(|| pid.to_string())
        }
    }

    /// Bring `h` to the front; true when it got there.
    pub fn bring(h: HWND) -> bool {
        // SAFETY: h came from EnumWindows just now.
        unsafe {
            if IsIconic(h) != 0 {
                ShowWindow(h, SW_RESTORE);
            } else if IsWindowVisible(h) == 0 {
                ShowWindow(h, SW_SHOW);
            }
            // Windows only lets the foreground app hand the foreground on:
            // borrow its input queue for the call.
            let fg = GetForegroundWindow();
            let fg_thread = GetWindowThreadProcessId(fg, std::ptr::null_mut());
            let me = GetCurrentThreadId();
            let attached = fg_thread != 0 && fg_thread != me && AttachThreadInput(me, fg_thread, 1) != 0;
            SetForegroundWindow(h);
            BringWindowToTop(h);
            if attached {
                AttachThreadInput(me, fg_thread, 0);
            }
            if GetForegroundWindow() != h {
                // Still refused: a synthetic Alt press counts as input.
                keybd_event(VK_MENU as u8, 0, 0, 0);
                keybd_event(VK_MENU as u8, 0, KEYEVENTF_KEYUP, 0);
                SetForegroundWindow(h);
            }
            GetForegroundWindow() == h
        }
    }
}

/// Bring the window hosting `pid` to the front. Ok names the process whose
/// window came forward.
#[cfg(windows)]
pub fn raise(pid: u32) -> Result<String, String> {
    let d = win::Desktop::now()?;
    if !d.parent.contains_key(&pid) {
        return Err(format!("process {pid} has ended"));
    }
    let (p, h) = d.host(pid).ok_or_else(|| format!("no window found above process {pid}"))?;
    let who = d.name_of(p);
    if win::bring(h) { Ok(who) } else { Err(format!("Windows kept {who} in the background")) }
}

/// Bring forward the app hosting a Codex session started by `originator`:
/// the window above a running codex.exe that belongs to that app.
#[cfg(windows)]
pub fn raise_codex(originator: &str) -> Result<String, String> {
    let d = win::Desktop::now()?;
    let mut codex: Vec<u32> =
        d.name.iter().filter(|(_, n)| n.eq_ignore_ascii_case("codex.exe")).map(|(p, _)| *p).collect();
    codex.sort_unstable_by(|a, b| b.cmp(a)); // newest-ish first
    let (p, h) = codex
        .into_iter()
        .filter_map(|c| d.host(c))
        .find(|(p, _)| codex_app_matches(originator, &d.name_of(*p)))
        .ok_or_else(|| format!("no running {originator} window found"))?;
    let who = d.name_of(p);
    if win::bring(h) { Ok(who) } else { Err(format!("Windows kept {who} in the background")) }
}

/// Not built for this platform yet.
#[cfg(not(windows))]
pub fn raise(_pid: u32) -> Result<String, String> {
    Err("bringing a window forward is Windows only for now".into())
}

/// Not built for this platform yet.
#[cfg(not(windows))]
pub fn raise_codex(_originator: &str) -> Result<String, String> {
    Err("bringing a window forward is Windows only for now".into())
}

#[cfg(test)]
mod tests {
    use super::codex_app_matches;

    #[test]
    fn codex_originators_pick_their_app() {
        assert!(codex_app_matches("T3 Code", "T3 Code (Beta).exe"));
        assert!(!codex_app_matches("T3 Code", "Code.exe"));
        assert!(codex_app_matches("Codex Desktop", "ChatGPT.exe"));
        assert!(codex_app_matches("codex_vscode", "Code.exe"));
        assert!(codex_app_matches("codex-tui", "WindowsTerminal.exe"));
        assert!(!codex_app_matches("codex-tui", "ChatGPT.exe"));
    }
}
