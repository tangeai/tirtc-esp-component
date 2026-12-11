/*
 * TiRTC intercom on the ESP32-S31-Korvo-1.
 *
 * The device registers with the TiRTC service under its device ID and waits.
 * When a peer connects (an app, or another device running this example with a
 * peer ID and token), both sides talk: G.711 A-law, 8 kHz, on one audio stream
 * each way. With a peer ID set, the device calls that peer instead and redials
 * after the call ends.
 *
 * TiRTC calls, in order:
 *   TiRtcSetOption(MAX_CONNECTIONS)       before TiRtcInit
 *   TiRtcInit()
 *   TiRtcSetOption(SERVICE_ENDPOINT, DEVICE_SECRET_KEY, CLIENT_ID)
 *   TiRtcStart(device_id, &callbacks)     result: TIRTC_EVENT_SYS_STARTED
 *   on_conn_accepted / TiRtcConnect       a call
 *   TiRtcSubscribeAudio, TiRtcSendAudioStream, on_audio
 *   on_conn_error -> TiRtcDisconnect      end of a call
 *
 * SDK callbacks run on SDK threads and must not block: they post to a queue,
 * and the call task below does the work.
 */
#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include "esp_log.h"
#include "esp_mac.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "korvo1_audio.h"
#include "network.h"
#include "nvs_flash.h"
#include "sdkconfig.h"
#include "tirtc/tiRTC.h"
#include "voice.h"

#define REDIAL_MS 5000
#define CALL_TASK_STACK 24576 /* TiRtcStart() talks to the service on the calling task */

#ifdef CONFIG_EXAMPLE_ECHO_DUCKING
#define ECHO_DUCKING true
#else
#define ECHO_DUCKING false
#endif

static const char *TAG = "intercom";

typedef enum {
    EVENT_STARTED,
    EVENT_STOPPED,
    EVENT_ACCEPTED,
    EVENT_CONNECTED,
    EVENT_CONN_ERROR,
} event_kind_t;

typedef struct {
    event_kind_t kind;
    tirtc_conn_t conn;
    int error;
} event_t;

static QueueHandle_t s_events;

static void post(event_kind_t kind, tirtc_conn_t conn, int error)
{
    const event_t event = {.kind = kind, .conn = conn, .error = error};
    if (xQueueSend(s_events, &event, 0) != pdTRUE) {
        ESP_LOGW(TAG, "event queue full, event %d lost", kind);
    }
}

/* ---------------------------------------------------------------- SDK callbacks */

static void on_event(int event, const void *data, int len)
{
    if (event == TIRTC_EVENT_SYS_STARTED) post(EVENT_STARTED, NULL, 0);
    else if (event == TIRTC_EVENT_SYS_STOPPED) post(EVENT_STOPPED, NULL, 0);
    else if (event == TIRTC_EVENT_ACCESS_HIJACKING) ESP_LOGE(TAG, "service request was redirected (check the network)");
}

static void on_conn_accepted(tirtc_conn_t conn) { post(EVENT_ACCEPTED, conn, 0); }
static void on_conn_error(tirtc_conn_t conn, int error) { post(EVENT_CONN_ERROR, conn, error); }
static void on_connect_result(int error, tirtc_conn_t conn, void *user) { post(EVENT_CONNECTED, conn, error); }

/* The peer asks for our audio: it is sent on CONFIG_EXAMPLE_AUDIO_STREAM_ID anyway. */
static int on_subscribe_audio(tirtc_conn_t conn, uint8_t stream_id) { return 0; }
static void on_unsubscribe_audio(tirtc_conn_t conn, uint8_t stream_id) {}
/* No camera on this example: refuse video. */
static int on_subscribe_video(tirtc_conn_t conn, uint8_t stream_id) { return -1; }

static void on_command(tirtc_conn_t conn, uint32_t cmdw, const void *data, uint32_t len)
{
    ESP_LOGI(TAG, "command 0x%08" PRIx32 " (%" PRIu32 " bytes) ignored", cmdw, len);
}

