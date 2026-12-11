/*
 * TiRTC command echo: the smallest TiRTC device, for every supported chip.
 *
 * The device joins Wi-Fi, sets its clock, goes online under its device ID and
 * waits for clients. Every command message a client sends comes back with the
 * same command word and payload, as the simulated device of the TiRTC CLI
 * does, so a TiRTC client app can be pointed at this board instead.
 *
 * TiRTC calls, in order:
 *   TiRtcSetOption(MAX_CONNECTIONS)       before TiRtcInit
 *   TiRtcInit()
 *   TiRtcSetOption(SERVICE_ENDPOINT, DEVICE_SECRET_KEY, CLIENT_ID)
 *   TiRtcStart(device_id, &callbacks)     result: TIRTC_EVENT_SYS_STARTED
 *   on_conn_accepted                      a client connected
 *   on_command -> TiRtcSendCommand        the echo
 *   on_conn_error -> TiRtcDisconnect      the client left
 *
 * SDK callbacks run on SDK threads and must not block: they post to a queue,
 * and the TiRTC task below does the work.
 */
#include <ctype.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_log.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "network.h"
#include "nvs_flash.h"
#include "sdkconfig.h"
#include "tirtc/tiRTC.h"

#define MAX_CLIENTS 2          /* a client that drops keeps its slot until the heartbeat times out */
#define MAX_ECHO_BYTES 4096    /* longer commands are logged, not echoed */
#define TIRTC_TASK_STACK 24576 /* TiRtcStart() talks to the service on the calling task */

static const char *TAG = "echo";

typedef enum {
    EVENT_STARTED,
    EVENT_STOPPED,
    EVENT_ACCEPTED,
    EVENT_COMMAND,
    EVENT_CONN_ERROR,
} event_kind_t;

typedef struct {
    event_kind_t kind;
    tirtc_conn_t conn;
    int error;     /* EVENT_CONN_ERROR */
    uint32_t cmdw; /* EVENT_COMMAND */
    uint32_t len;
    void *data;    /* EVENT_COMMAND: a copy of the payload, freed by the TiRTC task */
} event_t;

static QueueHandle_t s_events;
static tirtc_conn_t s_clients[MAX_CLIENTS];

static void post(event_t event)
{
    if (xQueueSend(s_events, &event, 0) != pdTRUE) {
        ESP_LOGW(TAG, "event queue full, event %d lost", event.kind);
        free(event.data);
    }
}

/* ---------------------------------------------------------------- SDK callbacks */

static void on_event(int event, const void *data, int len)
{
    if (event == TIRTC_EVENT_SYS_STARTED) post((event_t){.kind = EVENT_STARTED});
    else if (event == TIRTC_EVENT_SYS_STOPPED) post((event_t){.kind = EVENT_STOPPED});
    else if (event == TIRTC_EVENT_ACCESS_HIJACKING) ESP_LOGE(TAG, "service request was redirected (check the network)");
}

static void on_conn_accepted(tirtc_conn_t conn) { post((event_t){.kind = EVENT_ACCEPTED, .conn = conn}); }
static void on_conn_error(tirtc_conn_t conn, int error) { post((event_t){.kind = EVENT_CONN_ERROR, .conn = conn, .error = error}); }

static void on_command(tirtc_conn_t conn, uint32_t cmdw, const void *data, uint32_t len)
{
    event_t event = {.kind = EVENT_COMMAND, .conn = conn, .cmdw = cmdw, .len = len};
    /* The payload is only valid during the callback: keep a copy. */
    if (len > 0 && len <= MAX_ECHO_BYTES && (event.data = malloc(len)) != NULL) memcpy(event.data, data, len);
    post(event);
}

/* No camera or microphone in this example: refuse media. */
static int on_subscribe_audio(tirtc_conn_t conn, uint8_t stream_id) { return -1; }
static int on_subscribe_video(tirtc_conn_t conn, uint8_t stream_id) { return -1; }

static const TIRTCCALLBACKS s_callbacks = {
    .on_event = on_event,
    .on_conn_accepted = on_conn_accepted,
    .on_conn_error = on_conn_error,
    .on_command = on_command,
    .on_subscribe_audio = on_subscribe_audio,
    .on_subscribe_video = on_subscribe_video,
};

/* ------------------------------------------------------------------ TiRTC task */

static int client_slot(tirtc_conn_t conn)
{
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (s_clients[i] == conn) return i;
    }
    return -1;
}

