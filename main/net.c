#include "net.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "config.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"

#if __has_include("secrets.h")
#include "secrets.h"
#endif

static const char *TAG = "net";
#define NVS_NS "wifi"
#define MAX_SCAN 20

static volatile net_state_t s_state = NET_NO_CONFIG;
static volatile bool s_synced, s_sntp_on = true, s_sntp_started;
static char s_ip[16], s_ssid[33], s_pass[65];
static volatile int s_last_reason;   // why the last attempt failed (WIFI_REASON_*), 0 once connected

// Some Wi-Fi 6 routers don't get on with the C6's 802.11ax. After FAILS_BEFORE_SWITCH failed
// attempts that aren't a wrong password or a missing network, try b/g/n only, and keep
// alternating until one works.
#define FAILS_BEFORE_SWITCH 4
static int s_fails;
static volatile bool s_no_ax;

// The clock's own esp_wifi_disconnect() (switching network, scanning, going back) produces a
// disconnect event with reason 8 (ASSOC_LEAVE). That isn't the network's answer, so the event
// arriving within OWN_DISCONNECT_US of the call is ignored rather than recorded or retried.
#define OWN_DISCONNECT_US 1500000
static volatile int64_t s_own_disc_until;
static void own_disconnect(void)
{
    s_own_disc_until = esp_timer_get_time() + OWN_DISCONNECT_US;
    esp_wifi_disconnect();
}

// An attempt that hears nothing back for STALL_S is started again (and counts as a failure).
#define STALL_S 15
#define REASON_NO_ANSWER (-1)
static volatile int64_t s_last_event_us;
static esp_timer_handle_t s_stall_timer;

static void set_wifi6(bool on)
{
    if (s_no_ax == !on) return;
    s_no_ax = !on;
    uint8_t proto = WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N | (on ? WIFI_PROTOCOL_11AX : 0);
    esp_err_t err = esp_wifi_set_protocol(WIFI_IF_STA, proto);
    ESP_LOGW(TAG, "%s Wi-Fi 6 (802.11ax)%s", on ? "trying again with" : "trying without", err == ESP_OK ? "" : " (couldn't change it)");
}