static const TIRTCCALLBACKS s_callbacks = {
    .on_event = on_event,
    .on_conn_accepted = on_conn_accepted,
    .on_conn_error = on_conn_error,
    .on_audio = voice_on_audio,
    .on_command = on_command,
    .on_subscribe_audio = on_subscribe_audio,
    .on_unsubscribe_audio = on_unsubscribe_audio,
    .on_subscribe_video = on_subscribe_video,
};

/* ------------------------------------------------------------------- call task */

static tirtc_conn_t s_call;
static bool s_token_used;

static bool calling_out(void) { return CONFIG_EXAMPLE_TIRTC_PEER_ID[0] != '\0'; }

static void dial(void)
{
    /* A token is good for one connection. The SDK caches the peer's connection
     * parameters, so redials pass NULL until the cache expires. */
    const char *token = (!s_token_used && CONFIG_EXAMPLE_TIRTC_PEER_TOKEN[0]) ? CONFIG_EXAMPLE_TIRTC_PEER_TOKEN : NULL;
    ESP_LOGI(TAG, "calling %s%s", CONFIG_EXAMPLE_TIRTC_PEER_ID, token ? " with token" : "");
    const int rc = TiRtcConnect(CONFIG_EXAMPLE_TIRTC_PEER_ID, token, on_connect_result, NULL);
    if (token) s_token_used = true;
    if (rc == TIRTC_E_CACHE_EXPIRED) {
        ESP_LOGE(TAG, "the connection token is used up: set a new one (EXAMPLE_TIRTC_PEER_TOKEN) and flash again");
    } else if (rc != 0) {
        ESP_LOGE(TAG, "TiRtcConnect: %s", TiRtcGetErrorStr(rc));
        post(EVENT_CONNECTED, NULL, rc);
    }
}

static void begin_call(tirtc_conn_t conn)
{
    s_call = conn;
    voice_set_connection(conn);
    const int rc = TiRtcSubscribeAudio(conn, CONFIG_EXAMPLE_AUDIO_STREAM_ID);
    if (rc < 0) ESP_LOGW(TAG, "TiRtcSubscribeAudio: %s", TiRtcGetErrorStr(rc));
    ESP_LOGI(TAG, "call started");
}

static void end_call(int error)
{
    voice_set_connection(NULL); /* no task sends on the handle after this */
    TiRtcDisconnect(s_call);
    s_call = NULL;
    ESP_LOGI(TAG, "call ended: %s", TiRtcGetErrorStr(error));
}

