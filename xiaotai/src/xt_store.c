// SPDX-License-Identifier: MIT
/* The identity in NVS: namespace CONFIG_XIAOTAI_NVS_NAMESPACE, keys
 * "device_id" and "device_key". NVS stores it in plain text unless the
 * application enables NVS encryption. */
#include <string.h>
#include "nvs.h"
#include "sdkconfig.h"
#include "xt_internal.h"

#define KEY_ID "device_id"
#define KEY_SECRET "device_key"

esp_err_t xt_store_load(xt_identity_t *identity)
{
    memset(identity, 0, sizeof(*identity));
    nvs_handle_t handle;
    esp_err_t err = nvs_open(CONFIG_XIAOTAI_NVS_NAMESPACE, NVS_READONLY, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) return ESP_ERR_NOT_FOUND;
    if (err != ESP_OK) return err;
    size_t size = sizeof(identity->device_id);
    err = nvs_get_str(handle, KEY_ID, identity->device_id, &size);
    if (err == ESP_OK) {
        size = sizeof(identity->device_key);
        err = nvs_get_str(handle, KEY_SECRET, identity->device_key, &size);
    }
    nvs_close(handle);
    if (err == ESP_OK && (!identity->device_id[0] || !identity->device_key[0])) err = ESP_ERR_NVS_NOT_FOUND;
    if (err != ESP_OK) xt_wipe(identity, sizeof(*identity));
    return err == ESP_ERR_NVS_NOT_FOUND ? ESP_ERR_NOT_FOUND : err;
}

esp_err_t xt_store_save(const xt_identity_t *identity)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open(CONFIG_XIAOTAI_NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) return err;
    err = nvs_set_str(handle, KEY_ID, identity->device_id);
    if (err == ESP_OK) err = nvs_set_str(handle, KEY_SECRET, identity->device_key);
    if (err == ESP_OK) err = nvs_commit(handle);
    nvs_close(handle);
    if (err != ESP_OK) return err;

    /* Read it back: nothing is acknowledged to the platform that is not stored. */
    xt_identity_t stored;
    err = xt_store_load(&stored);
    if (err == ESP_OK && (strcmp(stored.device_id, identity->device_id) != 0 ||
                          strcmp(stored.device_key, identity->device_key) != 0))
        err = ESP_ERR_INVALID_CRC;
    xt_wipe(&stored, sizeof(stored));
    return err;
}

esp_err_t xt_store_erase(void)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open(CONFIG_XIAOTAI_NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) return ESP_OK;
    if (err != ESP_OK) return err;
    err = nvs_erase_all(handle);
    if (err == ESP_OK) err = nvs_commit(handle);
    nvs_close(handle);
    return err;
}
