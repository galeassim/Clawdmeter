//! The Wi-Fi link to the device, beside BLE.
//!
//! A device with a saved Wi-Fi network answers as `clawdmeter.local` (mDNS)
//! and listens on [`PORT`] for one TCP client. The app connects out to it
//! (no inbound firewall rule needed) and sends the same JSON writes as over
//! BLE, one per line. The device answers with lines too: `{"ack":true}`,
//! `{"err":true}`, `{"dismiss":true}`, `{"refresh":true}`.
//!
//! `CLAWDMETER_HOST` overrides the host (an IP, if mDNS doesn't resolve).

use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Arc;
use std::time::Duration;

use clawdmeter_ble::{DeviceEvent, DeviceEvents, DeviceLink};
use tokio::io::{AsyncBufReadExt, AsyncWriteExt, BufReader};
use tokio::net::tcp::OwnedWriteHalf;
use tokio::net::TcpStream;
use tokio::sync::{mpsc, Mutex};

/// The device's mDNS name.
pub const DEFAULT_HOST: &str = "clawdmeter.local";
/// The device's TCP port.
pub const PORT: u16 = 7070;
const CONNECT_TIMEOUT: Duration = Duration::from_secs(3);
const WRITE_TIMEOUT: Duration = Duration::from_secs(5);

/// Where to look for the device.
pub fn host() -> String {
    std::env::var("CLAWDMETER_HOST")
        .ok()
        .map(|h| h.trim().to_owned())
        .filter(|h| !h.is_empty())
        .unwrap_or_else(|| DEFAULT_HOST.to_owned())
}

/// One TCP connection to the device.
pub struct NetLink {
    writer: Mutex<OwnedWriteHalf>,
    alive: Arc<AtomicBool>,
    key: String,
}

impl NetLink {
    /// Connect to `host`, or `None` (no device on the network, no Wi-Fi set
    /// up on it, or mDNS didn't answer) within a few seconds.
    pub async fn open(host: &str) -> Option<(NetLink, DeviceEvents)> {
        let stream = tokio::time::timeout(CONNECT_TIMEOUT, TcpStream::connect((host, PORT))).await.ok()?.ok()?;
        let _ = stream.set_nodelay(true);
        let peer = stream.peer_addr().ok()?;
        Some(Self::over(stream, format!("wifi {}", peer.ip())))
    }

    /// A link over a connected stream; a task turns the device's lines into
    /// events until it hangs up.
    fn over(stream: TcpStream, key: String) -> (NetLink, DeviceEvents) {
        let (read, write) = stream.into_split();
        let alive = Arc::new(AtomicBool::new(true));
        let (tx, rx) = mpsc::unbounded_channel();
        let reading = alive.clone();
        tokio::spawn(async move {
            let mut lines = BufReader::new(read).lines();
            while let Ok(Some(line)) = lines.next_line().await {
                if let Some(ev) = parse_event(&line) {
                    let _ = tx.send(ev);
                }
            }
            reading.store(false, Ordering::Relaxed);
        });
        (NetLink { writer: Mutex::new(write), alive, key }, rx)
    }

    /// Send one write (a newline ends it).
    pub async fn write(&self, data: &[u8]) -> Result<(), String> {
        let mut w = self.writer.lock().await;
        let sent = tokio::time::timeout(WRITE_TIMEOUT, async {
            w.write_all(data).await?;
            w.write_all(b"\n").await?;
            w.flush().await
        })
        .await;
        let r = match sent {
            Ok(Ok(())) => Ok(()),
            Ok(Err(e)) => Err(e.to_string()),
            Err(_) => Err("Wi-Fi write timed out".to_owned()),
        };
        if r.is_err() {
            self.alive.store(false, Ordering::Relaxed);
        }
        r
    }

    /// Still connected (the device hasn't closed it, no write failed).
    pub fn is_connected(&self) -> bool {
        self.alive.load(Ordering::Relaxed)
    }
}

