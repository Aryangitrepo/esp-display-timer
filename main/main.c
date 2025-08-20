#include <stdio.h>
#include <string.h>
#include "esp_log.h"
#include "nvs_flash.h"
#include "esp_netif.h"
#include "esp_event.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/i2c_master.h"
#include "ssd1306.h"
#include "font_latin_8x8.h"
#include "esp_sntp.h"
#include <time.h>

#define I2C_SCL_PIN 22
#define I2C_SDA_PIN 21
#define I2C_PORT    I2C_NUM_0
#define OLED_ADDR   0x3C

#define WIFI_SSID     "Optilink" //add name
#define WIFI_PASSWORD "aryan0011" //add password

#define TIMEZONE "IST-5:30"

static const char *TAG = "India_Clock";

static i2c_master_bus_handle_t bus_handle;
static ssd1306_handle_t oled;

static void wifi_event_handler(void* arg, esp_event_base_t event_base,
                             int32_t event_id, void* event_data)
{
    if (event_base == WIFI_EVENT) {
        switch(event_id) {
            case WIFI_EVENT_STA_START:
                ESP_LOGI(TAG, "WiFi connecting...");
                esp_wifi_connect();
                break;
            case WIFI_EVENT_STA_CONNECTED:
                ESP_LOGI(TAG, "WiFi connected");
                break;
            case WIFI_EVENT_STA_DISCONNECTED:
                ESP_LOGI(TAG, "WiFi disconnected, retrying...");
                esp_wifi_connect();
                break;
            default:
                break;
        }
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t* event = (ip_event_got_ip_t*) event_data;
        ESP_LOGI(TAG, "Got IP: " IPSTR, IP2STR(&event->ip_info.ip));
    }
}

static void wifi_init_sta(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL));

    wifi_config_t wifi_config = {
        .sta = {
            .ssid = WIFI_SSID,
            .password = WIFI_PASSWORD,
            .threshold.authmode = WIFI_AUTH_WPA2_PSK,
            .pmf_cfg = {
                .capable = true,
                .required = false
            }
        },
    };

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(ESP_IF_WIFI_STA, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());
}

static void init_oled(void)
{
    i2c_master_bus_config_t bus_cfg = {
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .i2c_port = I2C_PORT,
        .scl_io_num = I2C_SCL_PIN,
        .sda_io_num = I2C_SDA_PIN,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true
    };

    ESP_ERROR_CHECK(i2c_new_master_bus(&bus_cfg, &bus_handle));

    ssd1306_config_t oled_cfg = {
        .i2c_address = OLED_ADDR,
        .i2c_clock_speed = 400000,
        .panel_size = SSD1306_PANEL_128x64,
        .offset_x = 0,
        .flip_enabled = false,
        .display_enabled = true
    };

    ESP_ERROR_CHECK(ssd1306_init(bus_handle, &oled_cfg, &oled));
    ssd1306_clear_display(oled, false);
    ESP_LOGI(TAG, "OLED initialized");
}

static void initialize_sntp(void)
{
    ESP_LOGI(TAG, "Initializing SNTP");
    esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
    esp_sntp_setservername(0, "pool.ntp.org");
    esp_sntp_setservername(1, "time.nist.gov");
    esp_sntp_setservername(2, "time.google.com");
    esp_sntp_set_sync_interval(3600 * 1000);
    esp_sntp_init();
}

static void set_timezone(void)
{
    setenv("TZ", TIMEZONE, 1);
    tzset();
}

static void wait_for_time_sync(void)
{
    char time_str[64];
    time_t now;
    struct tm timeinfo;
    int retry = 0;
    const int max_retry = 15;

    while (retry < max_retry) {
        time(&now);
        localtime_r(&now, &timeinfo);

        if (timeinfo.tm_year > (2023 - 1900)) {
            strftime(time_str, sizeof(time_str), "%Y-%m-%d %H:%M:%S", &timeinfo);
            ESP_LOGI(TAG, "Time synchronized: %s", time_str);

            ssd1306_clear_display(oled, false);
            ssd1306_display_text(oled, 1, "Time Synced!", false);
            vTaskDelay(2000 / portTICK_PERIOD_MS);
            return;
        }

        ESP_LOGI(TAG, "Waiting for time sync... (%d/%d)", retry + 1, max_retry);

        char status[32];
        snprintf(status, sizeof(status), "Syncing %d/%d", retry + 1, max_retry);
        ssd1306_clear_display(oled, false);
        ssd1306_display_text(oled, 1, "Connecting to", false);
        ssd1306_display_text(oled, 2, "NTP Server...", false);
        ssd1306_display_text(oled, 4, status, false);
        
        vTaskDelay(2000 / portTICK_PERIOD_MS);
        retry++;
    }

    ESP_LOGE(TAG, "Failed to synchronize time");
    ssd1306_clear_display(oled, false);
    ssd1306_display_text(oled, 2, "Sync Failed!", false);
    ssd1306_display_text(oled, 4, "Check Connection", false);
    vTaskDelay(3000 / portTICK_PERIOD_MS);
}

static void update_display(void)
{
    ssd1306_clear_display(oled, false);
    time_t now;
    struct tm timeinfo;
    char time_str[16];
    char date_str[16];

    time(&now);
    localtime_r(&now, &timeinfo);

    strftime(time_str, sizeof(time_str), "%H:%M:%S", &timeinfo); 
    strftime(date_str, sizeof(date_str), "%a %d %b %Y", &timeinfo); 

    ssd1306_display_text(oled, 0, time_str, false);  
    ssd1306_display_text(oled, 2, date_str, false);  
    
}

void app_main(void)
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    init_oled();
    ssd1306_display_text(oled, 2, "Starting...", false);
    vTaskDelay(1000 / portTICK_PERIOD_MS);

    wifi_init_sta();

    initialize_sntp();
    set_timezone();

    wait_for_time_sync();

    while (1) {
        update_display();
        vTaskDelay(1000 / portTICK_PERIOD_MS);
    }
}