// SPDX-License-Identifier: MIT
#pragma once
/*
 * XiaoTai: an ESP32 device gets its identity from the XiaoTai open platform
 * and stays online.
 *
 * First boot. The device reports itself and receives a 6-digit code
 * (XIAOTAI_EVENT_CODE). The user enters the code in the XiaoTai mini program;
 * the platform then sends the device its identity, which is stored in NVS
 * (XIAOTAI_EVENT_BOUND). An unused code expires after about three minutes
 * and a new one follows by itself.
 *
 * Every boot with an identity. The device logs in (XIAOTAI_EVENT_READY) and
 * keeps a connection to the platform (XIAOTAI_EVENT_ONLINE / OFFLINE),
 * reconnecting by itself. The identity is also the device's TiRTC license:
 * after READY, xiaotai_get_identity() gives the device ID, secret key, client
 * ID and TiRTC endpoint to pass to TiRtcStart().
 *
 * When the user removes the device in the mini program, the device hears it
 * (XIAOTAI_EVENT_UNBOUND) and shows a new code; binding it again keeps the
 * same device ID.
 *
 * The application brings up the network (Wi-Fi, or Ethernet) and NVS
 * (nvs_flash_init) and then calls xiaotai_start(). The component sets the
 * clock over NTP when nothing else has, and keeps everything else on its own
 * task. Secrets (the secret key, the tokens) are never logged.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define XIAOTAI_CODE_MAX 16          /* the 6-digit code; the platform may lengthen it */
#define XIAOTAI_DEVICE_ID_MAX 64
#define XIAOTAI_DEVICE_SECRET_MAX 256
#define XIAOTAI_CLIENT_ID_MAX 64
#define XIAOTAI_ENDPOINT_MAX 256

typedef enum {
    /* A code is ready: show or speak event->code. It is valid for
     * event->seconds_left seconds. */
    XIAOTAI_EVENT_CODE,
    /* The code ran out unused; a new XIAOTAI_EVENT_CODE follows. */
    XIAOTAI_EVENT_CODE_EXPIRED,
    /* The platform gave this device its identity (first binding) or kept the
     * stored one (binding again after XIAOTAI_EVENT_UNBOUND); it is in NVS. */
    XIAOTAI_EVENT_BOUND,
    /* The identity is valid: xiaotai_get_identity() works from now on. Once
     * per boot. */
    XIAOTAI_EVENT_READY,
    /* Connected to the platform; OFFLINE when the connection drops (the
     * component reconnects by itself). */
    XIAOTAI_EVENT_ONLINE,
    XIAOTAI_EVENT_OFFLINE,
    /* The user removed this device in the mini program. A new code follows. */
    XIAOTAI_EVENT_UNBOUND,
    /* A message from the platform: event->json, event->json_len bytes (also
     * nul-terminated). event->command is true for a command (already
     * acknowledged to the platform), false for a notification. */
    XIAOTAI_EVENT_MESSAGE,
} xiaotai_event_id_t;

typedef struct {
    xiaotai_event_id_t id;
    const char *code;      /* XIAOTAI_EVENT_CODE */
    uint32_t seconds_left; /* XIAOTAI_EVENT_CODE */
    const char *json;      /* XIAOTAI_EVENT_MESSAGE */
    size_t json_len;
    bool command;
} xiaotai_event_t;

/* Runs on the XiaoTai task. Keep it short: the platform connection waits
 * while it runs. The event and its strings are valid only during the call. */
typedef void (*xiaotai_event_cb_t)(const xiaotai_event_t *event, void *ctx);

typedef struct {
    /* NULL: CONFIG_XIAOTAI_DISCOVERY_URL (menuconfig -> XiaoTai). */
    const char *discovery_url;
    /* The MAC the platform knows this device by. All zero: the Wi-Fi station
     * MAC (on ESP32-P4, that of the Wi-Fi chip on the board), or the base MAC
     * without Wi-Fi. Keep it the same across boots and firmware versions. */
    uint8_t mac[6];
    xiaotai_event_cb_t on_event;
    void *ctx;
} xiaotai_config_t;

typedef struct {
    char device_id[XIAOTAI_DEVICE_ID_MAX + 1];
    char device_secret[XIAOTAI_DEVICE_SECRET_MAX + 1];
    /* "<chip>-<mac>": a stable ID of this board for TIRTC_OPT_CLIENT_ID. */
    char client_id[XIAOTAI_CLIENT_ID_MAX + 1];
    /* For TIRTC_OPT_SERVICE_ENDPOINT. "" when the platform names none: then
     * leave the option unset (the SDK's built-in endpoint). */
    char tirtc_endpoint[XIAOTAI_ENDPOINT_MAX + 1];
} xiaotai_identity_t;

/* Starts the XiaoTai task. Once per boot. The network may still be coming up:
 * the task waits for an IP address. */
esp_err_t xiaotai_start(const xiaotai_config_t *config);

/* Copies the identity. ESP_ERR_INVALID_STATE before XIAOTAI_EVENT_READY.
 * The secret key is in the copy: wipe it when done, never log it. */
esp_err_t xiaotai_get_identity(xiaotai_identity_t *identity);

/* Erases the stored identity (for development, or a factory reset); restart
 * afterwards and the device shows a new code. To move a device to another
 * account, remove it in the mini program instead. */
esp_err_t xiaotai_forget(void);

#ifdef __cplusplus
}
#endif