// A network picked on the screen is only saved once it connects; if it hasn't within
// SWITCH_TIMEOUT_S we go back to the one that was working.
#define SWITCH_TIMEOUT_S 60   // room for several attempts, and the Wi-Fi 6 fallback below
// Why the last switch to a new network failed, kept after going back (which clears s_last_reason).
static char s_fail_ssid[33];
static int s_fail_reason;
static volatile bool s_pending;
// Connected from secrets.h with nothing saved yet: save it on connecting, so firmware built
// without secrets.h (e.g. a GitHub release installed over the air) keeps the network.
static bool s_save_on_connect;
static char s_prev_ssid[33], s_prev_pass[65];
static esp_timer_handle_t s_switch_timer;
static void save_creds(const char *ssid, const char *password);
static volatile bool s_scanning, s_scan_done;
static net_ap_t s_scan[MAX_SCAN];
static int s_scan_count;
static SemaphoreHandle_t s_scan_lock;

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        if (s_ssid[0]) esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        wifi_event_sta_disconnected_t *d = data;
        s_ip[0] = '\0';
        s_last_event_us = esp_timer_get_time();
        if (d->reason == WIFI_REASON_ASSOC_LEAVE && esp_timer_get_time() < s_own_disc_until) {
            s_own_disc_until = 0;
            if (s_ssid[0]) s_state = NET_CONNECTING;   // whoever disconnected connects again
        } else if (s_ssid[0]) {
            ESP_LOGW(TAG, "disconnected from %s (reason %d), retrying", s_ssid, d->reason);
            s_last_reason = d->reason;
            bool password_or_missing = d->reason == WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT || d->reason == WIFI_REASON_HANDSHAKE_TIMEOUT ||
                                       d->reason == WIFI_REASON_MIC_FAILURE || d->reason == WIFI_REASON_NO_AP_FOUND;
            if (!password_or_missing && ++s_fails >= FAILS_BEFORE_SWITCH) {
                s_fails = 0;
                set_wifi6(s_no_ax);   // flip it
            }
            s_state = NET_CONNECTING;
            if (!s_scanning) esp_wifi_connect();   // a scan blocks connecting; retry once it ends
        }
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_SCAN_DONE) {
        uint16_t n = MAX_SCAN;
        wifi_ap_record_t *recs = calloc(MAX_SCAN, sizeof(wifi_ap_record_t));
        int count = 0;
        if (recs && esp_wifi_scan_get_ap_records(&n, recs) == ESP_OK) {
            xSemaphoreTake(s_scan_lock, portMAX_DELAY);
            // Records come strongest first; keep the first (strongest) of each SSID.
            for (int i = 0; i < n && count < MAX_SCAN; i++) {
                if (!recs[i].ssid[0]) continue;   // hidden network
                bool dup = false;
                for (int j = 0; j < count; j++) dup |= !strcmp(s_scan[j].ssid, (char *)recs[i].ssid);
                if (dup) continue;
                strlcpy(s_scan[count].ssid, (char *)recs[i].ssid, sizeof(s_scan[count].ssid));
                s_scan[count].rssi = recs[i].rssi;
                s_scan[count].open = recs[i].authmode == WIFI_AUTH_OPEN;
                count++;
            }
            s_scan_count = count;
            xSemaphoreGive(s_scan_lock);
        }
        free(recs);
        s_scanning = false;
        s_scan_done = true;
        ESP_LOGI(TAG, "scan found %d networks", count);
        if (s_ssid[0] && s_state != NET_CONNECTED) {
            s_last_event_us = esp_timer_get_time();
            esp_wifi_connect();
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        s_last_event_us = esp_timer_get_time();
        s_last_reason = 0;
        s_fails = 0;
        ip_event_got_ip_t *e = data;
        snprintf(s_ip, sizeof(s_ip), IPSTR, IP2STR(&e->ip_info.ip));
        ESP_LOGI(TAG, "connected to %s, IP %s", s_ssid, s_ip);
        s_state = NET_CONNECTED;
        if (s_save_on_connect) {
            s_save_on_connect = false;
            save_creds(s_ssid, s_pass);
            ESP_LOGI(TAG, "%s (from secrets.h) saved as the network to use", s_ssid);
        }
        if (s_pending) {
            s_pending = false;
            esp_timer_stop(s_switch_timer);
            save_creds(s_ssid, s_pass);
            ESP_LOGI(TAG, "%s saved as the network to use", s_ssid);
        }
        // Ask for the time as soon as there's a route, rather than waiting out SNTP's retry timer.
        if (s_sntp_on) {
            esp_netif_sntp_start();
            s_sntp_started = true;
        }
    }
}

static void on_time_sync(struct timeval *tv)
{
    if (!s_sntp_on) return;
    ESP_LOGI(TAG, "time synchronised");
    s_synced = true;
}

static void save_creds(const char *ssid, const char *password)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_str(h, "ssid", ssid);
        nvs_set_str(h, "pass", password);
        nvs_commit(h);
        nvs_close(h);
    }
}

