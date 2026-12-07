#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_system.h"
#include "nvs_flash.h"
#include "app_config.h"
#include "ble_provisioning.h"
#include "buzzer_control.h"
#include "device_identity.h"
#include "fallback_scheduler.h"
#include "feeding_sequence.h"
#include "mqtt_service.h"
#include "schedule_manager.h"
#include "provisioning_store.h"
#include "wifi_manager.h"
#include "time_store.h"
#include "driver/gpio.h"

#define BOOT_BUTTON_GPIO        GPIO_NUM_0
#define BOOT_BUTTON_HOLD_MS     5000
#define BOOT_BUTTON_POLL_MS     100

static const char *TAG = "UniversalFeeder";
char g_device_id[FEEDER_DEVICE_ID_MAX_LEN] = {0};
static bool s_mqtt_started;

static void on_ip_address_changed(const char *ip_address)
{
    if (ip_address == NULL || ip_address[0] == '\0') {
        return;
    }
    ESP_LOGI(TAG, "IP address update: %s", ip_address);
    esp_err_t err = ble_provisioning_set_ip_address(ip_address);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to persist IP %s: %s", ip_address, esp_err_to_name(err));
    }

    if (!s_mqtt_started && strcmp(ip_address, FEEDER_IP_ADDRESS_UNASSIGNED) != 0) {
        err = mqtt_service_start(g_device_id);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "MQTT start failed: %s", esp_err_to_name(err));
            return;
        }
        s_mqtt_started = true;
    }
}

static void on_credentials_received(const feeder_wifi_credentials_t *credentials)
{
    if (credentials == NULL) {
        return;
    }
    ESP_LOGI(TAG, "Provisioning received for SSID '%s'", credentials->ssid);
    esp_err_t err = wifi_manager_connect(credentials);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Wi-Fi connect failed: %s", esp_err_to_name(err));
    }
}

static void require_ok(esp_err_t err, const char *what)
{
    if (err == ESP_OK) {
        return;
    }
    ESP_LOGE(TAG, "%s failed: %s; restarting in 3s", what, esp_err_to_name(err));
    vTaskDelay(pdMS_TO_TICKS(3000));
    esp_restart();
}

// Holds the BOOT button (GPIO0) low for >= 5s to wipe Wi-Fi credentials and
// reboot into BLE provisioning mode. Lets users recover a feeder that lost
// the network or moved homes without needing MQTT connectivity.
static void boot_button_task(void *arg)
{
    (void)arg;
    gpio_config_t io_conf = {
        .pin_bit_mask = (1ULL << BOOT_BUTTON_GPIO),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&io_conf);

    int held_ms = 0;
    while (true) {
        int level = gpio_get_level(BOOT_BUTTON_GPIO);
        if (level == 0) {
            held_ms += BOOT_BUTTON_POLL_MS;
            if (held_ms == 1000) {
                ESP_LOGW(TAG, "BOOT button held; hold 5s total to factory-reset Wi-Fi");
            }
            if (held_ms >= BOOT_BUTTON_HOLD_MS) {
                ESP_LOGW(TAG, "BOOT button held %d ms; clearing credentials and restarting", held_ms);
                buzzer_control_play(CHIME_DEFAULT_VOLUME, 400);
                provisioning_store_clear_credentials();
                vTaskDelay(pdMS_TO_TICKS(300));
                esp_restart();
            }
        } else {
            held_ms = 0;
        }
        vTaskDelay(pdMS_TO_TICKS(BOOT_BUTTON_POLL_MS));
    }
}

void app_main(void)
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    feeder_wifi_credentials_t credentials = {0};
    char ip_address[FEEDER_IP_ADDRESS_MAX_LEN] = {0};

    require_ok(device_identity_get(g_device_id, sizeof(g_device_id)), "device identity");
    time_store_restore(); // Restore last known time before schedule task starts
    if (provisioning_store_load_credentials(&credentials) != ESP_OK) {
        ESP_LOGE(TAG, "Credential load failed; entering provisioning");
        memset(&credentials, 0, sizeof(credentials));
    }
    if (provisioning_store_load_ip_address(ip_address, sizeof(ip_address)) != ESP_OK) {
        ip_address[0] = '\0';
    }
    require_ok(wifi_manager_init(on_ip_address_changed), "wifi init");
    require_ok(feeding_sequence_init(), "feeding sequence");
    require_ok(fallback_scheduler_init(), "fallback scheduler");
    require_ok(schedule_manager_init(), "schedule manager");
    require_ok(mqtt_service_init(), "mqtt init");

    ESP_LOGI(TAG, "UniversalFeeder ESP-IDF Firmware");
    ESP_LOGI(TAG, "Device: %s (%s)", DEVICE_NAME_PREFIX, g_device_id);
    ESP_LOGI(TAG, "BLE Service UUID: %s", BLE_SERVICE_UUID);
    ESP_LOGI(TAG, "MQTT Topic Pattern: %s{feederId}%s", MQTT_TOPIC_PREFIX, MQTT_TOPIC_SUFFIX);

    if (credentials.is_configured) {
        ESP_LOGI(TAG, "Stored Wi-Fi credentials found for SSID '%s'", credentials.ssid);
        ESP_LOGI(TAG, "Last known IP: %s", ip_address);
        esp_err_t connect_err = wifi_manager_connect(&credentials);
        if (connect_err != ESP_OK) {
            ESP_LOGE(TAG, "Stored Wi-Fi connect failed: %s", esp_err_to_name(connect_err));
        }
    } else {
        ESP_LOGI(TAG, "No Wi-Fi credentials stored; entering provisioning mode");
    }

    ret = ble_provisioning_start(&credentials, ip_address, g_device_id, on_credentials_received);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "BLE provisioning startup failed: %s; restarting in 3s", esp_err_to_name(ret));
        vTaskDelay(pdMS_TO_TICKS(3000));
        esp_restart();
    }

    ESP_LOGI(TAG, "Firmware initialization complete");

    // Quick audible boot confirmation so users can tell the device powered up
    // and finished initialization without needing to open the app.
    buzzer_control_play(CHIME_DEFAULT_VOLUME, 120);

    xTaskCreate(boot_button_task, "boot_btn", 2048, NULL, 4, NULL);

    while (1) {
        vTaskDelay(pdMS_TO_TICKS(10000));
    }
}
