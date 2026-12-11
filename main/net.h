#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    NET_NO_CONFIG,   // no network chosen yet (pick one from the Wi-Fi icon)
    NET_CONNECTING,
    NET_CONNECTED,
} net_state_t;

// Starts Wi-Fi (through the on-board ESP32-C6) and SNTP. Non-blocking. Credentials saved from the
// touch screen take priority over main/secrets.h; with neither, Wi-Fi starts idle so it can scan.
void net_start(void);

net_state_t net_state(void);
// Why the last connection attempt failed, in words ("" if it hasn't, or once connected), and
// the Wi-Fi reason code.
const char *net_last_error(int *code);
// True while it's connecting without Wi-Fi 6 (after repeated failures with it).
bool net_wifi6_off(void);
// After a new network failed and the clock went back to the previous one: why (NULL if that
// hasn't happened since the last attempt), with the network's name and the reason code.
const char *net_switch_failure(char *ssid, size_t n, int *code);
const char *net_ip(void);      // "" until connected
const char *net_ssid(void);    // network in use or being tried, "" if none
int net_rssi(void);            // dBm of the current connection, 0 if not connected

// True once SNTP has set the clock (and SNTP is enabled).
bool net_time_synced(void);
// Turns SNTP on or off (off when the GPS is the time source).
void net_sntp_enable(bool on);

// Network scan. net_scan_start() returns at once; poll net_scan_done(), then read the results
// (strongest first, duplicates merged).
typedef struct {
    char ssid[33];
    int8_t rssi;
    bool open;
} net_ap_t;
bool net_scan_start(void);
bool net_scan_done(void);
int net_scan_results(net_ap_t *out, int max);

// Tries a network. It is saved as the one to use only once it connects; if it hasn't within
// 25 s, the previous network is restored.
void net_connect(const char *ssid, const char *password);
