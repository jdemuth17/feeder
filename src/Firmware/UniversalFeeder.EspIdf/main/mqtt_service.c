#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include "cJSON.h"
#include "esp_event.h"
#include "esp_crt_bundle.h"
#include "esp_log.h"
#include "mqtt_client.h"
#include "fallback_scheduler.h"
#include "mqtt_service.h"
#include "feeding_sequence.h"
#include "schedule_manager.h"
#include "app_config.h"
#include "log_store.h"
#include "provisioning_store.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"

static const char *TAG = "MqttService";

#define MQTT_WORK_QUEUE_LEN 4
#define MQTT_NACK_QUEUE_LEN 4
#define MQTT_WORK_MAX_PAYLOAD 8192
#define COMMAND_ID_MAX 41

static esp_mqtt_client_handle_t s_client;
static char s_topic[64] = {0};
static char s_log_topic[64] = {0};
static char s_schedule_topic[64] = {0};
static char s_device_id_local[FEEDER_DEVICE_ID_MAX_LEN] = {0};

static QueueHandle_t s_work_queue;
static QueueHandle_t s_nack_queue;
static TaskHandle_t s_worker;

typedef struct {
    uint8_t kind;
    char command_id[COMMAND_ID_MAX];
} mqtt_nack_t;

typedef struct {
    uint8_t kind;
    size_t len;
    char *data;
} mqtt_work_t;

static void copy_command_id(cJSON *root, char *out, size_t out_len)
{
    if (out_len == 0) {
        return;
    }
    out[0] = '\0';
    cJSON *id = cJSON_GetObjectItemCaseSensitive(root, "id");
    if (!cJSON_IsString(id) || id->valuestring == NULL) {
        return;
    }
    size_t j = 0;
    for (const char *p = id->valuestring; *p != '\0' && j + 1 < out_len; ++p) {
        char c = *p;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-') {
            out[j++] = c;
        }
    }
    out[j] = '\0';
}

