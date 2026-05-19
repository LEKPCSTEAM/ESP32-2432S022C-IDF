#include "CST820.h"
#include "soc/gpio_num.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include <cstdio>
#include <cstring>

#define LGFX_USE_V1
#include <LovyanGFX.hpp>
#include "claude_icon.h"

#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "cJSON.h"
#include "driver/uart.h"

// ── Config ────────────────────────────────────────────────────────────────────
#define WIFI_SSID          ".@RoboQ"
#define WIFI_PASS          "tabsoft!"
#define WIFI_CONNECTED_BIT BIT0

#define API_URL            "https://api.anthropic.com/api/oauth/usage"
#define FETCH_INTERVAL_S   60   // 1 minutes

#define TOKEN_MAX_LEN      300
#define NVS_NS             "claude"
#define NVS_KEY_TOKEN      "token"

#define I2C_SDA GPIO_NUM_21
#define I2C_SCL GPIO_NUM_22

static const char *TAG = "claude";

// ── LGFX ──────────────────────────────────────────────────────────────────────
CST820 touch(I2C_SDA, I2C_SCL, GPIO_NUM_NC, GPIO_NUM_NC);

class LGFX : public lgfx::LGFX_Device {
  lgfx::Panel_ST7789  _panel_instance;
  lgfx::Bus_Parallel8 _bus_instance;
public:
  LGFX(void) {
    {
      auto cfg = _bus_instance.config();
      cfg.freq_write = 25000000;
      cfg.pin_wr = 4;  cfg.pin_rd = 2;  cfg.pin_rs = 16;
      cfg.pin_d0 = 15; cfg.pin_d1 = 13; cfg.pin_d2 = 12; cfg.pin_d3 = 14;
      cfg.pin_d4 = 27; cfg.pin_d5 = 25; cfg.pin_d6 = 33; cfg.pin_d7 = 32;
      _bus_instance.config(cfg);
      _panel_instance.setBus(&_bus_instance);
    }
    {
      auto cfg = _panel_instance.config();
      cfg.pin_cs = 17; cfg.pin_rst = -1; cfg.pin_busy = -1;
      cfg.panel_width = 240; cfg.panel_height = 320;
      cfg.offset_x = 0; cfg.offset_y = 0; cfg.offset_rotation = 0;
      cfg.readable = false; cfg.invert = false;
      cfg.rgb_order = false; cfg.dlen_16bit = false; cfg.bus_shared = true;
      _panel_instance.config(cfg);
    }
    setPanel(&_panel_instance);
  }
};

static LGFX tft;

// ── Colors ────────────────────────────────────────────────────────────────────
static const uint32_t C_BG      = 0x1A1A1A;
static const uint32_t C_CARD    = 0x2C2926;
static const uint32_t C_ORANGE  = 0xDE7356;
static const uint32_t C_BAR_BG  = 0x4A4540;
static const uint32_t C_SUBTEXT = 0x9A9088;
static const uint32_t C_DIVIDER = 0x3A3530;
static const uint32_t C_GREEN   = 0x4DB364;
static const uint32_t C_RED     = 0xE05252;
static const uint32_t C_YELLOW  = 0xE0B842;

#define CR(c) (((c)>>16)&0xFF)
#define CG(c) (((c)>>8)&0xFF)
#define CB(c) ((c)&0xFF)
#define COL(c) tft.color888(CR(c), CG(c), CB(c))

// ── State ─────────────────────────────────────────────────────────────────────
static EventGroupHandle_t s_wifi_eg;
static SemaphoreHandle_t  s_data_mtx;
static TaskHandle_t       s_fetch_task_handle = NULL;

struct UsageData {
    int  session_pct  = 0;
    int  weekly_pct   = 0;
    int  design_pct   = 0;
    char session_reset[24] = "--:--";
    char weekly_reset[24]  = "--:--";
    bool valid = false;
};

static UsageData s_usage;
static char      s_token[TOKEN_MAX_LEN] = "";
static bool          s_wifi_ok  = false;
static bool          s_fetching = false;
static int           s_next_fetch_s = 0;
static volatile uint32_t s_data_version = 0;

