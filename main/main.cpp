#include "esp_log.h"
#include <cstdio>
#include "CST820.h"
#include "soc/gpio_num.h"
#include "freertos/FreeRTOS.h"
#include "esp_littlefs.h"

static const char *TAG = "app";

static void mount_littlefs() {
    esp_vfs_littlefs_conf_t conf = {
        .base_path = "/lfs",
        .partition_label = "storage",
        .format_if_mount_failed = true,
        .dont_mount = false,
    };
    esp_err_t err = esp_vfs_littlefs_register(&conf);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "littlefs mount failed: %s", esp_err_to_name(err));
        return;
    }
    size_t total = 0, used = 0;
    esp_littlefs_info(conf.partition_label, &total, &used);
    ESP_LOGI(TAG, "littlefs mounted: %u/%u bytes used", (unsigned)used, (unsigned)total);
}

static uint32_t bump_boot_count() {
    uint32_t n = 0;
    FILE *f = fopen("/lfs/boot.cnt", "rb");
    if (f) { fread(&n, sizeof(n), 1, f); fclose(f); }
    n++;
    f = fopen("/lfs/boot.cnt", "wb");
    if (f) { fwrite(&n, sizeof(n), 1, f); fclose(f); }
    return n;
}

#define LGFX_USE_V1
#include <LovyanGFX.hpp>

#define I2C_SDA GPIO_NUM_21
#define I2C_SCL GPIO_NUM_22

CST820 touch(I2C_SDA, I2C_SCL, GPIO_NUM_NC, GPIO_NUM_NC);

class LGFX : public lgfx::LGFX_Device {

  lgfx::Panel_ST7789 _panel_instance; // ST7789UI
  lgfx::Bus_Parallel8 _bus_instance;  // MCU8080 8B

public:
  LGFX(void) {
    {
      auto cfg = _bus_instance.config();
      cfg.freq_write = 25000000;
      cfg.pin_wr = 4;
      cfg.pin_rd = 2;
      cfg.pin_rs = 16;

      cfg.pin_d0 = 15;
      cfg.pin_d1 = 13;
      cfg.pin_d2 = 12;
      cfg.pin_d3 = 14;
      cfg.pin_d4 = 27;
      cfg.pin_d5 = 25;
      cfg.pin_d6 = 33;
      cfg.pin_d7 = 32;

      _bus_instance.config(cfg);
      _panel_instance.setBus(&_bus_instance);
    }

    {
      auto cfg = _panel_instance.config();

      cfg.pin_cs = 17;
      cfg.pin_rst = -1;
      cfg.pin_busy = -1;

      cfg.panel_width = 240;
      cfg.panel_height = 320;
      cfg.offset_x = 0;
      cfg.offset_y = 0;
      cfg.offset_rotation = 0;
      // cfg.dummy_read_pixel = 8;
      // cfg.dummy_read_bits = 1;
      cfg.readable = false;
      cfg.invert = false;
      cfg.rgb_order = false;
      cfg.dlen_16bit = false;
      cfg.bus_shared = true;

      _panel_instance.config(cfg);
    }

    setPanel(&_panel_instance);
  }
};

static LGFX tft; // declare display variable


extern "C" void app_main()
{
    mount_littlefs();
    uint32_t boots = bump_boot_count();

    char hello[128] = {0};
    FILE *f = fopen("/lfs/hello.txt", "r");
    if (f) {
        size_t n = fread(hello, 1, sizeof(hello) - 1, f);
        hello[n] = 0;
        fclose(f);
    } else {
        snprintf(hello, sizeof(hello), "(hello.txt not found)");
    }

    touch.begin();

    tft.init();
    tft.setRotation(0);
    tft.setBrightness(255);
    tft.fillScreen(TFT_BLACK);

    tft.setTextColor(TFT_WHITE, TFT_BLACK);
    tft.setTextSize(2);
    tft.setCursor(10, 10);
    tft.printf("Boot #%lu\n", (unsigned long)boots);

    tft.setTextSize(1);
    tft.setCursor(10, 40);
    tft.setTextColor(TFT_GREEN);
    tft.println(hello);

    tft.drawRect(10, 90, 220, 40, TFT_CYAN);
    tft.setCursor(20, 100);
    tft.setTextSize(2);
    tft.setTextColor(TFT_YELLOW);
    tft.println("Touch the screen");

    while(true) {
        uint8_t gesture;
        uint16_t touchX, touchY;

        bool touched = touch.getTouch(&touchX, &touchY, &gesture);

        if (touched) {
            tft.fillCircle(touchX, touchY, 5, TFT_GREEN);
            tft.setCursor(10, 280);
            tft.setTextColor(TFT_WHITE, TFT_BLACK);
            tft.printf("X:%3d Y:%3d G:%d ", touchX, touchY, gesture);
        }

        vTaskDelay(20 / portTICK_PERIOD_MS);
    }
}
