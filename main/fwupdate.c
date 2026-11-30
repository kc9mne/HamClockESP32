#include "fwupdate.h"

#include <stdio.h>
#include <string.h>

#include "cJSON.h"
#include "config.h"
#include "sdkconfig.h"
#include "esp_app_desc.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_https_ota.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "http.h"
#include "net.h"
#include "timesrc.h"

static const char *TAG = "fwupdate";

#define LATEST_URL  "https://api.github.com/repos/" FW_REPO "/releases/latest"
// Each board has its own image in a release; installing the other board's would leave a dark
// screen, so only ever look for this one.
#if CONFIG_SHACKCLOCK_BOARD_CROWPANEL_7_10
#define ASSET_NAME  "shackclock-1024x600.bin"
#else
#define ASSET_NAME  "shackclock.bin"
#endif
#define CHECK_S     (24 * 3600)
#define RETRY_S     (30 * 60)
#define VALID_AFTER_S 60   // a new version that runs this long is kept

static volatile fw_state_t s_state = FW_IDLE;
static volatile int s_progress;
static volatile bool s_check_req, s_install_req;
static char s_latest[32], s_url[256], s_error[64];
static SemaphoreHandle_t s_wake;

// "v1.2.3" -> 10203 (and "1.2" -> 10200); 0 for anything else, such as a local build's git hash.
static long version_num(const char *v)
{
    int a = 0, b = 0, c = 0;
    if (*v == 'v' || *v == 'V') v++;
    if (sscanf(v, "%d.%d.%d", &a, &b, &c) < 2) return 0;
    return a * 10000L + b * 100L + c;
}

static void fail(const char *why)
{
    strlcpy(s_error, why, sizeof(s_error));
    s_state = FW_FAILED;
    ESP_LOGW(TAG, "%s", why);
}

static bool check(void)
{
    s_state = FW_CHECKING;
    char *body;
    size_t len;
    int status;
    if (!http_get_status(LATEST_URL, &body, &len, &status)) {
        fail(status == 404 ? "no releases on GitHub yet" : "couldn't reach GitHub");
        return false;
    }
    cJSON *rel = cJSON_ParseWithLength(body, len);
    heap_caps_free(body);
    const cJSON *tag = cJSON_GetObjectItemCaseSensitive(rel, "tag_name");
    if (!cJSON_IsString(tag)) {
        cJSON_Delete(rel);
        fail("no release found");
        return false;
    }
    strlcpy(s_latest, tag->valuestring, sizeof(s_latest));
    s_url[0] = 0;
    const cJSON *a;
    cJSON_ArrayForEach(a, cJSON_GetObjectItemCaseSensitive(rel, "assets")) {
        const cJSON *name = cJSON_GetObjectItemCaseSensitive(a, "name");
        const cJSON *url = cJSON_GetObjectItemCaseSensitive(a, "browser_download_url");
        if (cJSON_IsString(name) && cJSON_IsString(url) && !strcmp(name->valuestring, ASSET_NAME)) {
            strlcpy(s_url, url->valuestring, sizeof(s_url));
        }
    }
    cJSON_Delete(rel);

    long have = version_num(fwupdate_running()), latest = version_num(s_latest);
    bool newer = latest > have;
    if (newer && !s_url[0]) {
        fail("release has no " ASSET_NAME);
        return false;
    }
    s_state = newer ? FW_AVAILABLE : FW_UP_TO_DATE;
    ESP_LOGI(TAG, "running %s, latest release %s%s", fwupdate_running(), s_latest, newer ? ": update available" : "");
    return true;
}