static void handle_command(const char *payload, size_t payload_len)
{
    cJSON *root = cJSON_ParseWithLength(payload, payload_len);
    if (root == NULL) {
        ESP_LOGW(TAG, "Ignoring invalid MQTT payload");
        return;
    }

    cJSON *action = cJSON_GetObjectItemCaseSensitive(root, "action");
    if (!cJSON_IsString(action) || action->valuestring == NULL) {
        ESP_LOGW(TAG, "Ignoring MQTT payload without action");
        cJSON_Delete(root);
        return;
    }

    if (strcmp(action->valuestring, "feed") == 0) {
        char command_id[COMMAND_ID_MAX];
        copy_command_id(root, command_id, sizeof(command_id));
        cJSON *duration = cJSON_GetObjectItemCaseSensitive(root, "ms");
        int duration_ms = cJSON_IsNumber(duration) ? duration->valueint : FEEDER_DEFAULT_DURATION_MS;
        cJSON *jcc = cJSON_GetObjectItemCaseSensitive(root, "chime_count");
        cJSON *jcd = cJSON_GetObjectItemCaseSensitive(root, "chime_duration_ms");
        cJSON *jcl = cJSON_GetObjectItemCaseSensitive(root, "chime_lead_ms");
        int chime_count = cJSON_IsNumber(jcc) ? jcc->valueint : FEEDING_SEQUENCE_CHIME_COUNT;
        int chime_duration_ms = cJSON_IsNumber(jcd) ? jcd->valueint : FEEDING_SEQUENCE_CHIME_DURATION_MS;
        int chime_lead_ms = cJSON_IsNumber(jcl) ? jcl->valueint : 0;
        esp_err_t err = feeding_sequence_start_full(duration_ms, chime_count, chime_duration_ms, chime_lead_ms,
                                                    true, "manual feed", command_id);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "Feed command was rejected: %s", esp_err_to_name(err));
            feeding_sequence_publish_log(false, "rejected", true, command_id);
        } else {
            fallback_scheduler_note_feed_event();
        }
    } else if (strcmp(action->valuestring, "chime") == 0) {
        cJSON *volume = cJSON_GetObjectItemCaseSensitive(root, "vol");
        float level = cJSON_IsNumber(volume) ? (float)volume->valuedouble : CHIME_DEFAULT_VOLUME;
        cJSON *jcc = cJSON_GetObjectItemCaseSensitive(root, "chime_count");
        cJSON *jcd = cJSON_GetObjectItemCaseSensitive(root, "chime_duration_ms");
        int chime_count = cJSON_IsNumber(jcc) ? jcc->valueint : 1;
        int chime_duration_ms = cJSON_IsNumber(jcd) ? jcd->valueint : CHIME_DURATION_MS;
        esp_err_t err = feeding_sequence_play_chime_burst(level, chime_count, chime_duration_ms);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "Chime command was rejected: %s", esp_err_to_name(err));
        }
    } else if (strcmp(action->valuestring, "get_schedule") == 0) {
        char *sched_json = schedule_manager_get_json();
        if (sched_json != NULL) {
            char *response = malloc(strlen(sched_json) + 64);
            if (response != NULL) {
                snprintf(response, strlen(sched_json) + 64,
                         "{\"action\":\"schedule_list\",\"schedule\":%s}", sched_json);
                esp_mqtt_client_publish(s_client, s_schedule_topic, response, 0, 1, 0);
                free(response);
            }
            free(sched_json);
        } else {
            esp_mqtt_client_publish(s_client, s_schedule_topic,
                                    "{\"action\":\"schedule_list\",\"schedule\":[]}", 0, 1, 0);
        }
    } else if (strcmp(action->valuestring, "request_logs") == 0) {
        cJSON *since_item = cJSON_GetObjectItemCaseSensitive(root, "since");
        double since_unix = cJSON_IsNumber(since_item) ? since_item->valuedouble : 0;
        ESP_LOGI(TAG, "Received request_logs command; publishing stored entries");
        int published = 0;
        char *buf = malloc(16384);
        if (buf != NULL) {
            esp_err_t r = log_store_get_all_json(buf, 16384);
            if (r == ESP_OK && buf[0] != '\0') {
                cJSON *arr = cJSON_Parse(buf);
                if (arr != NULL && cJSON_IsArray(arr)) {
                    cJSON *item = NULL;
                    cJSON_ArrayForEach(item, arr) {
                        if (since_unix > 0) {
                            cJSON *ts = cJSON_GetObjectItemCaseSensitive(item, "timestamp");
                            if (cJSON_IsNumber(ts) && ts->valuedouble <= since_unix) {
                                continue;
                            }
                        }
                        char *entry = cJSON_PrintUnformatted(item);
                        if (entry != NULL) {
                            if (s_client != NULL) {
                                esp_mqtt_client_publish(s_client, s_log_topic, entry, 0, 1, 0);
                                published++;
                            }
                            free(entry);
                        }
                    }
                    cJSON_Delete(arr);
                }
            } else {
                ESP_LOGI(TAG, "No stored logs to publish");
            }
            free(buf);
        }
        char done[96];
        snprintf(done, sizeof(done),
                 "{\"action\":\"logs_replay_complete\",\"count\":%d}", published);
        if (s_client != NULL) {
            esp_mqtt_client_publish(s_client, s_log_topic, done, 0, 1, 0);
        }
    } else if (strcmp(action->valuestring, "wifi_reconfigure") == 0) {
        ESP_LOGW(TAG, "Received wifi_reconfigure; clearing credentials and restarting");
        char ack[96];
        snprintf(ack, sizeof(ack),
                 "{\"action\":\"wifi_reconfigure_ack\",\"status\":\"restarting\"}");
        if (s_client != NULL) {
            esp_mqtt_client_publish(s_client, s_log_topic, ack, 0, 1, 0);
        }
        vTaskDelay(pdMS_TO_TICKS(300));
        provisioning_store_clear_credentials();
        esp_restart();
    } else if (strcmp(action->valuestring, "clear_logs") == 0) {
        ESP_LOGI(TAG, "Clearing stored log entries");
        log_store_clear();
    } else {
        ESP_LOGW(TAG, "Ignoring unknown MQTT action '%s'", action->valuestring);
    }

    cJSON_Delete(root);
}

static void handle_schedule(const char *payload, size_t payload_len)
{
    if (payload == NULL || payload_len == 0) {
        ESP_LOGW(TAG, "Empty schedule payload");
        return;
    }

    char *buf = malloc(payload_len + 1);
    if (buf == NULL) {
        ESP_LOGW(TAG, "OOM copying schedule payload");
        return;
    }
    memcpy(buf, payload, payload_len);
    buf[payload_len] = '\0';

    bool applied = false;
    char command_id[COMMAND_ID_MAX] = {0};
    cJSON *root = cJSON_Parse(buf);
    if (root != NULL) {
        if (cJSON_IsArray(root)) {
            applied = (schedule_manager_apply_schedule_json(buf) == ESP_OK);
        } else {
            copy_command_id(root, command_id, sizeof(command_id));
            cJSON *action = cJSON_GetObjectItemCaseSensitive(root, "action");
            if (cJSON_IsString(action) && action->valuestring != NULL && strcmp(action->valuestring, "set_schedule") == 0) {
                cJSON *schedule = cJSON_GetObjectItemCaseSensitive(root, "schedule");
                if (cJSON_IsArray(schedule)) {
                    char *sched_str = cJSON_PrintUnformatted(schedule);
                    if (sched_str != NULL) {
                        applied = (schedule_manager_apply_schedule_json(sched_str) == ESP_OK);
                        free(sched_str);
                    }
                }
            }
        }
        cJSON_Delete(root);
    }

    char ack[160];
    snprintf(ack, sizeof(ack),
             "{\"action\":\"ack_schedule\",\"id\":\"%s\",\"success\":%s}",
             command_id,
             applied ? "true" : "false");
    mqtt_service_publish_log(s_device_id_local, ack);
    free(buf);
}

