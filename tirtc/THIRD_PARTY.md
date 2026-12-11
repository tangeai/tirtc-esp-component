# Third-party software

## Mbed TLS 3.2.1

Every TiRTC library whose contract says `"crypto_mode": "bundled"` contains the
cryptographic functions of Mbed TLS 3.2.1 (AES, DES, SHA-1, SHA-256, MD5, HMAC)
under its own symbol prefix, so they do not clash with the Mbed TLS of ESP-IDF.
That is every library except the ESP-IDF 5.5 ones for ESP32-S3, ESP32-P4 (both
chip revisions) and ESP32-C3.

- Project: https://github.com/Mbed-TLS/mbedtls
- License: Apache License 2.0, reproduced in [licenses/MBEDTLS-LICENSE](licenses/MBEDTLS-LICENSE)

The ESP-IDF 5.5 libraries for ESP32-S3, ESP32-P4 and ESP32-C3
(`"crypto_mode": "required"`) call the Mbed TLS of ESP-IDF instead and contain
no copy of it.
