/*
 * Voice of the intercom: microphone to G.711 A-law (8 kHz) on one TiRTC audio
 * stream, and the peer's A-law audio to the speakers.
 */
#pragma once
#include <stdbool.h>
#include "tirtc/tiRTC.h"

typedef struct {
    uint8_t stream_id; /* audio stream this device sends on */
    bool echo_ducking; /* lower the microphone while the speakers play */
} voice_config_t;

/* Starts the capture and playback tasks. Sends nothing until a connection is set. */
void voice_start(const voice_config_t *config);

/* The connection that carries the call, or NULL. After voice_set_connection(NULL)
 * returns, no capture task uses the old handle and it may be disconnected. */
void voice_set_connection(tirtc_conn_t conn);

/* TIRTCCALLBACKS.on_audio. Runs on an SDK thread: copies the frame and returns. */
void voice_on_audio(tirtc_conn_t conn, const TIRTCFRAMEINFO *frame, void *data);
