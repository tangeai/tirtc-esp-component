// SPDX-License-Identifier: MIT
/*
 * The XiaoTai task: network and clock, discovery, binding, login and the
 * signaling connection, one step at a time.
 *
 * Binding (no identity stored, or the platform unbound the device):
 *   POST <device>/v1/device/report {"mac": "<MAC>"}, signed when an identity
 *     is stored -> the code, a temporary token and client ID
 *   MQTT under the temporary credentials, subscribe device/<temp>/cmd; the
 *     code is shown once the subscription is confirmed
 *   {"type": "auth_grant", "payload": {"device_id", "device_key"}} -> stored
 *     in NVS and read back, and only then {"ack": true} to device/<temp>/ack
 *     (QoS 1); bound once the broker confirms it. A payload without an
 *     identity keeps the stored one (binding again after an unbind).
 * Online:
 *   POST <device>/v1/device/token (signed) -> the signaling token, renewed
 *     before it expires
 *   MQTT as sn_<device ID>: device/sn_<id>/cmd (each acknowledged on .../ack)
 *     and .../notify; a heartbeat on .../up every 30 s. "unbind" on cmd
 *     starts a binding again.
 *
 * MQTT events come from the MQTT task through a queue; everything else,
 * application callbacks included, runs on this task.
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "cJSON.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_sntp.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mqtt_client.h"
#include "sdkconfig.h"
#include "xt_internal.h"
#if CONFIG_MBEDTLS_CERTIFICATE_BUNDLE
#include "esp_crt_bundle.h"
#endif
#if CONFIG_SOC_WIFI_SUPPORTED || CONFIG_ESP_WIFI_REMOTE_ENABLED || CONFIG_ESP_HOST_WIFI_ENABLED
#include "esp_wifi.h"
#define XT_HAVE_WIFI 1
#endif

static const char *TAG = "xiaotai";

#define CODE_WINDOW_S 190      /* how long a code is offered, unless its token expires sooner */
#define CODE_MIN_S 10          /* a code with less time left is asked for again */
#define ACK_CONFIRM_MS 15000   /* the broker's confirmation of the grant acknowledgement */
#define CODE_ACTIVE_PAUSE_MS 20000
#define HEARTBEAT_MS 30000
#define RELOGIN_MIN_MS 30000   /* the least time between two logins forced by a refusal */
#define FAILURES_BEFORE_DISCOVERY 5
#define CLOCK_VALID 1735689600 /* 2025-01-01: before this the clock is not set */
#define QUEUE_LENGTH 16
#define TOPIC_MAX (sizeof("device/sn_/notify") + XIAOTAI_DEVICE_ID_MAX + XIAOTAI_CLIENT_ID_MAX)

enum { Q_CONNECTED, Q_DISCONNECTED, Q_SUBSCRIBED, Q_PUBLISHED, Q_DATA, Q_REFUSED };
enum { TOPIC_OTHER, TOPIC_CMD, TOPIC_NOTIFY };

typedef struct {
    uint8_t kind;
    uint8_t topic;    /* Q_DATA */
    uint32_t client;  /* the client generation that sent it; older ones are dropped */
    int msg_id;
    char *data;       /* Q_DATA, nul-terminated; freed by whoever takes it */
    size_t len;
} q_item_t;

typedef enum { GRANT_OTHER, GRANT_MALFORMED, GRANT_KEEP, GRANT_IDENTITY } grant_t;

static struct {
    bool started;
    xiaotai_config_t config;
    char discovery_url[XT_URL_MAX];
    QueueHandle_t queue;
    SemaphoreHandle_t lock; /* identity, client_id, services.tirtc, ready: read by xiaotai_get_identity */

    char mac_text[XT_MAC_TEXT_MAX + 1];
    char client_id[XIAOTAI_CLIENT_ID_MAX + 1];
    xt_services_t services;
    bool services_ok;
    unsigned failures;
    uint32_t backoff_ms;
    xt_identity_t identity;
    bool has_identity;
    bool unbound; /* the platform says so: the next binding is signed */
    bool ready;
    unsigned stale_codes;

    esp_mqtt_client_handle_t mqtt;
    uint32_t client; /* generation of s.mqtt */
    char topic_cmd[TOPIC_MAX];
    char topic_notify[TOPIC_MAX];
    char topic_ack[TOPIC_MAX];
    char topic_up[TOPIC_MAX];

