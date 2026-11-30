#include "net.h"

#if defined(ESP_PLATFORM)

#include <Arduino.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <WiFi.h>
#include <string.h>

#define LINE_MAX       512     // as BLE_BUF_SIZE: one write
#define RETRY_MS       30000   // rejoin after a lost network

static Preferences prefs;
static WiFiServer  server(NET_PORT);
static WiFiClient  client;
static char        ssid[33];
static char        pass[65];
static bool        started, serving, have_line, was_client;
static char        line[LINE_MAX];
static char        ready[LINE_MAX];
static size_t      line_len;
static bool        overflow;
static uint32_t    join_at;

static void load(void) {
    prefs.begin("wifi", true);
    prefs.getString("ssid", ssid, sizeof ssid);
    prefs.getString("pass", pass, sizeof pass);
    prefs.end();
}

static void join(void) {
    if (!ssid[0]) return;
    WiFi.mode(WIFI_STA);
    WiFi.setHostname(NET_HOST);
    WiFi.setAutoReconnect(true);
    WiFi.begin(ssid, pass);
    started = true;
    join_at = millis();
    Serial.printf("wifi: joining \"%s\"\n", ssid);
}

void net_init(void) {
    load();
    join();
}

void net_tick(void) {
    if (!started) return;
    const bool up = WiFi.status() == WL_CONNECTED;
    if (!up) {
        if (serving) {
            Serial.println("wifi: network lost");
            client.stop();
            serving = false;
        }
        if (millis() - join_at > RETRY_MS) {
            join_at = millis();
            WiFi.reconnect();
        }
        return;
    }
    if (!serving) {
        MDNS.end();
        if (MDNS.begin(NET_HOST)) MDNS.addService("clawdmeter", "tcp", NET_PORT);
        server.begin();
        server.setNoDelay(true);
        serving = true;
        Serial.printf("wifi: up, %s.local (%s) port %d\n", NET_HOST,
                      WiFi.localIP().toString().c_str(), NET_PORT);
    }
    // One client: a new one (the app restarted) replaces the old.
    WiFiClient fresh = server.accept();
    if (fresh) {
        client.stop();
        client = fresh;
        client.setNoDelay(true);
        line_len = 0;
        overflow = false;
        Serial.printf("wifi: app connected from %s\n", client.remoteIP().toString().c_str());
    }
    const bool now_client = client && client.connected();
    if (was_client && !now_client) Serial.println("wifi: app disconnected");
    was_client = now_client;
    // Read up to one whole line; the rest waits in the socket until the
    // loop has used this one (as BLE holds one write).
    while (now_client && !have_line && client.available()) {
        const int c = client.read();
        if (c < 0) break;
        if (c == '\n') {
            if (!overflow && line_len) {
                line[line_len] = '\0';
                memcpy(ready, line, line_len + 1);
                have_line = true;
            }
            line_len = 0;
            overflow = false;
        } else if (c != '\r') {
            if (line_len < LINE_MAX - 1) line[line_len++] = (char)c;
            else overflow = true;
        }
    }
}

bool net_client(void) { return serving && client && client.connected(); }

bool net_has_data(void) { return have_line; }

const char* net_get_data(void) {
    have_line = false;
    return ready;
}

void net_send(const char* s) {
    if (!net_client()) return;
    client.print(s);
    client.print('\n');
}

static void status(void) {
    if (!ssid[0]) {
        Serial.println("wifi: no network saved");
        return;
    }
    const bool up = WiFi.status() == WL_CONNECTED;
    Serial.printf("wifi: \"%s\" %s", ssid, up ? "connected" : "not connected");
    if (up) Serial.printf(", %s.local (%s), rssi %d", NET_HOST, WiFi.localIP().toString().c_str(), WiFi.RSSI());
    Serial.printf(", app %s\n", net_client() ? "connected" : "not connected");
}

bool net_serial_cmd(const char* cmd) {
    if (strcmp(cmd, "wifi") == 0) {
        status();
    } else if (strncmp(cmd, "wifi ssid ", 10) == 0) {
        strlcpy(ssid, cmd + 10, sizeof ssid);
        Serial.printf("wifi: network \"%s\" (not saved until `wifi join`)\n", ssid);
    } else if (strncmp(cmd, "wifi pass ", 10) == 0) {
        strlcpy(pass, cmd + 10, sizeof pass);
        Serial.println("wifi: password set (not saved until `wifi join`)");
    } else if (strcmp(cmd, "wifi join") == 0) {
        prefs.begin("wifi", false);
        prefs.putString("ssid", ssid);
        prefs.putString("pass", pass);
        prefs.end();
        if (started) WiFi.disconnect();
        serving = false;
        join();
    } else if (strcmp(cmd, "wifi forget") == 0) {
        prefs.begin("wifi", false);
        prefs.clear();
        prefs.end();
        client.stop();
        WiFi.disconnect(true);
        WiFi.mode(WIFI_OFF);
        ssid[0] = pass[0] = '\0';
        started = serving = false;
        Serial.println("wifi: forgotten, off");
    } else {
        return false;
    }
    return true;
}

#else  // the desktop simulator: no Wi-Fi

void        net_init(void) {}
void        net_tick(void) {}
bool        net_client(void) { return false; }
bool        net_has_data(void) { return false; }
const char* net_get_data(void) { return ""; }
void        net_send(const char*) {}
bool        net_serial_cmd(const char*) { return false; }

#endif
