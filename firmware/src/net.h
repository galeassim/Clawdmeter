#pragma once
#include <stddef.h>

// Wi-Fi link to the desktop app, beside BLE. With a saved network the board
// joins it, answers as `clawdmeter.local` (mDNS) and listens on NET_PORT for
// one TCP client: the desktop app, which sends the same JSON writes as over
// BLE, one per line. Replies (ack, dismiss, refresh) go back the same way.
//
// Set up over serial (tools/wifi-setup.ps1 does this):
//   wifi ssid <name>    wifi pass <password>    wifi join
//   wifi                (status)    wifi forget
// The password is kept in NVS and never printed.

#define NET_PORT 7070
#define NET_HOST "clawdmeter"

void        net_init(void);
void        net_tick(void);
bool        net_client(void);              // the desktop app is connected over Wi-Fi
bool        net_has_data(void);
const char* net_get_data(void);            // valid until the next net_tick
void        net_send(const char* line);    // to the desktop app, if connected
bool        net_serial_cmd(const char* cmd);   // true: a `wifi` command, handled
