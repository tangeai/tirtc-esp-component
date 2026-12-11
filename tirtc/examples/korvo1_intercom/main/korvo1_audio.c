/*
 * ESP32-S31-Korvo-1 audio.
 *
 *   I2C0     SDA GPIO0, SCL GPIO1; ES8389 at 0x10 (7-bit)
 *   I2S0     MCLK GPIO2, BCLK GPIO3, WS GPIO4, DOUT GPIO5 (to codec), DIN GPIO6 (from codec)
 *   PA       GPIO7, high = both NS4150B amplifiers on
 *
 * The ES8389 loops its DAC back into the capture path, so capture is TDM with
 * four 16-bit slots: left microphone, playback reference, right microphone,
 * unused. Playback is standard stereo I2S on the same port; its slots are
 * widened to 32 bits so both directions share one bit clock (64 bits a frame,
 * 1.024 MHz at 16 kHz). The codec is an I2S slave and takes its clock from
 * BCLK; the port still drives MCLK (256 x fs) as the board expects.
 *
 * Only the codec's control interface of esp_codec_dev is used. The I2S port is
 * configured here once, because the mixed TDM/standard layout above is not
 * one the generic data interface sets up.
 */
#include "korvo1_audio.h"

#include <string.h>
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/i2s_std.h"
#include "driver/i2s_tdm.h"
#include "es8389_codec.h"
#include "esp_codec_dev_defaults.h"
#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define I2C_PORT 0
#define I2C_SDA 0
#define I2C_SCL 1
#define I2C_HZ 400000
#define I2S_MCLK 2
#define I2S_BCLK 3
#define I2S_WS 4
#define I2S_DOUT 5
#define I2S_DIN 6
#define PA_GPIO 7

#define CAPTURE_SLOTS 4
#define SLOT_MIC 0
#define SLOT_REFERENCE 1
#define MAX_FRAMES 320 /* 20 ms */
#define IO_TIMEOUT_MS 1000

static const char *TAG = "korvo1_audio";

static i2s_chan_handle_t s_tx, s_rx;
static int16_t s_capture[MAX_FRAMES * CAPTURE_SLOTS];
static int16_t s_playback[MAX_FRAMES * 2];

static esp_err_t start_i2s(void)
{
    i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan.dma_desc_num = 4;
    chan.dma_frame_num = MAX_FRAMES;
    chan.auto_clear_after_cb = true; /* silence when playback runs dry */
    ESP_RETURN_ON_ERROR(i2s_new_channel(&chan, &s_tx, &s_rx), TAG, "i2s channel");

    i2s_std_config_t std = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(KORVO1_AUDIO_RATE_HZ),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {.mclk = I2S_MCLK, .bclk = I2S_BCLK, .ws = I2S_WS, .dout = I2S_DOUT, .din = I2S_GPIO_UNUSED},
    };
    std.slot_cfg.slot_bit_width = I2S_SLOT_BIT_WIDTH_32BIT;
    std.slot_cfg.ws_width = 32;
    std.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;
    ESP_RETURN_ON_ERROR(i2s_channel_init_std_mode(s_tx, &std), TAG, "i2s playback");

    i2s_tdm_config_t tdm = {
        .clk_cfg = I2S_TDM_CLK_DEFAULT_CONFIG(KORVO1_AUDIO_RATE_HZ),
        .slot_cfg = I2S_TDM_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO,
                                                       I2S_TDM_SLOT0 | I2S_TDM_SLOT1 | I2S_TDM_SLOT2 | I2S_TDM_SLOT3),
        .gpio_cfg = {.mclk = I2S_MCLK, .bclk = I2S_BCLK, .ws = I2S_WS, .dout = I2S_GPIO_UNUSED, .din = I2S_DIN},
    };
    tdm.slot_cfg.slot_bit_width = I2S_SLOT_BIT_WIDTH_16BIT;
    tdm.slot_cfg.total_slot = CAPTURE_SLOTS;
    tdm.slot_cfg.ws_width = CAPTURE_SLOTS * 8;
    tdm.slot_cfg.left_align = true;
    tdm.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;
    ESP_RETURN_ON_ERROR(i2s_channel_init_tdm_mode(s_rx, &tdm), TAG, "i2s capture");

    ESP_RETURN_ON_ERROR(i2s_channel_enable(s_tx), TAG, "i2s playback enable");
    return i2s_channel_enable(s_rx);
}

static esp_err_t codec_result(int rc, const char *what)
{
    if (rc != ESP_CODEC_DEV_OK) {
        ESP_LOGE(TAG, "ES8389 %s failed: %d", what, rc);
        return ESP_FAIL;
    }
    return ESP_OK;
}

