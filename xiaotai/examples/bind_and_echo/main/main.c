/*
 * XiaoTai bind and echo: a board gets its identity with a 6-digit code and
 * goes online in TiRTC, for every supported chip.
 *
 * First boot: the board joins Wi-Fi and prints a 6-digit code. Enter it in
 * the XiaoTai mini program (Add device -> Bind with a code). The board
 * receives its identity, keeps it in NVS and goes online; later boots go
 * online directly. Online, it answers every TiRTC command message with the
 * same command word and payload, as command_echo in the TiRTC component does.
 *
 *   xiaotai_start()                 XiaoTai task: code, binding, login
 *   XIAOTAI_EVENT_CODE              show the code
 *   XIAOTAI_EVENT_READY             xiaotai_get_identity() -> start TiRTC
 *   TiRtcStart(device_id)           with the identity's secret key, client ID
 *                                   and endpoint
 *   on_command -> TiRtcSendCommand  the echo
 *
 * XiaoTai events run on the XiaoTai task and TiRTC callbacks on SDK threads;
 * both only post to a queue, and the TiRTC task below does the work.
 */
#include <ctype.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "network.h"
#include "nvs_flash.h"
#include "sdkconfig.h"
#include "tirtc/tiRTC.h"
#include "xiaotai.h"

#define MAX_CLIENTS 2          /* a client that drops keeps its slot until the heartbeat times out */
#define MAX_ECHO_BYTES 4096    /* longer commands are logged, not echoed */
#define TIRTC_TASK_STACK 24576 /* TiRtcStart() talks to the service on the calling task */

static const char *TAG = "example";

typedef enum {
    EVENT_READY,   /* XiaoTai: the identity is there */
    EVENT_STARTED, /* TiRTC from here on */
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
static char s_device_id[XIAOTAI_DEVICE_ID_MAX + 1];

static void post(event_t event)
{
    if (xQueueSend(s_events, &event, 0) != pdTRUE) {
        ESP_LOGW(TAG, "event queue full, event %d lost", event.kind);
        free(event.data);
    }
}

/* ------------------------------------------------------------- XiaoTai events */

static void on_xiaotai(const xiaotai_event_t *event, void *ctx)
{
    switch (event->id) {
    case XIAOTAI_EVENT_CODE:
        /* A product shows it on its screen or speaks it. */
        ESP_LOGI(TAG, "+--------------------------------------------------+");
        ESP_LOGI(TAG, "|  XiaoTai code  %-8s  valid for %3" PRIu32 " s          |", event->code, event->seconds_left);
        ESP_LOGI(TAG, "|  Mini program: Add device -> Bind with a code    |");
        ESP_LOGI(TAG, "+--------------------------------------------------+");
        break;
    case XIAOTAI_EVENT_READY:
        post((event_t){.kind = EVENT_READY});
        break;
    case XIAOTAI_EVENT_MESSAGE:
        ESP_LOGI(TAG, "platform %s, %u bytes", event->command ? "command" : "notification", (unsigned)event->json_len);
        break;
    default:
        break; /* the component logs the rest */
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

static int start_tirtc(const xiaotai_identity_t *identity)
{
    int clients = MAX_CLIENTS;
    int rc = TiRtcSetOption(TIRTC_OPT_MAX_CONNECTIONS, &clients, sizeof(clients));
    if (!rc) rc = TiRtcInit();
    /* The endpoint the platform names for this device; without one, the SDK's
     * built-in endpoint. */
    if (!rc && identity->tirtc_endpoint[0]) {
        if (!TIRTC_SDK_SSL_SUPPORT && !strncmp(identity->tirtc_endpoint, "https://", 8)) {
            ESP_LOGW(TAG, "this TiRTC library takes http:// only; using its built-in endpoint");
        } else {
            rc = TiRtcSetOption(TIRTC_OPT_SERVICE_ENDPOINT, identity->tirtc_endpoint,
                                strlen(identity->tirtc_endpoint) + 1);
        }
    }
    /* Never log the secret key. */
    if (!rc) rc = TiRtcSetOption(TIRTC_OPT_DEVICE_SECRET_KEY, identity->device_secret,
                                 strlen(identity->device_secret) + 1);
    if (!rc) rc = TiRtcSetOption(TIRTC_OPT_CLIENT_ID, identity->client_id, strlen(identity->client_id) + 1);
    if (!rc) rc = TiRtcStart(identity->device_id, &s_callbacks);
    return rc;
}

static void tirtc_task(void *arg)
{
    TiRtcLogSetLevel(CONFIG_EXAMPLE_TIRTC_LOG_LEVEL);
    ESP_LOGI(TAG, "TiRTC %s", TiRtcGetVersion());
    bool started = false;

    for (;;) {
        event_t event;
        xQueueReceive(s_events, &event, portMAX_DELAY);
        int slot;
        switch (event.kind) {
        case EVENT_READY: {
            if (started) break;
            xiaotai_identity_t *identity = calloc(1, sizeof(*identity));
            if (!identity || xiaotai_get_identity(identity) != ESP_OK) {
                ESP_LOGE(TAG, "no identity");
                free(identity);
                break;
            }
            strlcpy(s_device_id, identity->device_id, sizeof(s_device_id));
            const int rc = start_tirtc(identity);
            memset(identity, 0, sizeof(*identity)); /* the secret key */
            free(identity);
            if (rc) {
                ESP_LOGE(TAG, "TiRTC did not start: %s", TiRtcGetErrorStr(rc));
                break;
            }
            started = true;
            break;
        }
        case EVENT_STARTED:
            ESP_LOGI(TAG, "TiRTC online as %s, waiting for clients", s_device_id);
            break;
        case EVENT_STOPPED:
            ESP_LOGW(TAG, "TiRTC offline; the SDK reconnects by itself");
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
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        /* This also erases a stored identity: the board then binds again. */
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
#if CONFIG_EXAMPLE_FORGET_IDENTITY
    ESP_ERROR_CHECK(xiaotai_forget());
#endif
    ESP_ERROR_CHECK(network_wifi_connect(CONFIG_EXAMPLE_WIFI_SSID, CONFIG_EXAMPLE_WIFI_PASSWORD));

    s_events = xQueueCreate(16, sizeof(event_t));
    xTaskCreate(tirtc_task, "tirtc", TIRTC_TASK_STACK, NULL, 5, NULL);
    const xiaotai_config_t config = {.on_event = on_xiaotai};
    ESP_ERROR_CHECK(xiaotai_start(&config));
}
