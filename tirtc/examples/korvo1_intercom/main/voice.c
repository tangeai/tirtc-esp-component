/*
 * Capture: 20 ms of 16 kHz microphone -> half-band low-pass to 8 kHz ->
 * G.711 A-law -> TiRtcSendAudioStream on the configured stream.
 * Playback: A-law frames from the SDK callback -> ring buffer -> playback task
 * decodes, interpolates to 16 kHz and writes both speakers.
 *
 * Echo: the codec loops the speaker signal back into capture. With
 * echo_ducking the microphone is lowered by 18 dB while that loopback carries
 * sound, so the peer does not hear itself. This is a simple half-duplex
 * measure; a product would run an acoustic echo canceller (for example
 * esp-sr's AFE) on the microphone and reference channels instead.
 */
#include "voice.h"

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "g711.h"
#include "korvo1_audio.h"

#define BLOCK_MS 20
#define FRAMES_16K (KORVO1_AUDIO_RATE_HZ * BLOCK_MS / 1000) /* 320 */
#define FRAMES_8K (FRAMES_16K / 2)                           /* 160, one A-law byte each */
#define RING_BYTES (FRAMES_8K * 25)                          /* 500 ms */
#define PREBUFFER_BYTES (FRAMES_8K * 3)                      /* start playing at 60 ms */
#define LATENCY_CAP_BYTES (FRAMES_8K * 15)                   /* drop beyond 300 ms */
#define DUCK_LEVEL 100                                       /* mean |reference| that counts as playing */
#define DUCK_HOLD_BLOCKS 10                                  /* keep the mic down 200 ms after */
#define STATS_BLOCKS (10000 / BLOCK_MS)

static const char *TAG = "voice";

static voice_config_t s_config;
static SemaphoreHandle_t s_lock;    /* held while the capture task sends on s_conn */
static tirtc_conn_t s_conn;         /* written under s_lock, read atomically */
static StreamBufferHandle_t s_ring; /* A-law bytes from the peer; one writer, one reader */
static volatile bool s_flush;
static uint32_t s_sent, s_send_errors, s_received, s_dropped, s_underruns;

/* 7-tap half-band low-pass (-1, 0, 9, 16, 9, 0, -1) / 32. */
typedef struct {
    int16_t history[6];
} decimator_t;

typedef struct {
    int16_t history[3];
} interpolator_t;

static inline int16_t clamp16(int32_t v)
{
    return v > INT16_MAX ? INT16_MAX : v < INT16_MIN ? INT16_MIN : (int16_t)v;
}

/* <count> 16 kHz samples (even) to count / 2 samples at 8 kHz. */
static void decimate(decimator_t *d, const int16_t *in, size_t count, int16_t *out)
{
    int16_t buffer[6 + FRAMES_16K];
    memcpy(buffer, d->history, sizeof(d->history));
    memcpy(buffer + 6, in, count * sizeof(int16_t));
    for (size_t m = 0; m < count / 2; ++m) {
        const int16_t *x = &buffer[2 * m + 3];
        const int32_t acc = 16 * x[0] + 9 * (x[-1] + x[1]) - (x[-3] + x[3]);
        out[m] = clamp16((acc + 16) >> 5);
    }
    memcpy(d->history, buffer + count, sizeof(d->history));
}

/* <count> 8 kHz samples to 2 * count samples at 16 kHz. */
static void interpolate(interpolator_t *p, const int16_t *in, size_t count, int16_t *out)
{
    int16_t buffer[3 + FRAMES_8K];
    memcpy(buffer, p->history, sizeof(p->history));
    memcpy(buffer + 3, in, count * sizeof(int16_t));
    for (size_t k = 0; k < count; ++k) {
        const int16_t *x = &buffer[k + 1];
        out[2 * k] = x[0];
        out[2 * k + 1] = clamp16((9 * (x[0] + x[1]) - (x[-1] + x[2]) + 8) >> 4);
    }
    memcpy(p->history, buffer + count, sizeof(p->history));
}

static void count_up(uint32_t *counter, uint32_t amount)
{
    __atomic_fetch_add(counter, amount, __ATOMIC_RELAXED);
}

