// SPDX-License-Identifier: MIT
/*
 * The platform's HTTP side: service discovery, the device report that
 * returns a verification code, and the device login that returns the
 * signaling token.
 *
 * Signed requests carry X-Device-Id, X-Timestamp (Unix seconds), X-Nonce
 * (16 hex digits) and X-Signature = Base64(HMAC-SHA256(device key,
 * device_id + timestamp + nonce)); the login also carries X-Mac. Replies are
 * {"code": <business code>, "msg": ..., "data": {...}}, business code 200 for
 * success. Neither tokens nor keys are logged.
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "cJSON.h"
#include "esp_http_client.h"
#include "esp_idf_version.h"
#include "esp_log.h"
#include "esp_random.h"
#include "sdkconfig.h"
#include "xt_internal.h"
#if CONFIG_MBEDTLS_CERTIFICATE_BUNDLE
#include "esp_crt_bundle.h"
#endif
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0)
#include "psa/crypto.h"
#else
#include "mbedtls/md.h"
#endif

static const char *TAG = "xiaotai";

#define HTTP_TIMEOUT_MS 15000
#define RESPONSE_MAX 2048 /* the largest reply: a token of up to 1 KB and its envelope */

typedef struct {
    const char *name;
    const char *value;
} header_t;

void xt_wipe(void *buffer, size_t size)
{
    volatile unsigned char *p = buffer;
    while (size--) *p++ = 0;
}

/* ------------------------------------------------------------------ HTTP */

/* GET when body is NULL, POST otherwise. The reply is nul-terminated. */
static esp_err_t http_call(const char *url, const char *body, const header_t *headers, size_t header_count,
                           char *response, size_t response_size, int *status)
{
    *status = 0;
    response[0] = '\0';
    const esp_http_client_config_t config = {
        .url = url,
        .method = body ? HTTP_METHOD_POST : HTTP_METHOD_GET,
        .timeout_ms = HTTP_TIMEOUT_MS,
        .buffer_size = 1024,
        .buffer_size_tx = 1024,
#if CONFIG_MBEDTLS_CERTIFICATE_BUNDLE
        .crt_bundle_attach = esp_crt_bundle_attach,
#endif
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) return ESP_ERR_NO_MEM;
    if (body) esp_http_client_set_header(client, "Content-Type", "application/json");
    for (size_t i = 0; i < header_count; i++) esp_http_client_set_header(client, headers[i].name, headers[i].value);

    const int body_length = body ? (int)strlen(body) : 0;
    esp_err_t err = esp_http_client_open(client, body_length);
    if (err == ESP_OK && body_length > 0 && esp_http_client_write(client, body, body_length) != body_length)
        err = ESP_FAIL;
    if (err == ESP_OK && esp_http_client_fetch_headers(client) < 0) err = ESP_FAIL;
    if (err == ESP_OK) {
        const int length = esp_http_client_read_response(client, response, (int)response_size - 1);
        if (length < 0) {
            err = ESP_FAIL;
        } else {
            response[length] = '\0';
            if (!esp_http_client_is_complete_data_received(client)) err = ESP_ERR_INVALID_SIZE;
        }
    }
    if (err == ESP_OK) *status = esp_http_client_get_status_code(client);
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    return err;
}

static bool copy_string(const cJSON *object, const char *name, char *out, size_t size)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(object, name);
    if (!cJSON_IsString(item) || !item->valuestring || !item->valuestring[0]) return false;
    const size_t length = strlen(item->valuestring);
    if (length >= size) return false;
    memcpy(out, item->valuestring, length + 1);
    return true;
}

/* Parses a business reply: its code, and its "data" object (NULL if none).
 * The caller deletes *root. */
static int business_reply(const char *response, cJSON **root, const cJSON **data)
{
    *root = cJSON_Parse(response);
    *data = NULL;
    const cJSON *code = cJSON_GetObjectItemCaseSensitive(*root, "code");
    const cJSON *object = cJSON_GetObjectItemCaseSensitive(*root, "data");
    if (cJSON_IsObject(object)) *data = object;
    return cJSON_IsNumber(code) ? code->valueint : -1;
}

/* ------------------------------------------------------------- signature */

static size_t base64(const uint8_t *in, size_t length, char *out, size_t size)
{
    static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const size_t needed = ((length + 2) / 3) * 4;
    if (needed + 1 > size) return 0;
    size_t o = 0;
    for (size_t i = 0; i < length; i += 3) {
        const uint32_t group = (uint32_t)in[i] << 16 | (i + 1 < length ? (uint32_t)in[i + 1] << 8 : 0) |
                               (i + 2 < length ? in[i + 2] : 0);
        out[o++] = alphabet[(group >> 18) & 63];
        out[o++] = alphabet[(group >> 12) & 63];
        out[o++] = i + 1 < length ? alphabet[(group >> 6) & 63] : '=';
        out[o++] = i + 2 < length ? alphabet[group & 63] : '=';
    }
    out[o] = '\0';
    return o;
}