// ── NVS ───────────────────────────────────────────────────────────────────────
static void nvs_load_token() {
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        size_t len = TOKEN_MAX_LEN;
        nvs_get_str(h, NVS_KEY_TOKEN, s_token, &len);
        nvs_close(h);
        ESP_LOGI(TAG, "Token loaded (len=%d)", (int)strlen(s_token));
    }
}

static void nvs_save_token(const char *tok) {
    strncpy(s_token, tok, TOKEN_MAX_LEN - 1);
    s_token[TOKEN_MAX_LEN - 1] = '\0';
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_str(h, NVS_KEY_TOKEN, s_token);
        nvs_commit(h);
        nvs_close(h);
        ESP_LOGI(TAG, "Token saved");
    }
}

// ── WiFi ──────────────────────────────────────────────────────────────────────
static void wifi_event_handler(void *arg, esp_event_base_t base,
                               int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        s_wifi_ok = false;
        esp_wifi_connect();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        s_wifi_ok = true;
        xEventGroupSetBits(s_wifi_eg, WIFI_CONNECTED_BIT);
        ESP_LOGI(TAG, "WiFi connected");
    }
}

static void wifi_init() {
    s_wifi_eg = xEventGroupCreate();
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    esp_event_handler_instance_t h1, h2;
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event_handler, NULL, &h1));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event_handler, NULL, &h2));

    wifi_config_t wcfg = {};
    strncpy((char *)wcfg.sta.ssid,     WIFI_SSID, sizeof(wcfg.sta.ssid) - 1);
    strncpy((char *)wcfg.sta.password, WIFI_PASS, sizeof(wcfg.sta.password) - 1);

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wcfg));
    ESP_ERROR_CHECK(esp_wifi_start());
}

// ── HTTP / fetch ──────────────────────────────────────────────────────────────
static char s_http_buf[4096];
static int  s_http_len = 0;

static esp_err_t http_event_cb(esp_http_client_event_t *evt) {
    switch (evt->event_id) {
        case HTTP_EVENT_ON_DATA:
            if (s_http_len + evt->data_len < (int)sizeof(s_http_buf) - 1) {
                memcpy(s_http_buf + s_http_len, evt->data, evt->data_len);
                s_http_len += evt->data_len;
            }
            break;
        case HTTP_EVENT_ON_FINISH:
            s_http_buf[s_http_len] = '\0';
            break;
        default:
            break;
    }
    return ESP_OK;
}

static void parse_reset_time(const char *iso, char *out, int len) {
    // "2026-05-19T08:09:59.915380+00:00" -> "15:09" (UTC+7)
    const char *t = strchr(iso, 'T');
    if (t && strlen(t) >= 6) {
        char hh[3] = {t[1], t[2], '\0'};
        char mm[3] = {t[4], t[5], '\0'};
        int h = atoi(hh) + 7;
        if (h >= 24) h -= 24;
        snprintf(out, len, "%02d:%s", h, mm);
    } else {
        strncpy(out, iso, len - 1);
    }
}

