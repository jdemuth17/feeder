#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "feeding_sequence.h"
#include "motor_control.h"
#include "buzzer_control.h"
#include "app_config.h"
#include "mqtt_service.h"
#include "protocol_limits.h"
#include <time.h>

static const char *TAG = "FeedingSequence";
static SemaphoreHandle_t s_operation_mutex;

#define FEED_COMMAND_ID_MAX 41

typedef struct {
    int duration_ms;
    int chime_count;
    int chime_duration_ms;
    int chime_lead_ms;
    bool manual;
    char status[32];
    char command_id[FEED_COMMAND_ID_MAX];
} feed_task_args_t;

typedef struct {
    float volume;
    int duration_ms;
    int chime_count;
} chime_task_args_t;

static void copy_text(char *dest, size_t dest_len, const char *src)
{
    if (dest_len == 0) {
        return;
    }
    dest[0] = '\0';
    if (src == NULL) {
        return;
    }
    strncpy(dest, src, dest_len - 1);
    dest[dest_len - 1] = '\0';
}

void feeding_sequence_publish_log(bool success, const char *status, bool manual, const char *command_id)
{
    char log_json[320];
    const char *safe_status = status != NULL ? status : "";
    if (command_id != NULL && command_id[0] != '\0') {
        snprintf(log_json, sizeof(log_json),
            "{\"action\":\"feed_result\",\"id\":\"%s\",\"timestamp\":%ld,\"success\":%s,\"status\":\"%s\",\"manual\":%s}",
            command_id,
            (long)time(NULL),
            success ? "true" : "false",
            safe_status,
            manual ? "true" : "false");
    } else {
        snprintf(log_json, sizeof(log_json),
            "{\"action\":\"feed_result\",\"timestamp\":%ld,\"success\":%s,\"status\":\"%s\",\"manual\":%s}",
            (long)time(NULL),
            success ? "true" : "false",
            safe_status,
            manual ? "true" : "false");
    }
    extern char g_device_id[];
    mqtt_service_publish_log(g_device_id, log_json);
}

static void feed_task(void *arg)
{
    feed_task_args_t *task_args = (feed_task_args_t *)arg;
    int count = task_args->chime_count;

    for (int i = 0; i < count; ++i) {
        buzzer_control_play(CHIME_DEFAULT_VOLUME, task_args->chime_duration_ms);
        if (i + 1 < count) {
            vTaskDelay(pdMS_TO_TICKS(FEEDING_SEQUENCE_PAUSE_MS));
        }
    }

    if (task_args->chime_lead_ms > 0) {
        vTaskDelay(pdMS_TO_TICKS(task_args->chime_lead_ms));
    }

    motor_control_rotate(task_args->duration_ms);
    xSemaphoreGive(s_operation_mutex);
    feeding_sequence_publish_log(true, task_args->status, task_args->manual, task_args->command_id);
    free(task_args);
    vTaskDelete(NULL);
}

static void chime_task(void *arg)
{
    chime_task_args_t *task_args = (chime_task_args_t *)arg;
    int count = task_args->chime_count;
    for (int i = 0; i < count; ++i) {
        buzzer_control_play(task_args->volume, task_args->duration_ms);
        if (i + 1 < count) {
            vTaskDelay(pdMS_TO_TICKS(FEEDING_SEQUENCE_PAUSE_MS));
        }
    }
    xSemaphoreGive(s_operation_mutex);
    free(task_args);
    vTaskDelete(NULL);
}

esp_err_t feeding_sequence_init(void)
{
    if (s_operation_mutex == NULL) {
        s_operation_mutex = xSemaphoreCreateBinary();
        if (s_operation_mutex == NULL) {
            return ESP_ERR_NO_MEM;
        }
        xSemaphoreGive(s_operation_mutex);
    }

    esp_err_t err = motor_control_init();
    if (err != ESP_OK) {
        return err;
    }
    return buzzer_control_init();
}