    /* Reassembly of fragmented messages, on the MQTT task only. */
    char *rx;
    size_t rx_len;
    int rx_msg;
    uint8_t rx_topic;
    bool rx_drop;
} s;

static int64_t now_ms(void) { return esp_timer_get_time() / 1000; }
static bool clock_valid(void) { return time(NULL) >= CLOCK_VALID; }

static void emit(xiaotai_event_t event)
{
    if (s.config.on_event) s.config.on_event(&event, s.config.ctx);
}

static uint32_t next_backoff(void)
{
    s.backoff_ms = s.backoff_ms ? (s.backoff_ms >= 30000 ? 60000 : s.backoff_ms * 2) : 2000;
    return s.backoff_ms;
}

/* A failed exchange with the device service; after a few, discover again. */
static uint32_t service_failed(void)
{
    if (++s.failures >= FAILURES_BEFORE_DISCOVERY) {
        s.failures = 0;
        s.services_ok = false;
    }
    return next_backoff();
}

static void service_ok(void)
{
    s.failures = 0;
    s.backoff_ms = 0;
}

/* ------------------------------------------------------------------ MQTT */

static uint8_t topic_kind(const char *topic, int length)
{
    if (!topic || length <= 0) return TOPIC_OTHER;
    if ((size_t)length == strlen(s.topic_cmd) && !memcmp(topic, s.topic_cmd, length)) return TOPIC_CMD;
    if (s.topic_notify[0] && (size_t)length == strlen(s.topic_notify) && !memcmp(topic, s.topic_notify, length))
        return TOPIC_NOTIFY;
    return TOPIC_OTHER;
}

static bool assemble(esp_mqtt_event_handle_t e, q_item_t *item)
{
    if (e->current_data_offset == 0) {
        s.rx_len = 0;
        s.rx_msg = e->msg_id;
        s.rx_topic = topic_kind(e->topic, e->topic_len);
        s.rx_drop = e->total_data_len > CONFIG_XIAOTAI_MESSAGE_MAX;
        if (s.rx_drop) ESP_LOGW(TAG, "message of %d bytes dropped (XIAOTAI_MESSAGE_MAX)", e->total_data_len);
    }
    if (s.rx_drop || e->msg_id != s.rx_msg || e->current_data_offset != (int)s.rx_len || e->data_len < 0 ||
        s.rx_len + (size_t)e->data_len > CONFIG_XIAOTAI_MESSAGE_MAX) {
        s.rx_drop = true;
        return false;
    }
    memcpy(s.rx + s.rx_len, e->data, e->data_len);
    s.rx_len += e->data_len;
    if (s.rx_len < (size_t)e->total_data_len) return false;
    item->kind = Q_DATA;
    item->topic = s.rx_topic;
    item->len = s.rx_len;
    item->data = malloc(s.rx_len + 1);
    if (!item->data) return false;
    memcpy(item->data, s.rx, s.rx_len);
    item->data[s.rx_len] = '\0';
    return true;
}

static void on_mqtt(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    esp_mqtt_event_handle_t e = data;
    q_item_t item = {.client = (uint32_t)(uintptr_t)arg, .msg_id = e->msg_id};
    switch (id) {
    case MQTT_EVENT_CONNECTED: item.kind = Q_CONNECTED; break;
    case MQTT_EVENT_DISCONNECTED: item.kind = Q_DISCONNECTED; break;
    case MQTT_EVENT_SUBSCRIBED: item.kind = Q_SUBSCRIBED; break;
    case MQTT_EVENT_PUBLISHED: item.kind = Q_PUBLISHED; break;
    case MQTT_EVENT_DATA:
        if (!assemble(e, &item)) return;
        break;
    case MQTT_EVENT_ERROR:
        if (!e->error_handle || e->error_handle->error_type != MQTT_ERROR_TYPE_CONNECTION_REFUSED) return;
        ESP_LOGW(TAG, "signaling refused the connection (%d)", (int)e->error_handle->connect_return_code);
        item.kind = Q_REFUSED;
        break;
    default: return;
    }
    if (xQueueSend(s.queue, &item, pdMS_TO_TICKS(100)) != pdTRUE) {
        ESP_LOGW(TAG, "event queue full, MQTT event %d lost", (int)id);
        free(item.data);
    }
}