static void echo(const event_t *event)
{
    /* Show the payload as text, dots for bytes that do not print. */
    char text[65];
    const uint32_t shown = event->data ? (event->len < sizeof(text) - 1 ? event->len : sizeof(text) - 1) : 0;
    for (uint32_t i = 0; i < shown; i++) {
        const unsigned char c = ((const unsigned char *)event->data)[i];
        text[i] = isprint(c) ? (char)c : '.';
    }
    text[shown] = '\0';
    ESP_LOGI(TAG, "command 0x%08" PRIx32 ", %" PRIu32 " bytes: \"%s\"%s", event->cmdw, event->len, text,
             event->len > shown ? " ..." : "");

    if (client_slot(event->conn) < 0) return; /* the client has left */
    if (event->len > 0 && !event->data) {
        ESP_LOGW(TAG, "not echoed: over %d bytes, or out of memory", MAX_ECHO_BYTES);
        return;
    }
    const int rc = TiRtcSendCommand(event->conn, event->cmdw, event->data, event->len);
    if (rc < 0) ESP_LOGW(TAG, "TiRtcSendCommand: %s", TiRtcGetErrorStr(rc));
}

static int start_tirtc(void)
{
    int clients = MAX_CLIENTS;
    int rc = TiRtcSetOption(TIRTC_OPT_MAX_CONNECTIONS, &clients, sizeof(clients));
    if (!rc) rc = TiRtcInit();
    if (!rc && CONFIG_EXAMPLE_TIRTC_SERVICE_ENDPOINT[0]) {
        rc = TiRtcSetOption(TIRTC_OPT_SERVICE_ENDPOINT, CONFIG_EXAMPLE_TIRTC_SERVICE_ENDPOINT,
                            sizeof(CONFIG_EXAMPLE_TIRTC_SERVICE_ENDPOINT));
    }
    /* Never log the secret key. */
    if (!rc) rc = TiRtcSetOption(TIRTC_OPT_DEVICE_SECRET_KEY, CONFIG_EXAMPLE_TIRTC_DEVICE_SECRET,
                                 sizeof(CONFIG_EXAMPLE_TIRTC_DEVICE_SECRET));
    /* A stable ID of this board, kept by the developer (here the chip name and
     * the Wi-Fi MAC). With the device ID it catches two boards given one ID. */
    if (!rc) {
        uint8_t mac[6] = {0};
        esp_wifi_get_mac(WIFI_IF_STA, mac);
        char client_id[32];
        snprintf(client_id, sizeof(client_id), CONFIG_IDF_TARGET "-%02x%02x%02x%02x%02x%02x", mac[0], mac[1],
                 mac[2], mac[3], mac[4], mac[5]);
        rc = TiRtcSetOption(TIRTC_OPT_CLIENT_ID, client_id, strlen(client_id) + 1);
    }
    if (!rc) rc = TiRtcStart(CONFIG_EXAMPLE_TIRTC_DEVICE_ID, &s_callbacks);
    return rc;
}

static void tirtc_task(void *arg)
{
    TiRtcLogSetLevel(CONFIG_EXAMPLE_TIRTC_LOG_LEVEL);
    ESP_LOGI(TAG, "TiRTC %s", TiRtcGetVersion());
    const int rc = start_tirtc();
    if (rc) {
        ESP_LOGE(TAG, "TiRTC did not start: %s", TiRtcGetErrorStr(rc));
        vTaskDelete(NULL);
    }

    for (;;) {
        event_t event;
        xQueueReceive(s_events, &event, portMAX_DELAY);
        int slot;
        switch (event.kind) {
        case EVENT_STARTED:
            ESP_LOGI(TAG, "online as %s, waiting for clients", CONFIG_EXAMPLE_TIRTC_DEVICE_ID);
            break;
        case EVENT_STOPPED:
            ESP_LOGW(TAG, "offline; the SDK reconnects by itself");
            break;
        case EVENT_ACCEPTED:
            slot = client_slot(NULL);
            if (slot < 0) { /* cannot happen with MAX_CONNECTIONS = MAX_CLIENTS */
                TiRtcDisconnect(event.conn);
                break;
            }
            s_clients[slot] = event.conn;
            ESP_LOGI(TAG, "client connected");
            break;
        case EVENT_COMMAND:
            echo(&event);
            free(event.data);
            break;
        case EVENT_CONN_ERROR:
            slot = client_slot(event.conn);
            if (slot >= 0) s_clients[slot] = NULL;
            TiRtcDisconnect(event.conn); /* the handle is not used after this */
            ESP_LOGI(TAG, "client left: %s", TiRtcGetErrorStr(event.error));
            break;
        }
    }
}

void app_main(void)
{
    if (!CONFIG_EXAMPLE_TIRTC_DEVICE_ID[0] || !CONFIG_EXAMPLE_TIRTC_DEVICE_SECRET[0]) {
        ESP_LOGE(TAG, "set the device ID and secret key: idf.py menuconfig -> TiRTC command echo example");
        return;
    }
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
    ESP_ERROR_CHECK(network_wifi_connect(CONFIG_EXAMPLE_WIFI_SSID, CONFIG_EXAMPLE_WIFI_PASSWORD));
    network_sync_time();

    s_events = xQueueCreate(16, sizeof(event_t));
    xTaskCreate(tirtc_task, "tirtc", TIRTC_TASK_STACK, NULL, 5, NULL);
}