esp_err_t feeding_sequence_start_full(
    int duration_ms,
    int chime_count,
    int chime_duration_ms,
    int chime_lead_ms,
    bool manual,
    const char *status,
    const char *command_id)
{
    duration_ms = feeder_clamp_duration_ms(duration_ms);
    chime_count = feeder_clamp_feed_chime_count(chime_count);
    chime_duration_ms = feeder_clamp_chime_duration_ms(chime_duration_ms, FEEDING_SEQUENCE_CHIME_DURATION_MS);
    chime_lead_ms = feeder_clamp_chime_lead_ms(chime_lead_ms);

    if (xSemaphoreTake(s_operation_mutex, 0) != pdTRUE) {
        ESP_LOGW(TAG, "Ignoring feed command because another operation is in progress");
        return ESP_ERR_INVALID_STATE;
    }

    feed_task_args_t *task_args = calloc(1, sizeof(feed_task_args_t));
    if (task_args == NULL) {
        xSemaphoreGive(s_operation_mutex);
        return ESP_ERR_NO_MEM;
    }

    task_args->duration_ms = duration_ms;
    task_args->chime_count = chime_count;
    task_args->chime_duration_ms = chime_duration_ms;
    task_args->chime_lead_ms = chime_lead_ms;
    task_args->manual = manual;
    copy_text(task_args->status, sizeof(task_args->status), status != NULL ? status : "feed");
    copy_text(task_args->command_id, sizeof(task_args->command_id), command_id);
    if (xTaskCreate(feed_task, "feed_task", 6144, task_args, 5, NULL) != pdPASS) {
        free(task_args);
        xSemaphoreGive(s_operation_mutex);
        return ESP_FAIL;
    }

    return ESP_OK;
}

esp_err_t feeding_sequence_start_ex(int duration_ms, int chime_lead_ms)
{
    return feeding_sequence_start_full(duration_ms,
                                       FEEDING_SEQUENCE_CHIME_COUNT,
                                       FEEDING_SEQUENCE_CHIME_DURATION_MS,
                                       chime_lead_ms,
                                       false,
                                       "feed",
                                       NULL);
}

esp_err_t feeding_sequence_start(int duration_ms)
{
    return feeding_sequence_start_full(duration_ms,
                                       FEEDING_SEQUENCE_CHIME_COUNT,
                                       FEEDING_SEQUENCE_CHIME_DURATION_MS,
                                       0,
                                       false,
                                       "fallback feed",
                                       NULL);
}

esp_err_t feeding_sequence_play_chime_burst(float volume, int chime_count, int chime_duration_ms)
{
    chime_count = feeder_clamp_chime_command_count(chime_count);
    if (chime_count == 0) {
        return ESP_OK;
    }
    chime_duration_ms = feeder_clamp_chime_duration_ms(chime_duration_ms, CHIME_DURATION_MS);
    if (volume <= 0.0f) {
        volume = CHIME_DEFAULT_VOLUME;
    }

    if (xSemaphoreTake(s_operation_mutex, 0) != pdTRUE) {
        ESP_LOGW(TAG, "Ignoring chime command because another operation is in progress");
        return ESP_ERR_INVALID_STATE;
    }

    chime_task_args_t *task_args = calloc(1, sizeof(chime_task_args_t));
    if (task_args == NULL) {
        xSemaphoreGive(s_operation_mutex);
        return ESP_ERR_NO_MEM;
    }

    task_args->volume = volume;
    task_args->duration_ms = chime_duration_ms;
    task_args->chime_count = chime_count;
    if (xTaskCreate(chime_task, "chime_task", 3072, task_args, 5, NULL) != pdPASS) {
        free(task_args);
        xSemaphoreGive(s_operation_mutex);
        return ESP_FAIL;
    }

    return ESP_OK;
}

esp_err_t feeding_sequence_play_chime(float volume, int duration_ms)
{
    return feeding_sequence_play_chime_burst(volume, 1, duration_ms);
}

bool feeding_sequence_is_busy(void)
{
    if (s_operation_mutex == NULL) {
        return false;
    }

    if (xSemaphoreTake(s_operation_mutex, 0) == pdTRUE) {
        xSemaphoreGive(s_operation_mutex);
        return false;
    }

    return true;
}