static void mqtt_config(esp_mqtt_client_config_t *config, const char *client_id, const char *username,
                        const char *password)
{
    *config = (esp_mqtt_client_config_t){
        .broker.address.uri = s.services.mqtt,
#if CONFIG_MBEDTLS_CERTIFICATE_BUNDLE
        .broker.verification.crt_bundle_attach = esp_crt_bundle_attach,
#endif
        .credentials.client_id = client_id,
        .credentials.username = username,
        .credentials.authentication.password = password,
        .session.keepalive = 60,
        .session.protocol_ver = MQTT_PROTOCOL_V_3_1_1,
        .network.reconnect_timeout_ms = 3000,
    };
}

static esp_err_t mqtt_start(const char *client_id, const char *username, const char *password)
{
    esp_mqtt_client_config_t config;
    mqtt_config(&config, client_id, username, password);
    s.mqtt = esp_mqtt_client_init(&config); /* copies the strings */
    if (!s.mqtt) return ESP_ERR_NO_MEM;
    esp_err_t err = esp_mqtt_client_register_event(s.mqtt, ESP_EVENT_ANY_ID, on_mqtt, (void *)(uintptr_t)s.client);
    if (err == ESP_OK) err = esp_mqtt_client_start(s.mqtt);
    if (err != ESP_OK) {
        esp_mqtt_client_destroy(s.mqtt);
        s.mqtt = NULL;
    }
    return err;
}

static void mqtt_stop(void)
{
    if (s.mqtt) esp_mqtt_client_destroy(s.mqtt); /* stops its task first */
    s.mqtt = NULL;
    s.client++; /* what the old client queued is dropped */
}

/* The next event of the current client, waiting up to wait_ms. */
static bool next_event(q_item_t *item, int64_t wait_ms)
{
    const int64_t end = now_ms() + (wait_ms > 0 ? wait_ms : 0);
    for (;;) {
        int64_t left = end - now_ms();
        if (left < 0) left = 0;
        if (xQueueReceive(s.queue, item, pdMS_TO_TICKS((uint32_t)left)) != pdTRUE) return false;
        if (item->client == s.client) return true;
        free(item->data);
    }
}

static const char *message_type(const cJSON *root)
{
    const cJSON *type = cJSON_GetObjectItemCaseSensitive(root, "type");
    return cJSON_IsString(type) && type->valuestring ? type->valuestring : "";
}

/* --------------------------------------------------------------- binding */

static bool copy_credential(const cJSON *item, char *out, size_t size)
{
    if (!cJSON_IsString(item) || !item->valuestring || !item->valuestring[0] || strlen(item->valuestring) >= size)
        return false;
    strcpy(out, item->valuestring);
    return true;
}

static grant_t parse_grant(const char *json, size_t len, xt_identity_t *granted)
{
    memset(granted, 0, sizeof(*granted));
    cJSON *root = cJSON_ParseWithLength(json, len);
    grant_t kind = GRANT_OTHER;
    if (root && !strcmp(message_type(root), "auth_grant")) {
        const cJSON *payload = cJSON_GetObjectItemCaseSensitive(root, "payload");
        if (!payload || cJSON_IsNull(payload) || (cJSON_IsString(payload) && !payload->valuestring[0])) {
            kind = GRANT_KEEP;
        } else if (cJSON_IsObject(payload)) {
            const cJSON *id = cJSON_GetObjectItemCaseSensitive(payload, "device_id");
            const cJSON *key = cJSON_GetObjectItemCaseSensitive(payload, "device_key");
            if (!id && !key) kind = GRANT_KEEP;
            else if (copy_credential(id, granted->device_id, sizeof(granted->device_id)) &&
                     copy_credential(key, granted->device_key, sizeof(granted->device_key)))
                kind = GRANT_IDENTITY;
            else kind = GRANT_MALFORMED;
        } else {
            kind = GRANT_MALFORMED;
        }
    }
    cJSON_Delete(root);
    if (kind != GRANT_IDENTITY) xt_wipe(granted, sizeof(*granted));
    return kind;
}