static void capture_task(void *arg)
{
    static int16_t mic[FRAMES_16K], reference[FRAMES_16K], narrow[FRAMES_8K];
    static uint8_t alaw[FRAMES_8K];
    decimator_t decimator = {0};
    uint32_t timestamp_ms = 0, blocks = 0;
    int hold = 0;

    for (;;) {
        if (korvo1_audio_read(mic, reference, FRAMES_16K) != ESP_OK) continue;
        if (s_config.echo_ducking) {
            int32_t level = 0;
            for (size_t i = 0; i < FRAMES_16K; ++i) level += abs(reference[i]);
            if (level / FRAMES_16K > DUCK_LEVEL) hold = DUCK_HOLD_BLOCKS;
            if (hold > 0) {
                --hold;
                for (size_t i = 0; i < FRAMES_16K; ++i) mic[i] /= 8;
            }
        }
        decimate(&decimator, mic, FRAMES_16K, narrow);
        g711_alaw_encode(narrow, alaw, FRAMES_8K);
        timestamp_ms += BLOCK_MS;

        xSemaphoreTake(s_lock, portMAX_DELAY);
        tirtc_conn_t conn = s_conn;
        if (conn) {
            const TIRTCFRAMEINFO frame = {
                .stream_id = s_config.stream_id,
                .media = TIRTC_AUDIO_ALAW,
                .flags = TIRTC_AUDIOSAMPLE_8K16B1C,
                .ts = timestamp_ms,
                .length = FRAMES_8K,
            };
            const int rc = TiRtcSendAudioStream(conn, &frame, alaw);
            count_up(rc > 0 ? &s_sent : &s_send_errors, 1);
        }
        xSemaphoreGive(s_lock);

        if (conn && ++blocks % STATS_BLOCKS == 0) {
            ESP_LOGI(TAG, "call: sent=%" PRIu32 " send_err=%" PRIu32 " recv_bytes=%" PRIu32 " dropped=%" PRIu32
                     " underruns=%" PRIu32, s_sent, s_send_errors, s_received, s_dropped, s_underruns);
        }
    }
}

static void playback_task(void *arg)
{
    static uint8_t alaw[FRAMES_8K];
    static int16_t narrow[FRAMES_8K], wide[FRAMES_16K];
    interpolator_t interpolator = {0};
    bool playing = false;

    for (;;) {
        if (s_flush) {
            s_flush = false;
            while (xStreamBufferReceive(s_ring, alaw, sizeof(alaw), 0) > 0) {
            }
            memset(&interpolator, 0, sizeof(interpolator));
            playing = false;
        }
        size_t queued = xStreamBufferBytesAvailable(s_ring);
        if (!playing && queued >= PREBUFFER_BYTES) playing = true;
        while (playing && queued > LATENCY_CAP_BYTES) {
            queued -= xStreamBufferReceive(s_ring, alaw, sizeof(alaw), 0);
            count_up(&s_dropped, FRAMES_8K);
        }
        if (playing && queued >= FRAMES_8K) {
            xStreamBufferReceive(s_ring, alaw, sizeof(alaw), 0);
            g711_alaw_decode(alaw, narrow, FRAMES_8K);
            interpolate(&interpolator, narrow, FRAMES_8K, wide);
        } else {
            if (playing) {
                playing = false;
                count_up(&s_underruns, 1);
            }
            memset(wide, 0, sizeof(wide));
        }
        korvo1_audio_write(wide, FRAMES_16K); /* paced by the I2S DMA */
    }
}

void voice_on_audio(tirtc_conn_t conn, const TIRTCFRAMEINFO *frame, void *data)
{
    if (!conn || conn != __atomic_load_n(&s_conn, __ATOMIC_ACQUIRE) || !frame || !data) return;
    if (frame->media != TIRTC_AUDIO_ALAW || frame->flags != TIRTC_AUDIOSAMPLE_8K16B1C) {
        count_up(&s_dropped, frame->length);
        return;
    }
    const size_t stored = xStreamBufferSend(s_ring, data, frame->length, 0);
    count_up(&s_received, frame->length);
    if (stored < frame->length) count_up(&s_dropped, frame->length - stored);
}

void voice_set_connection(tirtc_conn_t conn)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    __atomic_store_n(&s_conn, conn, __ATOMIC_RELEASE);
    s_sent = s_send_errors = s_received = s_dropped = s_underruns = 0;
    xSemaphoreGive(s_lock);
    s_flush = true;
}

void voice_start(const voice_config_t *config)
{
    s_config = *config;
    s_lock = xSemaphoreCreateMutex();
    s_ring = xStreamBufferCreate(RING_BYTES, 1);
    configASSERT(s_lock && s_ring);
    xTaskCreate(capture_task, "voice_capture", 6144, NULL, 8, NULL);
    xTaskCreate(playback_task, "voice_playback", 4096, NULL, 8, NULL);
}