static esp_err_t start_codec(int speaker_attenuation_db, int mic_gain_db)
{
    i2c_master_bus_handle_t bus = NULL;
    const i2c_master_bus_config_t bus_cfg = {
        .i2c_port = I2C_PORT,
        .sda_io_num = I2C_SDA,
        .scl_io_num = I2C_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    ESP_RETURN_ON_ERROR(i2c_new_master_bus(&bus_cfg, &bus), TAG, "i2c bus");

    audio_codec_i2c_cfg_t i2c_cfg = {
        .port = I2C_PORT,
        .addr = ES8389_CODEC_DEFAULT_ADDR, /* 8-bit form of 0x10 */
        .bus_handle = bus,
        .clock_speed_hz = I2C_HZ,
    };
    const audio_codec_ctrl_if_t *ctrl = audio_codec_new_i2c_ctrl(&i2c_cfg);
    ESP_RETURN_ON_FALSE(ctrl, ESP_FAIL, TAG, "codec control interface");

    es8389_codec_cfg_t cfg = {
        .ctrl_if = ctrl,
        .codec_mode = ESP_CODEC_DEV_WORK_MODE_BOTH,
        .pa_pin = -1,        /* the amplifiers are switched below */
        .master_mode = false,
        .use_mclk = false,   /* clock from BCLK */
        .no_dac_ref = false, /* loop the DAC back into capture */
        .hw_gain = {.pa_voltage = 5.0f, .codec_dac_voltage = 3.3f},
    };
    const audio_codec_if_t *codec = es8389_codec_new(&cfg);
    ESP_RETURN_ON_FALSE(codec, ESP_FAIL, TAG, "ES8389 not found at 0x10");

    esp_codec_dev_sample_info_t fs = {
        .bits_per_sample = 16,
        .channel = CAPTURE_SLOTS,
        .sample_rate = KORVO1_AUDIO_RATE_HZ,
        .mclk_multiple = 256,
    };
    if (codec_result(codec->set_fs(codec, &fs), "format") != ESP_OK ||
        codec_result(codec->enable(codec, true), "enable") != ESP_OK ||
        codec_result(codec->set_mic_gain(codec, (float)mic_gain_db), "mic gain") != ESP_OK) {
        return ESP_FAIL;
    }
    /* esp_codec_dev 1.6.2's ES8389 mute() acts on the capture port, so the
     * output level is set with the volume only. */
    return codec_result(codec->set_vol(codec, -(float)speaker_attenuation_db), "volume");
}

esp_err_t korvo1_audio_init(int speaker_attenuation_db, int mic_gain_db)
{
    const gpio_config_t pa = {.pin_bit_mask = 1ULL << PA_GPIO, .mode = GPIO_MODE_OUTPUT};
    ESP_RETURN_ON_ERROR(gpio_config(&pa), TAG, "amplifier gpio");
    gpio_set_level(PA_GPIO, 0);

    ESP_RETURN_ON_ERROR(start_i2s(), TAG, "i2s");
    ESP_RETURN_ON_ERROR(start_codec(speaker_attenuation_db, mic_gain_db), TAG, "codec");

    vTaskDelay(pdMS_TO_TICKS(120)); /* let the DAC settle before the amplifiers */
    gpio_set_level(PA_GPIO, 1);
    ESP_LOGI(TAG, "ES8389 ready: %d Hz, speaker -%d dB, mic +%d dB", KORVO1_AUDIO_RATE_HZ,
             speaker_attenuation_db, mic_gain_db);
    return ESP_OK;
}

esp_err_t korvo1_audio_read(int16_t *mic, int16_t *reference, size_t frames)
{
    if (frames > MAX_FRAMES) return ESP_ERR_INVALID_SIZE;
    size_t got = 0;
    ESP_RETURN_ON_ERROR(i2s_channel_read(s_rx, s_capture, frames * CAPTURE_SLOTS * sizeof(int16_t), &got,
                                         IO_TIMEOUT_MS), TAG, "capture");
    for (size_t i = 0; i < frames; ++i) {
        mic[i] = s_capture[i * CAPTURE_SLOTS + SLOT_MIC];
        if (reference) reference[i] = s_capture[i * CAPTURE_SLOTS + SLOT_REFERENCE];
    }
    return ESP_OK;
}

esp_err_t korvo1_audio_write(const int16_t *mono, size_t frames)
{
    if (frames > MAX_FRAMES) return ESP_ERR_INVALID_SIZE;
    for (size_t i = 0; i < frames; ++i) {
        s_playback[2 * i] = mono[i];
        s_playback[2 * i + 1] = mono[i];
    }
    size_t written = 0;
    return i2s_channel_write(s_tx, s_playback, frames * 2 * sizeof(int16_t), &written, IO_TIMEOUT_MS);
}