static void apply_config(const char *ssid, const char *password)
{
    wifi_config_t cfg = {
        .sta = {
            .threshold.authmode = password[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN,
            .pmf_cfg = {.capable = true, .required = false},
            // WPA3: both ways of deriving the password element, so routers that insist on
            // hash-to-element (common on Wi-Fi 6 routers in WPA3 modes) are accepted too.
            .sae_pwe_h2e = WPA3_SAE_PWE_BOTH,
            // Look on every channel and join the strongest access point with this name, not the
            // first one heard (routers with extenders or mesh units share one name).
            .scan_method = WIFI_ALL_CHANNEL_SCAN,
            .sort_method = WIFI_CONNECT_AP_BY_SIGNAL,
        },
    };
    strlcpy((char *)cfg.sta.ssid, ssid, sizeof(cfg.sta.ssid));
    strlcpy((char *)cfg.sta.password, password, sizeof(cfg.sta.password));
    strlcpy(s_ssid, ssid, sizeof(s_ssid));
    strlcpy(s_pass, password, sizeof(s_pass));
    esp_wifi_set_config(WIFI_IF_STA, &cfg);
}

static void on_switch_timeout(void *arg)
{
    if (!s_pending || s_state == NET_CONNECTED) return;
    s_pending = false;
    if (!s_prev_ssid[0]) {
        ESP_LOGW(TAG, "couldn't connect to %s (no previous network to go back to)", s_ssid);
        return;
    }
    strlcpy(s_fail_ssid, s_ssid, sizeof(s_fail_ssid));
    s_fail_reason = s_last_reason;
    ESP_LOGW(TAG, "couldn't connect to %s (reason %d); going back to %s", s_ssid, s_fail_reason, s_prev_ssid);
    s_fails = 0;
    set_wifi6(true);   // the previous network worked with it
    own_disconnect();
    apply_config(s_prev_ssid, s_prev_pass);
    s_last_event_us = esp_timer_get_time();
    esp_wifi_connect();
}

// Every few seconds while connecting: if nothing has come back for STALL_S, try again.
static void on_stall_check(void *arg)
{
    if (s_state != NET_CONNECTING || s_scanning || !s_ssid[0]) return;
    if (esp_timer_get_time() - s_last_event_us < STALL_S * 1000000LL) return;
    ESP_LOGW(TAG, "no answer from %s for %d s, trying again", s_ssid, STALL_S);
    s_last_reason = REASON_NO_ANSWER;
    if (++s_fails >= FAILS_BEFORE_SWITCH) {
        s_fails = 0;
        set_wifi6(s_no_ax);
    }
    own_disconnect();
    s_last_event_us = esp_timer_get_time();
    esp_wifi_connect();
}

void net_start(void)
{
    s_scan_lock = xSemaphoreCreateMutex();
    const esp_timer_create_args_t targs = {.callback = on_switch_timeout, .name = "wifi_switch"};
    esp_timer_create(&targs, &s_switch_timer);
    const esp_timer_create_args_t sargs = {.callback = on_stall_check, .name = "wifi_stall"};
    esp_timer_create(&sargs, &s_stall_timer);
    esp_timer_start_periodic(s_stall_timer, 5 * 1000000ULL);
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    // We keep the chosen network in our own NVS namespace, not the driver's copy.
    esp_wifi_set_storage(WIFI_STORAGE_RAM);
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));

    // Network chosen on the touch screen, else the one compiled in from secrets.h.
    char ssid[33] = "", pass[65] = "";
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        size_t ls = sizeof(ssid), lp = sizeof(pass);
        if (nvs_get_str(h, "ssid", ssid, &ls) != ESP_OK || nvs_get_str(h, "pass", pass, &lp) != ESP_OK) {
            ssid[0] = pass[0] = '\0';
        }
        nvs_close(h);
    }
#ifdef WIFI_SSID
    if (!ssid[0]) {
        strlcpy(ssid, WIFI_SSID, sizeof(ssid));
        strlcpy(pass, WIFI_PASSWORD, sizeof(pass));
        s_save_on_connect = true;
    }
#endif
    if (ssid[0]) {
        apply_config(ssid, pass);
        s_state = NET_CONNECTING;
    } else {
        ESP_LOGW(TAG, "no Wi-Fi network configured; tap the Wi-Fi icon to choose one");
    }
    ESP_ERROR_CHECK(esp_wifi_start());

    esp_sntp_config_t sntp = ESP_NETIF_SNTP_DEFAULT_CONFIG(NTP_SERVER);
    sntp.sync_cb = on_time_sync;
    sntp.start = false;   // started from the GOT_IP handler
    ESP_ERROR_CHECK(esp_netif_sntp_init(&sntp));
}

net_state_t net_state(void) { return s_state; }

bool net_wifi6_off(void) { return s_no_ax; }

static const char *reason_text(int r)
{
    switch (r) {
    case 0: return "";
    case REASON_NO_ANSWER:
        return "no answer from the network (nothing back for 15 s)";
    case WIFI_REASON_NO_AP_FOUND:
        return "network not found: check the name, and that it has a 2.4 GHz band (the clock can't use 5 GHz)";
    case WIFI_REASON_AUTH_FAIL:
    case WIFI_REASON_AUTH_EXPIRE:
        return "the router refused the login: wrong password, or a WPA3 setting the clock can't use";
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_MIC_FAILURE:
        return "wrong password (the security handshake failed)";
    case WIFI_REASON_ASSOC_FAIL:
    case WIFI_REASON_ASSOC_TOOMANY:
    case WIFI_REASON_NOT_AUTHORIZED_THIS_LOCATION:
        return "the router refused the clock: access control / MAC filter, or too many devices";
    case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
    case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD:
    case WIFI_REASON_GROUP_CIPHER_INVALID:
    case WIFI_REASON_PAIRWISE_CIPHER_INVALID:
    case WIFI_REASON_AKMP_INVALID:
    case WIFI_REASON_CIPHER_SUITE_REJECTED:
    case WIFI_REASON_BAD_CIPHER_OR_AKM:
        return "security mode not supported: set the router to WPA2-PSK (AES) or WPA2/WPA3";
    case WIFI_REASON_802_1X_AUTH_FAILED:
        return "enterprise (802.1X) networks aren't supported";
    case WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD:
    case WIFI_REASON_BEACON_TIMEOUT:
        return "signal too weak";
    case WIFI_REASON_SA_QUERY_TIMEOUT:
        return "router's protected management frames (PMF) check failed";
    default:
        return "connection failed";
    }
}