/* Takes a grant: false ends the attempt (nothing acknowledged). */
static bool accept_grant(grant_t kind, xt_identity_t *granted)
{
    bool ok = false;
    if (kind == GRANT_KEEP) {
        ok = s.has_identity;
        if (!ok) ESP_LOGW(TAG, "grant without an identity, and none is stored");
    } else if (kind == GRANT_MALFORMED) {
        ESP_LOGW(TAG, "malformed grant");
    } else if (s.has_identity) {
        /* Binding again keeps the identity: a different one is refused. */
        ok = !strcmp(granted->device_id, s.identity.device_id) && !strcmp(granted->device_key, s.identity.device_key);
        if (!ok) ESP_LOGW(TAG, "grant for another identity refused");
    } else {
        const esp_err_t err = xt_store_save(granted);
        ok = err == ESP_OK;
        if (ok) {
            xSemaphoreTake(s.lock, portMAX_DELAY);
            s.identity = *granted;
            s.has_identity = true;
            xSemaphoreGive(s.lock);
        } else {
            ESP_LOGE(TAG, "identity not stored: %s", esp_err_to_name(err));
        }
    }
    xt_wipe(granted, sizeof(*granted));
    return ok;
}

/* One code: report, show it, wait for the grant. Returns the pause before
 * the next step. */
static uint32_t bind_once(void)
{
    xt_report_t *report = calloc(1, sizeof(*report));
    if (!report) return next_backoff();
    int code = 0;
    const xt_result_t reported = xt_report(&s.services, s.mac_text, s.has_identity ? &s.identity : NULL, report, &code);
    if (reported != XT_OK) {
        free(report);
        if (reported == XT_CODE_ACTIVE) {
            ESP_LOGW(TAG, "the previous code is still valid; asking again in %d s", CODE_ACTIVE_PAUSE_MS / 1000);
            return CODE_ACTIVE_PAUSE_MS;
        }
        return service_failed();
    }
    service_ok();

    /* The code is offered while its temporary token lasts, at most CODE_WINDOW_S. */
    const int64_t now = time(NULL);
    int64_t window_s = CODE_WINDOW_S;
    int64_t expiry = 0;
    if (xt_token_expiry(report->temp_token, &expiry) && expiry - now < window_s) window_s = expiry - now;
    if (window_s < CODE_MIN_S && ++s.stale_codes <= 3) {
        xt_wipe(report, sizeof(*report));
        free(report);
        ESP_LOGW(TAG, "the code expires in %d s; asking for another", (int)window_s);
        return 1000;
    }
    s.stale_codes = 0;
    if (window_s < CODE_MIN_S) window_s = CODE_MIN_S;

    snprintf(s.topic_cmd, sizeof(s.topic_cmd), "device/%s/cmd", report->temp_client_id);
    snprintf(s.topic_ack, sizeof(s.topic_ack), "device/%s/ack", report->temp_client_id);
    s.topic_notify[0] = '\0';
    esp_err_t err = mqtt_start(report->temp_client_id, report->temp_client_id, report->temp_token);
    xt_wipe(report->temp_token, sizeof(report->temp_token));
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "binding session: %s", esp_err_to_name(err));
        free(report);
        return next_backoff();
    }

    const int64_t code_end = now_ms() + window_s * 1000;
    int64_t ack_end = 0;
    int subscription = -1;
    int ack = -1;
    bool shown = false, bound = false, failed = false;
    while (!bound && !failed) {
        q_item_t item;
        if (!next_event(&item, (ack_end ? ack_end : code_end) - now_ms())) break;
        switch (item.kind) {
        case Q_CONNECTED:
            /* Also after a reconnect: the broker forgets the subscription. */
            subscription = esp_mqtt_client_subscribe(s.mqtt, s.topic_cmd, 1);
            if (ack_end) ack = esp_mqtt_client_publish(s.mqtt, s.topic_ack, "{\"ack\":true}", 0, 1, 0);
            break;
        case Q_SUBSCRIBED: {
            if (item.msg_id != subscription || shown) break;
            shown = true;
            const uint32_t left = (uint32_t)((code_end - now_ms() + 999) / 1000);
            ESP_LOGI(TAG, "code %s: enter it in the XiaoTai mini program within %" PRIu32 " s", report->code, left);
            emit((xiaotai_event_t){.id = XIAOTAI_EVENT_CODE, .code = report->code, .seconds_left = left});
            break;
        }
        case Q_DATA:
            if (item.topic == TOPIC_CMD && !ack_end) {
                xt_identity_t granted;
                const grant_t kind = parse_grant(item.data, item.len, &granted);
                if (kind != GRANT_OTHER) {
                    if (accept_grant(kind, &granted)) {
                        ack = esp_mqtt_client_publish(s.mqtt, s.topic_ack, "{\"ack\":true}", 0, 1, 0);
                        ack_end = now_ms() + ACK_CONFIRM_MS;
                    } else {
                        failed = true;
                    }
                }
            }
            free(item.data);
            break;
        case Q_PUBLISHED:
            if (ack_end && item.msg_id == ack) bound = true;
            break;
        case Q_REFUSED:
            failed = true;
            break;
        }
    }
    mqtt_stop();
    xt_wipe(report, sizeof(*report));
    free(report);

    if (bound) {
        s.unbound = false;
        ESP_LOGI(TAG, "bound as %s", s.identity.device_id);
        emit((xiaotai_event_t){.id = XIAOTAI_EVENT_BOUND});
        return 0;
    }
    if (ack_end) {
        /* Stored but not confirmed: the next report is signed with it. */
        s.unbound = true;
        ESP_LOGW(TAG, "the platform did not confirm the binding; asking again");
        return 1000;
    }
    if (failed || !shown) {
        if (!shown && !failed) ESP_LOGW(TAG, "binding session did not come up");
        return next_backoff();
    }
    ESP_LOGW(TAG, "code expired; asking for a new one");
    emit((xiaotai_event_t){.id = XIAOTAI_EVENT_CODE_EXPIRED});
    return 0;
}