static void publish_log_no_store(const char *json)
{
    if (s_client == NULL || json == NULL || s_log_topic[0] == '\0') {
        return;
    }
    esp_mqtt_client_publish(s_client, s_log_topic, json, 0, 1, 0);
}

static void publish_queued_nack(const mqtt_nack_t *nack)
{
    char ack[192];
    if (nack->kind == 1) {
        snprintf(ack, sizeof(ack),
                 "{\"action\":\"feed_result\",\"id\":\"%s\",\"timestamp\":%ld,\"success\":false,\"status\":\"rejected\",\"manual\":true}",
                 nack->command_id,
                 (long)time(NULL));
    } else if (nack->kind == 2) {
        snprintf(ack, sizeof(ack),
                 "{\"action\":\"ack_schedule\",\"id\":\"%s\",\"success\":false}",
                 nack->command_id);
    } else {
        return;
    }
    publish_log_no_store(ack);
}

static void mqtt_worker(void *arg)
{
    (void)arg;
    mqtt_work_t work;
    while (true) {
        mqtt_nack_t nack;
        while (s_nack_queue != NULL && xQueueReceive(s_nack_queue, &nack, 0) == pdTRUE) {
            publish_queued_nack(&nack);
        }
        if (xQueueReceive(s_work_queue, &work, pdMS_TO_TICKS(200)) != pdTRUE) {
            continue;
        }
        if (work.data != NULL) {
            if (work.kind == 1) {
                handle_command(work.data, work.len);
            } else if (work.kind == 2) {
                handle_schedule(work.data, work.len);
            }
            free(work.data);
        }
    }
}

// Runs on the MQTT task. Copies only the id into a side queue. The worker
// publishes the rejection so this task can finish the event and send PUBACK.
static void nack_unqueued(uint8_t kind, const char *data, int data_len)
{
    if (s_nack_queue == NULL || data == NULL || data_len <= 0) {
        return;
    }
    cJSON *root = cJSON_ParseWithLength(data, (size_t)data_len);
    if (root == NULL) {
        return;
    }
    mqtt_nack_t nack = {0};
    copy_command_id(root, nack.command_id, sizeof(nack.command_id));
    if (kind == 1) {
        cJSON *action = cJSON_GetObjectItemCaseSensitive(root, "action");
        if (cJSON_IsString(action) && action->valuestring != NULL && strcmp(action->valuestring, "feed") == 0) {
            nack.kind = 1;
        }
    } else if (kind == 2) {
        nack.kind = 2;
    }
    cJSON_Delete(root);
    if (nack.kind == 0) {
        return;
    }
    if (xQueueSend(s_nack_queue, &nack, 0) != pdTRUE) {
        ESP_LOGW(TAG, "Nack queue full; phone will time out");
    }
}

static void enqueue_work(uint8_t kind, const char *data, int data_len)
{
    if (s_work_queue == NULL || data == NULL || data_len <= 0 || data_len > MQTT_WORK_MAX_PAYLOAD) {
        ESP_LOGW(TAG, "Dropping MQTT payload (len=%d)", data_len);
        if (data != NULL && data_len > 0 && data_len <= MQTT_WORK_MAX_PAYLOAD) {
            nack_unqueued(kind, data, data_len);
        }
        return;
    }
    mqtt_work_t work = {
        .kind = kind,
        .len = (size_t)data_len,
        .data = malloc((size_t)data_len + 1),
    };
    if (work.data == NULL) {
        ESP_LOGW(TAG, "OOM copying MQTT payload");
        nack_unqueued(kind, data, data_len);
        return;
    }
    memcpy(work.data, data, (size_t)data_len);
    work.data[data_len] = '\0';
    if (xQueueSend(s_work_queue, &work, 0) != pdTRUE) {
        free(work.data);
        ESP_LOGW(TAG, "MQTT work queue full; dropping message");
        nack_unqueued(kind, data, data_len);
    }
}