const char *net_last_error(int *code)
{
    int r = s_last_reason;
    if (code) *code = r;
    return reason_text(r);
}

const char *net_switch_failure(char *ssid, size_t n, int *code)
{
    if (!s_fail_ssid[0]) return NULL;
    strlcpy(ssid, s_fail_ssid, n);
    if (code) *code = s_fail_reason;
    return s_fail_reason ? reason_text(s_fail_reason) : "no answer from the network in time";

}
const char *net_ip(void) { return s_ip; }
const char *net_ssid(void) { return s_ssid; }
bool net_time_synced(void) { return s_sntp_on && s_synced; }

int net_rssi(void)
{
    wifi_ap_record_t ap;
    return s_state == NET_CONNECTED && esp_wifi_sta_get_ap_info(&ap) == ESP_OK ? ap.rssi : 0;
}

void net_sntp_enable(bool on)
{
    if (on == s_sntp_on) return;
    s_sntp_on = on;
    s_synced = false;
    if (on) {
        if (s_state == NET_CONNECTED) {
            esp_netif_sntp_start();
            s_sntp_started = true;
        }
    } else if (s_sntp_started) {
        // Stop SNTP so it can't fight the GPS over the clock. Re-init so a later start works.
        esp_netif_sntp_deinit();
        esp_sntp_config_t sntp = ESP_NETIF_SNTP_DEFAULT_CONFIG(NTP_SERVER);
        sntp.sync_cb = on_time_sync;
        sntp.start = false;
        esp_netif_sntp_init(&sntp);
        s_sntp_started = false;
    }
    ESP_LOGI(TAG, "SNTP %s", on ? "on" : "off");
}

bool net_scan_start(void)
{
    if (s_scanning) return true;
    s_scan_done = false;
    wifi_scan_config_t cfg = {.show_hidden = false};
    if (s_state == NET_CONNECTING) own_disconnect();   // can't scan while a connect is in flight
    s_scanning = true;
    esp_err_t err = esp_wifi_scan_start(&cfg, false);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "scan failed: %s", esp_err_to_name(err));
        s_scanning = false;
        return false;
    }
    return true;
}

bool net_scan_done(void) { return s_scan_done; }

int net_scan_results(net_ap_t *out, int max)
{
    xSemaphoreTake(s_scan_lock, portMAX_DELAY);
    int n = s_scan_count < max ? s_scan_count : max;
    memcpy(out, s_scan, n * sizeof(net_ap_t));
    xSemaphoreGive(s_scan_lock);
    return n;
}

void net_connect(const char *ssid, const char *password)
{
    // Remember what was working (unless we're already mid-switch from it).
    if (!s_pending) {
        strlcpy(s_prev_ssid, s_state == NET_NO_CONFIG ? "" : s_ssid, sizeof(s_prev_ssid));
        strlcpy(s_prev_pass, s_pass, sizeof(s_prev_pass));
    }
    ESP_LOGI(TAG, "trying %s (kept only if it connects within %d s)", ssid, SWITCH_TIMEOUT_S);
    s_fail_ssid[0] = '\0';
    s_fails = 0;
    set_wifi6(true);   // start each new network with Wi-Fi 6 on
    s_pending = true;
    own_disconnect();
    s_ip[0] = '\0';
    s_last_reason = 0;
    s_state = NET_CONNECTING;
    apply_config(ssid, password);
    s_last_event_us = esp_timer_get_time();
    esp_wifi_connect();
    esp_timer_stop(s_switch_timer);
    esp_timer_start_once(s_switch_timer, SWITCH_TIMEOUT_S * 1000000ULL);
}