/* ---------------------------------------------------------------- online */

static void became_unbound(void)
{
    s.unbound = true;
    ESP_LOGW(TAG, "removed in the mini program; binding again");
    emit((xiaotai_event_t){.id = XIAOTAI_EVENT_UNBOUND});
}

/* When to log in again: a quarter of the token's life before it expires, at
 * most a minute before. 0: never (the token has no expiry). */
static int64_t relogin_at(const char *token)
{
    int64_t expiry;
    if (!xt_token_expiry(token, &expiry)) return 0;
    const int64_t left = expiry - time(NULL);
    if (left <= 0) return now_ms() + RELOGIN_MIN_MS;
    const int64_t lead = left / 4 < 60 ? left / 4 : 60;
    return now_ms() + (left - lead) * 1000;
}

static void heartbeat(uint32_t sequence)
{
    char body[96];
    const int length = snprintf(body, sizeof(body), "{\"type\":\"heartbeat\",\"seq\":%" PRIu32 ",\"ts\":%lld}",
                                sequence, (long long)time(NULL));
    esp_mqtt_client_publish(s.mqtt, s.topic_up, body, length, 0, 0);
}

/* Logs in and stays connected until the device is unbound or the session
 * fails. Returns the pause before the next step. */
static uint32_t run_online(void)
{
    char *token = malloc(XT_TOKEN_MAX);
    if (!token) return next_backoff();
    int code = 0;
    xt_result_t result = xt_login(&s.services, s.mac_text, &s.identity, token, XT_TOKEN_MAX, &code);
    if (result != XT_OK) {
        free(token);
        if (result != XT_UNBOUND) return service_failed();
        became_unbound();
        return 0;
    }
    service_ok();
    if (!s.ready) {
        xSemaphoreTake(s.lock, portMAX_DELAY);
        s.ready = true;
        xSemaphoreGive(s.lock);
        ESP_LOGI(TAG, "ready as %s", s.identity.device_id);
        emit((xiaotai_event_t){.id = XIAOTAI_EVENT_READY});
    }

    char client_id[XIAOTAI_DEVICE_ID_MAX + sizeof("sn_")];
    snprintf(client_id, sizeof(client_id), "sn_%s", s.identity.device_id);
    snprintf(s.topic_cmd, sizeof(s.topic_cmd), "device/%s/cmd", client_id);
    snprintf(s.topic_notify, sizeof(s.topic_notify), "device/%s/notify", client_id);
    snprintf(s.topic_ack, sizeof(s.topic_ack), "device/%s/ack", client_id);
    snprintf(s.topic_up, sizeof(s.topic_up), "device/%s/up", client_id);
    int64_t relogin = relogin_at(token);
    esp_err_t err = mqtt_start(client_id, s.identity.device_id, token);
    xt_wipe(token, XT_TOKEN_MAX);
    if (err != ESP_OK) {
        free(token);
        ESP_LOGW(TAG, "signaling: %s", esp_err_to_name(err));
        return next_backoff();
    }

    bool online = false;
    uint32_t sequence = 0;
    int64_t next_heartbeat = 0;
    int64_t last_login = now_ms();
    uint32_t pause = 0;
    for (;;) {
        int64_t now = now_ms();
        if (online && now >= next_heartbeat) {
            heartbeat(++sequence);
            next_heartbeat = now + HEARTBEAT_MS;
        }
        if (relogin && now >= relogin) {
            last_login = now;
            result = xt_login(&s.services, s.mac_text, &s.identity, token, XT_TOKEN_MAX, &code);
            if (result == XT_UNBOUND) {
                became_unbound();
                break;
            }
            if (result == XT_OK) {
                /* The new token is used from the next (re)connection on. */
                esp_mqtt_client_config_t config;
                mqtt_config(&config, client_id, s.identity.device_id, token);
                esp_mqtt_set_config(s.mqtt, &config);
                relogin = relogin_at(token);
                xt_wipe(token, XT_TOKEN_MAX);
            } else {
                relogin = now + RELOGIN_MIN_MS;
            }
        }

        q_item_t item;
        if (!next_event(&item, 1000)) continue;
        switch (item.kind) {
        case Q_CONNECTED:
            esp_mqtt_client_subscribe(s.mqtt, s.topic_cmd, 1);
            esp_mqtt_client_subscribe(s.mqtt, s.topic_notify, 1);
            if (!online) {
                online = true;
                next_heartbeat = now_ms() + HEARTBEAT_MS;
                ESP_LOGI(TAG, "online");
                emit((xiaotai_event_t){.id = XIAOTAI_EVENT_ONLINE});
            }
            break;
        case Q_DISCONNECTED:
            if (online) {
                online = false;
                ESP_LOGW(TAG, "offline; reconnecting");
                emit((xiaotai_event_t){.id = XIAOTAI_EVENT_OFFLINE});
            }
            break;
        case Q_REFUSED:
            /* Perhaps the token ran out: log in again (not too often). */
            relogin = last_login + RELOGIN_MIN_MS;
            break;
        case Q_DATA: {
            bool unbind = false;
            if (item.topic == TOPIC_CMD) {
                esp_mqtt_client_publish(s.mqtt, s.topic_ack, "{\"ack\":true}", 0, 1, 0);
                cJSON *root = cJSON_ParseWithLength(item.data, item.len);
                unbind = !strcmp(message_type(root), "unbind");
                cJSON_Delete(root);
            }
            if (unbind) {
                became_unbound();
            } else if (item.topic != TOPIC_OTHER) {
                emit((xiaotai_event_t){.id = XIAOTAI_EVENT_MESSAGE, .json = item.data, .json_len = item.len,
                                       .command = item.topic == TOPIC_CMD});
            }
            free(item.data);
            if (unbind) goto done;
            break;
        }
        default: break;
        }
    }
done:
    if (online) emit((xiaotai_event_t){.id = XIAOTAI_EVENT_OFFLINE});
    mqtt_stop();
    xt_wipe(token, XT_TOKEN_MAX);
    free(token);
    return pause;
}