static bool fetch_usage() {
    if (!s_wifi_ok || s_token[0] == '\0') return false;

    s_http_len = 0;
    memset(s_http_buf, 0, sizeof(s_http_buf));

    char auth[TOKEN_MAX_LEN + 8];
    snprintf(auth, sizeof(auth), "Bearer %s", s_token);

    esp_http_client_config_t cfg = {};
    cfg.url               = API_URL;
    cfg.event_handler     = http_event_cb;
    cfg.crt_bundle_attach = esp_crt_bundle_attach;
    cfg.timeout_ms        = 10000;

    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    esp_http_client_set_header(client, "Authorization",   auth);
    esp_http_client_set_header(client, "anthropic-beta",  "oauth-2025-04-20");

    esp_err_t err    = esp_http_client_perform(client);
    int       status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);

    if (err != ESP_OK || status != 200) {
        ESP_LOGE(TAG, "HTTP err=%s status=%d", esp_err_to_name(err), status);
        return false;
    }

    cJSON *root = cJSON_Parse(s_http_buf);
    if (!root) { ESP_LOGE(TAG, "JSON parse fail"); return false; }

    UsageData ud = {};
    ud.valid = true;

    cJSON *five = cJSON_GetObjectItem(root, "five_hour");
    if (five) {
        cJSON *u = cJSON_GetObjectItem(five, "utilization");
        cJSON *r = cJSON_GetObjectItem(five, "resets_at");
        if (u) ud.session_pct = (int)u->valuedouble;
        if (r && r->valuestring)
            parse_reset_time(r->valuestring, ud.session_reset, sizeof(ud.session_reset));
    }

    cJSON *week = cJSON_GetObjectItem(root, "seven_day");
    if (week) {
        cJSON *u = cJSON_GetObjectItem(week, "utilization");
        cJSON *r = cJSON_GetObjectItem(week, "resets_at");
        if (u) ud.weekly_pct = (int)u->valuedouble;
        if (r && r->valuestring)
            parse_reset_time(r->valuestring, ud.weekly_reset, sizeof(ud.weekly_reset));
    }

    cJSON *omelette = cJSON_GetObjectItem(root, "seven_day_omelette");
    if (omelette && !cJSON_IsNull(omelette)) {
        cJSON *u = cJSON_GetObjectItem(omelette, "utilization");
        if (u) ud.design_pct = (int)u->valuedouble;
    }

    cJSON_Delete(root);

    xSemaphoreTake(s_data_mtx, portMAX_DELAY);
    s_usage = ud;
    s_data_version++;
    xSemaphoreGive(s_data_mtx);

    ESP_LOGI(TAG, "Usage: session=%d%% weekly=%d%% design=%d%%",
             ud.session_pct, ud.weekly_pct, ud.design_pct);
    return true;
}

// ── Display ───────────────────────────────────────────────────────────────────
// Portrait 240x320
// y=0-30:    header
// y=32-130:  Current Session card
// y=135-300: Weekly Limits card
// y=302-320: status bar

static void draw_bar(int x, int y, int w, int h, int pct) {
    tft.fillRoundRect(x, y, w, h, h / 2, COL(C_BAR_BG));
    if (pct > 0) {
        int fill = (w * pct) / 100;
        if (fill < h) fill = h;
        tft.fillRoundRect(x, y, fill, h, h / 2, COL(C_ORANGE));
    }
}

static void draw_usage_block(int x, int y, int w,
                             const char *label, int pct,
                             const char *reset_str)
{
    tft.setTextSize(2);
    tft.setTextColor(COL(0xFFFFFF));
    tft.setCursor(x, y);
    tft.print(label);

    char pct_str[8];
    snprintf(pct_str, sizeof(pct_str), "%d%%", pct);
    int pw = strlen(pct_str) * 12;
    tft.setCursor(x + w - pw, y);
    tft.setTextColor(COL(C_ORANGE));
    tft.print(pct_str);

    draw_bar(x, y + 20, w, 8, pct);

    tft.setTextSize(1);
    tft.setTextColor(COL(C_SUBTEXT));
    tft.setCursor(x, y + 32);
    tft.print(reset_str);
}

