// SPDX-License-Identifier: MIT
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "xiaotai.h"

#define XT_URL_MAX 256
#define XT_TOKEN_MAX 1024
#define XT_MAC_TEXT_MAX 17 /* "AA:BB:CC:DD:EE:FF" */

/* Platform business codes. */
#define XT_CODE_OK 200
#define XT_CODE_UNBOUND 6006      /* the identity was unbound on the server */
#define XT_CODE_CODE_ACTIVE 40901 /* the previous code is still valid */

typedef struct {
    char device[XT_URL_MAX];  /* device service: report, login */
    char mqtt[XT_URL_MAX];    /* signaling broker */
    char tirtc[XIAOTAI_ENDPOINT_MAX + 1];
} xt_services_t;

typedef struct {
    char device_id[XIAOTAI_DEVICE_ID_MAX + 1];
    char device_key[XIAOTAI_DEVICE_SECRET_MAX + 1];
} xt_identity_t;

typedef struct {
    char code[XIAOTAI_CODE_MAX + 1];
    char temp_token[XT_TOKEN_MAX];
    char temp_client_id[XIAOTAI_CLIENT_ID_MAX + 1];
} xt_report_t;

/* Outcome of a platform exchange. */
typedef enum {
    XT_OK,
    XT_FAILED,       /* network, HTTP or a malformed reply: try again later */
    XT_UNBOUND,      /* business code 6006 */
    XT_CODE_ACTIVE,  /* business code 40901 */
} xt_result_t;

/* xt_http.c */
xt_result_t xt_discover(const char *url, xt_services_t *services);
/* identity NULL: first binding (unsigned); otherwise signed with it. */
xt_result_t xt_report(const xt_services_t *services, const char *mac_text, const xt_identity_t *identity,
                      xt_report_t *report, int *business_code);
xt_result_t xt_login(const xt_services_t *services, const char *mac_text, const xt_identity_t *identity,
                     char *token, size_t token_size, int *business_code);
/* The "exp" claim (Unix seconds) of a platform token; false when it has none. */
bool xt_token_expiry(const char *token, int64_t *expiry);
void xt_wipe(void *buffer, size_t size);

/* xt_store.c */
esp_err_t xt_store_load(xt_identity_t *identity); /* ESP_ERR_NOT_FOUND: none stored */
esp_err_t xt_store_save(const xt_identity_t *identity);
esp_err_t xt_store_erase(void);
