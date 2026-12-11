# XiaoTai: device identity through a 6-digit code, and the platform connection.
# ESP-IDF 5.5 ships MQTT and cJSON; from 6.0 on they come from the component
# registry (idf_component.yml).
set(priv_requires esp_event esp_http_client esp_netif esp_timer esp_wifi mbedtls nvs_flash)
if(IDF_VERSION_MAJOR LESS 6)
    list(APPEND priv_requires mqtt json)
endif()

idf_component_register(SRCS "src/xiaotai.c" "src/xt_http.c" "src/xt_store.c"
                       INCLUDE_DIRS "include"
                       PRIV_INCLUDE_DIRS "src"
                       REQUIRES esp_common
                       PRIV_REQUIRES ${priv_requires})