static void call_task(void *arg)
{
    TiRtcLogSetLevel(CONFIG_EXAMPLE_TIRTC_LOG_LEVEL);
    ESP_LOGI(TAG, "TiRTC %s", TiRtcGetVersion());

    int connections = 2; /* one call, and one more to turn away while busy */
    int rc = TiRtcSetOption(TIRTC_OPT_MAX_CONNECTIONS, &connections, sizeof(connections));
    if (!rc) rc = TiRtcInit();
    if (!rc && CONFIG_EXAMPLE_TIRTC_SERVICE_ENDPOINT[0]) {
        rc = TiRtcSetOption(TIRTC_OPT_SERVICE_ENDPOINT, CONFIG_EXAMPLE_TIRTC_SERVICE_ENDPOINT,
                            sizeof(CONFIG_EXAMPLE_TIRTC_SERVICE_ENDPOINT));
    }
    /* Never log the secret key. */
    if (!rc) rc = TiRtcSetOption(TIRTC_OPT_DEVICE_SECRET_KEY, CONFIG_EXAMPLE_TIRTC_DEVICE_SECRET,
                                 sizeof(CONFIG_EXAMPLE_TIRTC_DEVICE_SECRET));
    /* A stable ID of this board, kept by the developer (the Wi-Fi MAC here).
     * Together with the device ID it catches two boards flashed with the same ID. */
    char client_id[32];
    if (!rc) {
        uint8_t mac[6];
        ESP_ERROR_CHECK(esp_read_mac(mac, ESP_MAC_WIFI_STA));
        snprintf(client_id, sizeof(client_id), CONFIG_IDF_TARGET "-%02x%02x%02x%02x%02x%02x",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
        rc = TiRtcSetOption(TIRTC_OPT_CLIENT_ID, client_id, strlen(client_id) + 1);
    }
    if (!rc) rc = TiRtcStart(CONFIG_EXAMPLE_TIRTC_DEVICE_ID, &s_callbacks);
    if (rc) {
        ESP_LOGE(TAG, "TiRTC did not start: %s", TiRtcGetErrorStr(rc));
        vTaskDelete(NULL);
    }

    TickType_t redial_at = 0;
    bool started = false;
    for (;;) {
        event_t event;
        const TickType_t wait = redial_at ? pdMS_TO_TICKS(500) : portMAX_DELAY;
        if (xQueueReceive(s_events, &event, wait) != pdTRUE) {
            if (redial_at && started && !s_call && (int32_t)(xTaskGetTickCount() - redial_at) >= 0) {
                redial_at = 0;
                dial();
            }
            continue;
        }
        switch (event.kind) {
        case EVENT_STARTED:
            started = true;
            ESP_LOGI(TAG, "online as %s", CONFIG_EXAMPLE_TIRTC_DEVICE_ID);
            if (calling_out()) dial();
            else ESP_LOGI(TAG, "waiting for a call");
            break;
        case EVENT_STOPPED:
            started = false;
            ESP_LOGW(TAG, "TiRTC stopped");
            break;
        case EVENT_ACCEPTED:
            if (s_call) {
                ESP_LOGI(TAG, "busy: turning away a second caller");
                TiRtcDisconnect(event.conn);
            } else {
                begin_call(event.conn);
            }
            break;
        case EVENT_CONNECTED:
            if (event.error == 0 && event.conn && !s_call) {
                begin_call(event.conn);
            } else {
                if (event.conn) TiRtcDisconnect(event.conn);
                if (event.error) ESP_LOGW(TAG, "call to %s failed: %s", CONFIG_EXAMPLE_TIRTC_PEER_ID,
                                          TiRtcGetErrorStr(event.error));
                if (event.error != TIRTC_E_CACHE_EXPIRED) redial_at = xTaskGetTickCount() + pdMS_TO_TICKS(REDIAL_MS);
            }
            break;
        case EVENT_CONN_ERROR:
            /* Connections we turned away were disconnected already. */
            if (event.conn && event.conn == s_call) {
                end_call(event.error);
                if (calling_out()) redial_at = xTaskGetTickCount() + pdMS_TO_TICKS(REDIAL_MS);
            }
            break;
        }
    }
}

void app_main(void)
{
    if (!CONFIG_EXAMPLE_TIRTC_DEVICE_ID[0] || !CONFIG_EXAMPLE_TIRTC_DEVICE_SECRET[0]) {
        ESP_LOGE(TAG, "Set the device ID and secret key: idf.py menuconfig -> TiRTC intercom example");
        return;
    }

    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    ESP_ERROR_CHECK(korvo1_audio_init(CONFIG_EXAMPLE_SPEAKER_ATTENUATION_DB, CONFIG_EXAMPLE_MIC_GAIN_DB));
    const voice_config_t voice = {
        .stream_id = CONFIG_EXAMPLE_AUDIO_STREAM_ID,
        .echo_ducking = ECHO_DUCKING,
    };
    voice_start(&voice);

    ESP_ERROR_CHECK(network_wifi_connect(CONFIG_EXAMPLE_WIFI_SSID, CONFIG_EXAMPLE_WIFI_PASSWORD));
    network_sync_time();

    s_events = xQueueCreate(16, sizeof(event_t));
    xTaskCreate(call_task, "intercom", CALL_TASK_STACK, NULL, 5, NULL);
}