static esp_err_t hmac_sha256(const char *key, const char *text, uint8_t digest[32])
{
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0)
    psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
    mbedtls_svc_key_id_t key_id = MBEDTLS_SVC_KEY_ID_INIT;
    psa_set_key_type(&attributes, PSA_KEY_TYPE_HMAC);
    psa_set_key_usage_flags(&attributes, PSA_KEY_USAGE_SIGN_MESSAGE);
    psa_set_key_algorithm(&attributes, PSA_ALG_HMAC(PSA_ALG_SHA_256));
    psa_status_t status = psa_crypto_init();
    if (status == PSA_SUCCESS) status = psa_import_key(&attributes, (const uint8_t *)key, strlen(key), &key_id);
    psa_reset_key_attributes(&attributes);
    if (status != PSA_SUCCESS) return ESP_FAIL;
    size_t length = 0;
    status = psa_mac_compute(key_id, PSA_ALG_HMAC(PSA_ALG_SHA_256), (const uint8_t *)text, strlen(text), digest, 32,
                             &length);
    const psa_status_t destroyed = psa_destroy_key(key_id);
    return status == PSA_SUCCESS && destroyed == PSA_SUCCESS && length == 32 ? ESP_OK : ESP_FAIL;
#else
    const mbedtls_md_info_t *sha256 = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    return sha256 && mbedtls_md_hmac(sha256, (const unsigned char *)key, strlen(key), (const unsigned char *)text,
                                     strlen(text), digest) == 0
               ? ESP_OK
               : ESP_FAIL;
#endif
}

typedef struct {
    char timestamp[24];
    char nonce[17];
    char signature[48]; /* Base64 of 32 bytes: 44 characters */
} signature_t;

static esp_err_t sign(const xt_identity_t *identity, signature_t *out)
{
    snprintf(out->timestamp, sizeof(out->timestamp), "%lld", (long long)time(NULL));
    snprintf(out->nonce, sizeof(out->nonce), "%08" PRIx32 "%08" PRIx32, esp_random(), esp_random());
    char text[XIAOTAI_DEVICE_ID_MAX + sizeof(out->timestamp) + sizeof(out->nonce)];
    snprintf(text, sizeof(text), "%s%s%s", identity->device_id, out->timestamp, out->nonce);
    uint8_t digest[32];
    esp_err_t err = hmac_sha256(identity->device_key, text, digest);
    if (err == ESP_OK && !base64(digest, sizeof(digest), out->signature, sizeof(out->signature))) err = ESP_FAIL;
    xt_wipe(digest, sizeof(digest));
    return err;
}

/* -------------------------------------------------------------- requests */

xt_result_t xt_discover(const char *url, xt_services_t *services)
{
    char *response = malloc(RESPONSE_MAX);
    if (!response) return XT_FAILED;
    int status = 0;
    esp_err_t err = http_call(url, NULL, NULL, 0, response, RESPONSE_MAX, &status);
    xt_result_t result = XT_FAILED;
    if (err == ESP_OK && status == 200) {
        cJSON *root = cJSON_Parse(response);
        memset(services, 0, sizeof(*services));
        if (copy_string(root, "device-srv", services->device, sizeof(services->device)) &&
            copy_string(root, "mqtt-srv", services->mqtt, sizeof(services->mqtt))) {
            (void)copy_string(root, "tirtc-srv", services->tirtc, sizeof(services->tirtc));
            result = XT_OK;
        } else {
            ESP_LOGW(TAG, "discovery: reply without the device or signaling service");
        }
        cJSON_Delete(root);
    } else {
        ESP_LOGW(TAG, "discovery failed: %s, HTTP %d", esp_err_to_name(err), status);
    }
    free(response);
    return result;
}

