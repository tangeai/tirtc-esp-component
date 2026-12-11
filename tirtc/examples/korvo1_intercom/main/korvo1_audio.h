/*
 * Audio of the ESP32-S31-Korvo-1: ES8389 codec on I2C0 and I2S0, NS4150B
 * amplifiers on GPIO7. 16 kHz, 16-bit.
 */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#define KORVO1_AUDIO_RATE_HZ 16000

/* Starts I2C, I2S, the codec and the amplifiers. */
esp_err_t korvo1_audio_init(int speaker_attenuation_db, int mic_gain_db);

/* Blocks until <frames> frames are captured: the left microphone and the
 * codec's loopback of what the speakers play (the echo reference). */
esp_err_t korvo1_audio_read(int16_t *mic, int16_t *reference, size_t frames);

/* Blocks until <frames> mono frames are queued for both speakers. */
esp_err_t korvo1_audio_write(const int16_t *mono, size_t frames);