static void draw_screen(const UsageData &ud) {
    // Portrait 240x320 — single card
    // Landscape 320x240 — single card
    tft.fillScreen(COL(C_BG));

    // ── Header (y=0-24) ──────────────────────────────────────────────────────
    tft.setTextSize(2);
    tft.setTextColor(COL(C_ORANGE));
    tft.setCursor(8, 4);
    tft.print("Claude");

    tft.setTextSize(1);
    tft.setTextColor(COL(C_SUBTEXT));
    tft.setCursor(90, 10);
    tft.print("Usage");

    uint32_t dot_col = s_wifi_ok ? C_GREEN : C_RED;
    tft.fillCircle(310, 10, 5, COL(dot_col));

    tft.fillRect(8, 24, 304, 1, COL(C_DIVIDER));

    // ── Single card (x=8, y=27, w=304, h=192) ───────────────────────────────
    tft.fillRoundRect(8, 27, 304, 192, 8, COL(C_CARD));

    int cx = 18;   // content x
    int cw = 284;  // content width

    // — Current Session —
    tft.setTextSize(2);
    tft.setTextColor(COL(C_SUBTEXT));
    tft.setCursor(cx, 35);
    tft.print("SESSION");

    if (!ud.valid) {
        tft.setTextColor(COL(C_SUBTEXT));
        tft.setCursor(cx, 58);
        tft.print(s_token[0] == '\0' ? "No token set" : "Waiting...");
    } else {
        draw_usage_block(cx, 55, cw, "All models", ud.session_pct, ud.session_reset);
    }

    // section divider
    tft.fillRect(cx, 100, cw, 1, COL(C_DIVIDER));

    // — Weekly Limits —
    tft.setTextSize(2);
    tft.setTextColor(COL(C_SUBTEXT));
    tft.setCursor(cx, 107);
    tft.print("WEEKLY");

    if (ud.valid) {
        draw_usage_block(cx, 127, cw, "All models",    ud.weekly_pct, ud.weekly_reset);

        tft.fillRect(cx, 172, cw, 1, COL(C_DIVIDER));

        draw_usage_block(cx, 179, cw, "Design", ud.design_pct, ud.weekly_reset);
    } else {
        tft.setTextColor(COL(C_SUBTEXT));
        tft.setCursor(cx, 130);
        tft.print("---");
    }

    // ── Status bar (y=222-240) ───────────────────────────────────────────────
    tft.fillRect(8, 223, 304, 1, COL(C_DIVIDER));
    tft.fillRect(0, 224, 320, 16, COL(C_BG));

    tft.setTextSize(1);
    if (s_fetching) {
        tft.setTextColor(COL(C_YELLOW));
        tft.setCursor(12, 229);
        tft.print("Fetching...");
    } else if (!s_wifi_ok) {
        tft.setTextColor(COL(C_RED));
        tft.setCursor(12, 229);
        tft.print("WiFi: connecting...");
    } else if (s_token[0] == '\0') {
        tft.setTextColor(COL(C_SUBTEXT));
        tft.setCursor(12, 229);
        tft.print("Send token via Serial");
    } else {
        tft.setTextColor(COL(C_SUBTEXT));
        tft.setCursor(12, 229);
        char buf[32];
        snprintf(buf, sizeof(buf), "Next update: %ds", s_next_fetch_s);
        tft.print(buf);
    }
}

static void draw_status_bar() {
    tft.fillRect(0, 224, 320, 16, COL(C_BG));
    tft.setTextSize(1);
    if (s_fetching) {
        tft.setTextColor(COL(C_YELLOW));
        tft.setCursor(12, 229);
        tft.print("Fetching...");
    } else if (!s_wifi_ok) {
        tft.setTextColor(COL(C_RED));
        tft.setCursor(12, 229);
        tft.print("WiFi: connecting...");
    } else if (s_token[0] == '\0') {
        tft.setTextColor(COL(C_SUBTEXT));
        tft.setCursor(12, 229);
        tft.print("Send token via Serial");
    } else {
        tft.setTextColor(COL(C_SUBTEXT));
        tft.setCursor(12, 229);
        char buf[32];
        snprintf(buf, sizeof(buf), "Next update: %ds", s_next_fetch_s);
        tft.print(buf);
    }
}

// ── Boot logo ─────────────────────────────────────────────────────────────────
static void draw_boot_logo() {
    tft.fillScreen(COL(C_BG));

    // Center icon on 320x240 landscape screen
    int ix = (320 - CLAUDE_ICON_W) / 2;
    int iy = (240 - CLAUDE_ICON_H) / 2 - 16;

    // drawPng handles color + alpha internally
    tft.drawPng(claude_icon_png, CLAUDE_ICON_SIZE, ix, iy);

    // "Claude" label below icon
    tft.setTextSize(3);
    tft.setTextColor(COL(C_ORANGE));
    // size-3 char = 18px wide; "Claude" = 6 chars = 108px
    tft.setCursor((320 - 108) / 2, iy + CLAUDE_ICON_H + 8);
    tft.print("Claude");
}