xt_result_t xt_report(const xt_services_t *services, const char *mac_text, const xt_identity_t *identity,
                      xt_report_t *report, int *business_code)
{
    *business_code = -1;
    char url[XT_URL_MAX + 32];
    char body[64];
    snprintf(url, sizeof(url), "%s/v1/device/report", services->device);
    snprintf(body, sizeof(body), "{\"mac\":\"%s\"}", mac_text);

    signature_t signature;
    header_t headers[4];
    size_t header_count = 0;
    if (identity) {
        if (sign(identity, &signature) != ESP_OK) return XT_FAILED;
        headers[0] = (header_t){"X-Device-Id", identity->device_id};
        headers[1] = (header_t){"X-Timestamp", signature.timestamp};
        headers[2] = (header_t){"X-Nonce", signature.nonce};
        headers[3] = (header_t){"X-Signature", signature.signature};
        header_count = 4;
    }
    char *response = malloc(RESPONSE_MAX);
    if (!response) return XT_FAILED;
    int status = 0;
    const esp_err_t err = http_call(url, body, headers, header_count, response, RESPONSE_MAX, &status);
    xt_result_t result = XT_FAILED;
    if (err == ESP_OK) {
        cJSON *root;
        const cJSON *data;
        *business_code = business_reply(response, &root, &data);
        memset(report, 0, sizeof(*report));
        if (status == 200 && *business_code == XT_CODE_OK && data &&
            copy_string(data, "code", report->code, sizeof(report->code)) &&
            copy_string(data, "temp_token", report->temp_token, sizeof(report->temp_token)) &&
            copy_string(data, "temp_client_id", report->temp_client_id, sizeof(report->temp_client_id))) {
            result = XT_OK;
        } else if (*business_code == XT_CODE_CODE_ACTIVE) {
            result = XT_CODE_ACTIVE;
        } else if (*business_code == XT_CODE_UNBOUND) {
            result = XT_UNBOUND;
        }
        cJSON_Delete(root);
        if (result != XT_OK) xt_wipe(report, sizeof(*report));
    }
    if (result == XT_FAILED)
        ESP_LOGW(TAG, "report failed: %s, HTTP %d, code %d", esp_err_to_name(err), status, *business_code);
    xt_wipe(response, RESPONSE_MAX);
    free(response);
    return result;
}

xt_result_t xt_login(const xt_services_t *services, const char *mac_text, const xt_identity_t *identity,
                     char *token, size_t token_size, int *business_code)
{
    *business_code = -1;
    token[0] = '\0';
    char url[XT_URL_MAX + 32];
    snprintf(url, sizeof(url), "%s/v1/device/token", services->device);
    signature_t signature;
    if (sign(identity, &signature) != ESP_OK) return XT_FAILED;
    const header_t headers[] = {
        {"X-Device-Id", identity->device_id}, {"X-Timestamp", signature.timestamp},
        {"X-Nonce", signature.nonce},         {"X-Mac", mac_text},
        {"X-Signature", signature.signature},
    };
    char *response = malloc(RESPONSE_MAX);
    if (!response) return XT_FAILED;
    int status = 0;
    const esp_err_t err =
        http_call(url, "", headers, sizeof(headers) / sizeof(headers[0]), response, RESPONSE_MAX, &status);
    xt_result_t result = XT_FAILED;
    if (err == ESP_OK) {
        /* An unbound device is told so in the body, whatever the HTTP status. */
        cJSON *root;
        const cJSON *data;
        *business_code = business_reply(response, &root, &data);
        if (status == 200 && *business_code == XT_CODE_OK && data &&
            copy_string(data, "mqtt_token", token, token_size)) {
            result = XT_OK;
        } else if (*business_code == XT_CODE_UNBOUND) {
            result = XT_UNBOUND;
        }
        cJSON_Delete(root);
    }
    if (result == XT_FAILED)
        ESP_LOGW(TAG, "login failed: %s, HTTP %d, code %d", esp_err_to_name(err), status, *business_code);
    xt_wipe(response, RESPONSE_MAX);
    free(response);
    return result;
}

/* ----------------------------------------------------------------- token */

static int base64url_value(char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '-' || c == '+') return 62;
    if (c == '_' || c == '/') return 63;
    return -1;
}

bool xt_token_expiry(const char *token, int64_t *expiry)
{
    /* header.payload.signature, the payload Base64url-encoded JSON. */
    const char *payload = strchr(token, '.');
    const char *end = payload ? strchr(payload + 1, '.') : NULL;
    if (!payload || !end || end == payload + 1) return false;
    payload++;
    const size_t length = (size_t)(end - payload);
    char *json = malloc(length * 3 / 4 + 2);
    if (!json) return false;
    size_t size = 0;
    uint32_t group = 0;
    unsigned bits = 0;
    bool ok = true;
    for (const char *p = payload; p < end && *p != '='; p++) {
        const int value = base64url_value(*p);
        if (value < 0) {
            ok = false;
            break;
        }
        group = (group << 6) | (uint32_t)value;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            json[size++] = (char)((group >> bits) & 0xff);
        }
    }
    json[size] = '\0';
    cJSON *root = ok ? cJSON_Parse(json) : NULL;
    const cJSON *exp = cJSON_GetObjectItemCaseSensitive(root, "exp");
    ok = cJSON_IsNumber(exp) && exp->valuedouble > 0;
    if (ok) *expiry = (int64_t)exp->valuedouble;
    cJSON_Delete(root);
    xt_wipe(json, size);
    free(json);
    return ok;
}