static esp_err_t ensure_worker(void)
{
    if (s_work_queue == NULL) {
        s_work_queue = xQueueCreate(MQTT_WORK_QUEUE_LEN, sizeof(mqtt_work_t));
        if (s_work_queue == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }
    if (s_nack_queue == NULL) {
        s_nack_queue = xQueueCreate(MQTT_NACK_QUEUE_LEN, sizeof(mqtt_nack_t));
        if (s_nack_queue == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }
    if (s_worker == NULL) {
        if (xTaskCreate(mqtt_worker, "mqtt_work", 8192, NULL, 5, &s_worker) != pdPASS) {
            return ESP_FAIL;
        }
    }
    return ESP_OK;
}

static void mqtt_event_handler(void *handler_args, esp_event_base_t base, int32_t event_id, void *event_data)
{
    (void)handler_args;
    (void)base;
    esp_mqtt_event_handle_t event = event_data;

    switch ((esp_mqtt_event_id_t)event_id) {
    case MQTT_EVENT_CONNECTED:
        ESP_LOGI(TAG, "Connected to broker; subscribing to %s and %s", s_topic, s_schedule_topic);
        fallback_scheduler_notify_mqtt_connected();
        esp_mqtt_client_subscribe(event->client, s_topic, 1);
        esp_mqtt_client_subscribe(event->client, s_schedule_topic, 1);
        break;
    case MQTT_EVENT_DISCONNECTED:
        ESP_LOGW(TAG, "Disconnected from broker");
        fallback_scheduler_notify_mqtt_disconnected();
        break;
    case MQTT_EVENT_DATA:
        if (event->topic == NULL || event->data == NULL || event->topic_len <= 0 || event->data_len <= 0) {
            break;
        }
        if ((size_t)event->topic_len == strlen(s_topic) && strncmp(event->topic, s_topic, event->topic_len) == 0) {
            enqueue_work(1, event->data, event->data_len);
        } else if ((size_t)event->topic_len == strlen(s_schedule_topic) && strncmp(event->topic, s_schedule_topic, event->topic_len) == 0) {
            enqueue_work(2, event->data, event->data_len);
        }
        break;
    case MQTT_EVENT_ERROR:
        ESP_LOGW(TAG, "MQTT event error");
        if (event->error_handle != NULL) {
            ESP_LOGW(
                TAG,
                "MQTT transport error type=%d esp_err=0x%x tls_stack=0x%x cert_flags=0x%x sock_errno=%d connect_rc=%d",
                event->error_handle->error_type,
                event->error_handle->esp_tls_last_esp_err,
                event->error_handle->esp_tls_stack_err,
                event->error_handle->esp_tls_cert_verify_flags,
                event->error_handle->esp_transport_sock_errno,
                event->error_handle->connect_return_code);
        }
        break;
    default:
        break;
    }
}

esp_err_t mqtt_service_init(void)
{
    log_store_init();
    return ESP_OK;
}

esp_err_t mqtt_service_start(const char *device_id)
{
    if (device_id == NULL || device_id[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }

    if (s_client != NULL) {
        return ESP_OK;
    }

    esp_err_t worker_err = ensure_worker();
    if (worker_err != ESP_OK) {
        return worker_err;
    }

    fallback_scheduler_notify_mqtt_disconnected();

    snprintf(s_topic, sizeof(s_topic), "%s%s%s", MQTT_TOPIC_PREFIX, device_id, MQTT_TOPIC_SUFFIX);
    snprintf(s_log_topic, sizeof(s_log_topic), "%s%s/logs", MQTT_TOPIC_PREFIX, device_id);
    snprintf(s_schedule_topic, sizeof(s_schedule_topic), "%s%s/schedule", MQTT_TOPIC_PREFIX, device_id);
    strncpy(s_device_id_local, device_id, sizeof(s_device_id_local) - 1);
    s_device_id_local[sizeof(s_device_id_local) - 1] = '\0';

    esp_mqtt_client_config_t mqtt_config = {
        .broker.address.uri = MQTT_BROKER_URI,
        .broker.verification.crt_bundle_attach = esp_crt_bundle_attach,
        .credentials.username = MQTT_USERNAME,
        .credentials.authentication.password = MQTT_PASSWORD,
        .session.keepalive = 30,
        .session.disable_clean_session = false,
        .network.disable_auto_reconnect = false,
    };

    s_client = esp_mqtt_client_init(&mqtt_config);
    if (s_client == NULL) {
        return ESP_FAIL;
    }

    esp_mqtt_client_register_event(s_client, ESP_EVENT_ANY_ID, mqtt_event_handler, NULL);
    esp_err_t err = esp_mqtt_client_start(s_client);
    if (err != ESP_OK) {
        esp_mqtt_client_destroy(s_client);
        s_client = NULL;
        return err;
    }
    return ESP_OK;
}

esp_err_t mqtt_service_publish_log(const char *device_id, const char *log_json)
{
    if (s_client == NULL || device_id == NULL || log_json == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    log_store_append_json(log_json);

    int msg_id = esp_mqtt_client_publish(s_client, s_log_topic, log_json, 0, 1, 0);
    if (msg_id < 0) {
        ESP_LOGW(TAG, "Failed to publish log message");
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "Published log message: %s", log_json);
    return ESP_OK;
}