// ── Serial task ───────────────────────────────────────────────────────────────
static void serial_task(void *arg) {
    uart_config_t ucfg;
    memset(&ucfg, 0, sizeof(ucfg));
    ucfg.baud_rate  = 115200;
    ucfg.data_bits  = UART_DATA_8_BITS;
    ucfg.parity     = UART_PARITY_DISABLE;
    ucfg.stop_bits  = UART_STOP_BITS_1;
    ucfg.flow_ctrl  = UART_HW_FLOWCTRL_DISABLE;
    ucfg.source_clk = UART_SCLK_DEFAULT;

    uart_driver_install(UART_NUM_0, 2048, 0, 0, NULL, 0);
    uart_param_config(UART_NUM_0, &ucfg);

    char    line[TOKEN_MAX_LEN + 20];
    int     pos = 0;
    uint8_t ch;

    while (true) {
        if (uart_read_bytes(UART_NUM_0, &ch, 1, pdMS_TO_TICKS(100)) > 0) {
            if (ch == '\n' || ch == '\r') {
                if (pos > 0) {
                    line[pos] = '\0';
                    if (strncmp(line, "token:", 6) == 0) {
                        nvs_save_token(line + 6);
                        ESP_LOGI(TAG, "Token updated via serial");
                        if (s_fetch_task_handle)
                            xTaskNotifyGive(s_fetch_task_handle);
                    }
                    pos = 0;
                }
            } else if (pos < (int)sizeof(line) - 1) {
                line[pos++] = (char)ch;
            }
        }
    }
}

// ── Fetch task ────────────────────────────────────────────────────────────────
static void fetch_task(void *arg) {
    xEventGroupWaitBits(s_wifi_eg, WIFI_CONNECTED_BIT, false, true, portMAX_DELAY);

    while (true) {
        s_fetching     = true;
        s_next_fetch_s = 0;
        fetch_usage();
        s_fetching     = false;
        s_next_fetch_s = FETCH_INTERVAL_S;

        for (int i = FETCH_INTERVAL_S; i > 0; i--) {
            s_next_fetch_s = i;
            // ถ้ามี notify (token ใหม่) ให้ดึงทันที
            if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000)) > 0) break;
        }
    }
}

// ── app_main ──────────────────────────────────────────────────────────────────
extern "C" void app_main()
{
    // NVS
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }
    nvs_load_token();

    s_data_mtx = xSemaphoreCreateMutex();

    // Display — boot logo with fade-in
    touch.begin();
    tft.init();
    tft.setRotation(1);
    tft.setBrightness(0);
    draw_boot_logo();
    for (int b = 0; b <= 220; b += 4) {
        tft.setBrightness(b);
        vTaskDelay(pdMS_TO_TICKS(12));  // ~660ms total fade
    }
    vTaskDelay(pdMS_TO_TICKS(800));     // hold logo 0.8s
    draw_screen(s_usage);

    // WiFi
    wifi_init();

    // Tasks
    xTaskCreate(serial_task, "serial", 4096,  NULL, 5, NULL);
    xTaskCreate(fetch_task,  "fetch",  12288, NULL, 4, &s_fetch_task_handle);

    // Main loop: full redraw only on data/WiFi change, status bar every second
    uint32_t last_version  = UINT32_MAX;
    bool     last_wifi     = false;
    bool     touch_pending = false;

    while (true) {
        // Touch check
        uint16_t tx, ty; uint8_t gesture;
        if (touch.getTouch(&tx, &ty, &gesture) && !touch_pending) {
            touch_pending = true;
            if (s_fetch_task_handle)
                xTaskNotifyGive(s_fetch_task_handle);
        } else if (!touch.getTouch(&tx, &ty, &gesture)) {
            touch_pending = false;
        }

        UsageData ud;
        xSemaphoreTake(s_data_mtx, portMAX_DELAY);
        ud = s_usage;
        uint32_t ver = s_data_version;
        xSemaphoreGive(s_data_mtx);

        bool wifi = s_wifi_ok;
        if (ver != last_version || wifi != last_wifi) {
            draw_screen(ud);
            last_version = ver;
            last_wifi    = wifi;
        } else {
            draw_status_bar();
        }

        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