/// A device line as an event: `refresh` and `dismiss`; acks are ignored.
pub fn parse_event(line: &str) -> Option<DeviceEvent> {
    let v: serde_json::Value = serde_json::from_str(line.trim()).ok()?;
    if v.get("dismiss").and_then(serde_json::Value::as_bool) == Some(true) {
        Some(DeviceEvent::Dismissed)
    } else if v.get("refresh").and_then(serde_json::Value::as_bool) == Some(true) {
        Some(DeviceEvent::Refresh)
    } else {
        let flat: String = line.chars().filter(|c| !c.is_whitespace()).collect();
        clawdmeter_ble::parse_answer(&flat)
    }
}

/// The daemon's link: BLE, or Wi-Fi when the device is on the network.
pub enum Link {
    /// Bluetooth LE.
    Ble(DeviceLink),
    /// TCP over Wi-Fi.
    Net(NetLink),
}

impl Link {
    /// Send one write.
    pub async fn write(&self, data: &[u8]) -> Result<(), String> {
        match self {
            Link::Ble(l) => l.write(data).await.map_err(|e| e.to_string()),
            Link::Net(n) => n.write(data).await,
        }
    }

    /// Still connected.
    pub async fn is_connected(&self) -> bool {
        match self {
            Link::Ble(l) => l.is_connected().await,
            Link::Net(n) => n.is_connected(),
        }
    }

    /// Disconnect (BLE; a dropped TCP link closes itself).
    pub async fn close(&self) {
        if let Link::Ble(l) = self {
            l.close().await;
        }
    }

    /// Dead and worth disconnecting before the next attempt.
    pub fn is_zombie(&self) -> bool {
        match self {
            Link::Ble(l) => l.is_zombie(),
            Link::Net(n) => !n.is_connected(),
        }
    }

    /// The device's key (BLE address, or `wifi <ip>`).
    pub fn key(&self) -> &str {
        match self {
            Link::Ble(l) => l.key(),
            Link::Net(n) => &n.key,
        }
    }

    /// The device's name.
    pub fn name(&self) -> Option<&str> {
        match self {
            Link::Ble(l) => l.name(),
            Link::Net(_) => Some("Clawdmeter (Wi-Fi)"),
        }
    }

    /// Over Wi-Fi.
    pub fn is_net(&self) -> bool {
        matches!(self, Link::Net(_))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn device_lines() {
        assert!(matches!(parse_event("{\"dismiss\":true}"), Some(DeviceEvent::Dismissed)));
        assert!(matches!(parse_event("{\"refresh\":true}\r"), Some(DeviceEvent::Refresh)));
        assert!(parse_event("{\"ack\":true}").is_none());
        assert!(parse_event("garbage").is_none());
    }

    #[test]
    fn talks_to_a_device() {
        let rt = tokio::runtime::Builder::new_current_thread().enable_all().build().unwrap();
        rt.block_on(async {
            let listener = tokio::net::TcpListener::bind("127.0.0.1:0").await.unwrap();
            let port = listener.local_addr().unwrap().port();
            let device = tokio::spawn(async move {
                let (s, _) = listener.accept().await.unwrap();
                let (r, mut w) = s.into_split();
                let mut lines = BufReader::new(r).lines();
                let got = lines.next_line().await.unwrap().unwrap();
                w.write_all(b"{\"ack\":true}\n{\"dismiss\":true}\n").await.unwrap();
                got
            });
            let stream = TcpStream::connect(("127.0.0.1", port)).await.unwrap();
            let (link, mut rx) = NetLink::over(stream, "wifi test".into());
            link.write(b"{\"s\":10}").await.unwrap();
            assert_eq!(device.await.unwrap(), "{\"s\":10}");
            assert!(matches!(rx.recv().await, Some(DeviceEvent::Dismissed)));
            // The device hung up: the link says so.
            tokio::time::sleep(Duration::from_millis(50)).await;
            assert!(!link.is_connected());
        });
    }
}