static void install(void)
{
    s_state = FW_INSTALLING;
    s_progress = 0;
    ESP_LOGI(TAG, "installing %s from %s", s_latest, s_url);
    esp_http_client_config_t http = {
        .url = s_url,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 30000,
        .buffer_size = 4096,
        .buffer_size_tx = 2048,   // GitHub redirects to a long signed download URL
        .keep_alive_enable = true,
        .user_agent = "ShackClock/1.0 (amateur radio clock)",
    };
    esp_https_ota_config_t cfg = {.http_config = &http};
    esp_https_ota_handle_t h = NULL;
    esp_err_t err = esp_https_ota_begin(&cfg, &h);
    if (err != ESP_OK) {
        fail("download failed to start");
        return;
    }
    esp_app_desc_t desc;
    if (esp_https_ota_get_img_desc(h, &desc) != ESP_OK || strcmp(desc.project_name, esp_app_get_description()->project_name)) {
        esp_https_ota_abort(h);
        fail("that file isn't ShackClock firmware");
        return;
    }
    int total = esp_https_ota_get_image_size(h);
    while ((err = esp_https_ota_perform(h)) == ESP_ERR_HTTPS_OTA_IN_PROGRESS) {
        int got = esp_https_ota_get_image_len_read(h);
        if (total > 0) s_progress = (int)(100LL * got / total);
    }
    if (err != ESP_OK || !esp_https_ota_is_complete_data_received(h)) {
        esp_https_ota_abort(h);
        fail("download interrupted");
        return;
    }
    if (esp_https_ota_finish(h) != ESP_OK) {
        fail("downloaded image didn't verify");
        return;
    }
    s_progress = 100;
    s_state = FW_REBOOTING;
    ESP_LOGI(TAG, "installed %s; restarting", desc.version);
    vTaskDelay(pdMS_TO_TICKS(2000));
    esp_restart();
}

static void fw_task(void *arg)
{
    // If this is a freshly installed version, keep it once it has run for a minute; a crash
    // before then makes the bootloader go back to the previous one.
    esp_ota_img_states_t st;
    const esp_partition_t *run = esp_ota_get_running_partition();
    bool verify = esp_ota_get_state_partition(run, &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY;
    if (verify) ESP_LOGI(TAG, "new version %s on trial", fwupdate_running());

    time_t next = 0, started = time(NULL);
    TickType_t t0 = xTaskGetTickCount();
    for (;;) {
        xSemaphoreTake(s_wake, pdMS_TO_TICKS(10 * 1000));
        if (verify && xTaskGetTickCount() - t0 >= pdMS_TO_TICKS(VALID_AFTER_S * 1000)) {
            verify = false;
            esp_ota_mark_app_valid_cancel_rollback();
            ESP_LOGI(TAG, "%s kept", fwupdate_running());
        }
        if (net_state() != NET_CONNECTED || !timesrc_clock_ok()) continue;
        if (s_install_req) {
            s_install_req = false;
            if (s_state == FW_AVAILABLE) install();
            continue;
        }
        time_t now = time(NULL);
        if (started < 1700000000) started = now;   // the clock wasn't set at boot
        // First look a couple of minutes after start-up, when the other feeds have loaded.
        bool due = s_check_req || (now - started > 120 && now >= next);
        if (!due) continue;
        s_check_req = false;
        next = now + (check() ? CHECK_S : RETRY_S);
    }
}

void fwupdate_start(void)
{
    s_wake = xSemaphoreCreateBinary();
    xTaskCreate(fw_task, "fwupdate", 8192, NULL, 2, NULL);
}

fw_state_t fwupdate_state(void) { return s_state; }
const char *fwupdate_running(void) { return esp_app_get_description()->version; }
const char *fwupdate_latest(void) { return s_latest; }
int fwupdate_progress(void) { return s_progress; }
const char *fwupdate_error(void) { return s_error; }

void fwupdate_check_now(void)
{
    s_check_req = true;
    if (s_wake) xSemaphoreGive(s_wake);
}

void fwupdate_install(void)
{
    if (s_state != FW_AVAILABLE) return;
    s_install_req = true;
    if (s_wake) xSemaphoreGive(s_wake);
}
