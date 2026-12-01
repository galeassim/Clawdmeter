//! Bring a session's window to the front: the agents page's row tap.
//!
//! A Claude Code session runs in a process with no window of its own (a
//! terminal, VS Code or the Claude app hosts it), so walk up its parents to
//! the first process that owns a visible top-level window and bring that
//! window forward. Windows only for now.

/// Bring the window hosting `pid` to the front. Ok names the process whose
/// window came forward.
#[cfg(windows)]
pub fn raise(pid: u32) -> Result<String, String> {
    use std::collections::HashMap;
    use windows_sys::Win32::Foundation::{CloseHandle, HWND, INVALID_HANDLE_VALUE, LPARAM};
    use windows_sys::Win32::System::Diagnostics::ToolHelp::{
        CreateToolhelp32Snapshot, PROCESSENTRY32W, Process32FirstW, Process32NextW, TH32CS_SNAPPROCESS,
    };
    use windows_sys::Win32::System::Threading::{AttachThreadInput, GetCurrentThreadId};
    use windows_sys::Win32::UI::Input::KeyboardAndMouse::{KEYEVENTF_KEYUP, VK_MENU, keybd_event};
    use windows_sys::Win32::UI::WindowsAndMessaging::{
        BringWindowToTop, EnumWindows, GW_OWNER, GetForegroundWindow, GetWindow, GetWindowTextLengthW,
        GetWindowThreadProcessId, IsIconic, IsWindowVisible, SW_RESTORE, SetForegroundWindow, ShowWindow,
    };
    use windows_sys::core::BOOL;

    // Every process's parent and name.
    let mut parent: HashMap<u32, u32> = HashMap::new();
    let mut name: HashMap<u32, String> = HashMap::new();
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
    if !parent.contains_key(&pid) {
        return Err(format!("process {pid} has ended"));
    }

    // Visible, unowned, titled top-level windows and their processes.
    unsafe extern "system" fn each(h: HWND, l: LPARAM) -> BOOL {
        // SAFETY: l is the Vec passed to EnumWindows below, alive for the call.
        unsafe {
            if IsWindowVisible(h) != 0 && GetWindow(h, GW_OWNER).is_null() && GetWindowTextLengthW(h) > 0 {
                let mut p = 0u32;
                GetWindowThreadProcessId(h, &mut p);
                (*(l as *mut Vec<(u32, HWND)>)).push((p, h));
            }
        }
        1
    }
    let mut windows: Vec<(u32, HWND)> = Vec::new();
    // SAFETY: the callback only pushes into `windows`.
    unsafe { EnumWindows(Some(each), &mut windows as *mut _ as LPARAM) };

    let mut p = pid;
    for _ in 0..16 {
        if let Some(&(_, h)) = windows.iter().find(|(wp, _)| *wp == p) {
            // SAFETY: h came from EnumWindows just now.
            let front = unsafe {
                if IsIconic(h) != 0 {
                    ShowWindow(h, SW_RESTORE);
                }
                // Windows only lets the foreground app hand the foreground
                // on: borrow its input queue for the call.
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
            };
            let who = name.get(&p).cloned().unwrap_or_else(|| p.to_string());
            return if front { Ok(who) } else { Err(format!("Windows kept {who} in the background")) };
        }
        match parent.get(&p) {
            Some(&q) if q != 0 && q != p => p = q,
            _ => break,
        }
    }
    Err(format!("no window found above process {pid}"))
}

/// Not built for this platform yet.
#[cfg(not(windows))]
pub fn raise(_pid: u32) -> Result<String, String> {
    Err("bringing a window forward is Windows only for now".into())
}