/* ------------------------------------------------------------------ task */

static bool network_up(void)
{
    esp_netif_t *netif = esp_netif_get_default_netif();
    esp_netif_ip_info_t ip;
    return netif && esp_netif_is_netif_up(netif) && esp_netif_get_ip_info(netif, &ip) == ESP_OK && ip.ip.addr != 0;
}

static void sync_clock(void)
{
    if (clock_valid()) return;
    if (!esp_sntp_enabled()) {
        esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG(CONFIG_XIAOTAI_NTP_SERVER);
#if CONFIG_LWIP_SNTP_MAX_SERVERS >= 2
        config.num_of_servers = 2;
        config.servers[1] = "pool.ntp.org";
#endif
        const esp_err_t err = esp_netif_sntp_init(&config);
        if (err != ESP_OK) ESP_LOGW(TAG, "NTP: %s", esp_err_to_name(err));
    }
    for (unsigned waited = 0; !clock_valid(); waited++) {
        if (waited && waited % 15 == 0) ESP_LOGW(TAG, "waiting for the clock (NTP)");
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

static void make_ids(void)
{
    static const uint8_t none[6];
    uint8_t mac[6];
    memcpy(mac, s.config.mac, sizeof(mac));
    if (!memcmp(mac, none, sizeof(mac))) {
        esp_err_t err = ESP_FAIL;
#if XT_HAVE_WIFI
        err = esp_wifi_get_mac(WIFI_IF_STA, mac);
#endif
        if (err != ESP_OK) err = esp_read_mac(mac, ESP_MAC_BASE);
        if (err != ESP_OK) ESP_LOGE(TAG, "no MAC address: %s", esp_err_to_name(err));
    }
    snprintf(s.mac_text, sizeof(s.mac_text), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3],
             mac[4], mac[5]);
    xSemaphoreTake(s.lock, portMAX_DELAY);
    snprintf(s.client_id, sizeof(s.client_id), CONFIG_IDF_TARGET "-%02x%02x%02x%02x%02x%02x", mac[0], mac[1],
             mac[2], mac[3], mac[4], mac[5]);
    xSemaphoreGive(s.lock);
}

static void xiaotai_task(void *arg)
{
    for (unsigned waited = 0; !network_up(); waited++) {
        if (waited && waited % 30 == 0) ESP_LOGW(TAG, "waiting for the network");
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    sync_clock();
    make_ids();

    xt_identity_t stored;
    const esp_err_t err = xt_store_load(&stored);
    if (err == ESP_OK) {
        xSemaphoreTake(s.lock, portMAX_DELAY);
        s.identity = stored;
        s.has_identity = true;
        xSemaphoreGive(s.lock);
        ESP_LOGI(TAG, "identity %s, MAC %s", stored.device_id, s.mac_text);
    } else {
        if (err != ESP_ERR_NOT_FOUND) ESP_LOGW(TAG, "stored identity unreadable: %s", esp_err_to_name(err));
        ESP_LOGI(TAG, "no identity yet (MAC %s): binding with a code", s.mac_text);
    }
    xt_wipe(&stored, sizeof(stored));

    for (;;) {
        uint32_t pause;
        if (!s.services_ok) {
            xt_services_t services;
            if (xt_discover(s.discovery_url, &services) == XT_OK) {
                xSemaphoreTake(s.lock, portMAX_DELAY);
                s.services = services;
                xSemaphoreGive(s.lock);
                s.services_ok = true;
                s.backoff_ms = 0;
                pause = 0;
            } else {
                pause = next_backoff();
            }
        } else if (!s.has_identity || s.unbound) {
            pause = bind_once();
        } else {
            pause = run_online();
        }
        if (pause) vTaskDelay(pdMS_TO_TICKS(pause));
    }
}

/* ------------------------------------------------------------------- API */

esp_err_t xiaotai_start(const xiaotai_config_t *config)
{
    if (!config) return ESP_ERR_INVALID_ARG;
    if (s.started) return ESP_ERR_INVALID_STATE;
    const char *url = config->discovery_url ? config->discovery_url : CONFIG_XIAOTAI_DISCOVERY_URL;
    if (!url[0] || strlen(url) >= sizeof(s.discovery_url)) return ESP_ERR_INVALID_ARG;
    s.config = *config;
    strcpy(s.discovery_url, url);
    s.queue = xQueueCreate(QUEUE_LENGTH, sizeof(q_item_t));
    s.lock = xSemaphoreCreateMutex();
    s.rx = malloc(CONFIG_XIAOTAI_MESSAGE_MAX);
    if (!s.queue || !s.lock || !s.rx ||
        xTaskCreate(xiaotai_task, "xiaotai", CONFIG_XIAOTAI_TASK_STACK_SIZE, NULL, CONFIG_XIAOTAI_TASK_PRIORITY,
                    NULL) != pdPASS) {
        if (s.queue) vQueueDelete(s.queue);
        if (s.lock) vSemaphoreDelete(s.lock);
        free(s.rx);
        memset(&s, 0, sizeof(s));
        return ESP_ERR_NO_MEM;
    }
    s.started = true;
    return ESP_OK;
}

esp_err_t xiaotai_get_identity(xiaotai_identity_t *identity)
{
    if (!identity) return ESP_ERR_INVALID_ARG;
    if (!s.started) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(s.lock, portMAX_DELAY);
    const bool ready = s.ready;
    if (ready) {
        memset(identity, 0, sizeof(*identity));
        strcpy(identity->device_id, s.identity.device_id);
        strcpy(identity->device_secret, s.identity.device_key);
        strcpy(identity->client_id, s.client_id);
        strcpy(identity->tirtc_endpoint, s.services.tirtc);
    }
    xSemaphoreGive(s.lock);
    return ready ? ESP_OK : ESP_ERR_INVALID_STATE;
}

esp_err_t xiaotai_forget(void)
{
    const esp_err_t err = xt_store_erase();
    if (err == ESP_OK) ESP_LOGW(TAG, "identity erased; restart to bind again");
    return err;
}
