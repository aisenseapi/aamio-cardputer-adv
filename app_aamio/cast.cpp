// SPDX-License-Identifier: MIT
#include "cast.h"
#include "wire.h"
#include "sdkconfig.h"
#include <driver/rmt_tx.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#if CONFIG_IDF_TARGET_ESP32S3
// The ADV remote owns GPIO44 after its first use. Borrow the existing
// 38 kHz channel rather than routing a second peripheral to its pin.
extern "C" rmt_channel_handle_t aamio_existing_ir_tx(void);
#elif !CONFIG_IDF_TARGET_ESP32
#error "The IR pin is defined only for the ADV and StickC Plus2."
#endif

namespace ircast {
namespace {
struct Transmitter {
    rmt_channel_handle_t channel = nullptr;
    rmt_encoder_handle_t encoder = nullptr;
    bool owned = false, enabled = false, pending = false, restore = false;

    bool open()
    {
#if CONFIG_IDF_TARGET_ESP32S3
        channel = aamio_existing_ir_tx();
#endif
        if (!channel) {
            rmt_tx_channel_config_t config{};
#if CONFIG_IDF_TARGET_ESP32S3
            config.gpio_num = GPIO_NUM_44;
#else
            config.gpio_num = GPIO_NUM_19;
#endif
            config.clk_src = RMT_CLK_SRC_DEFAULT;
            config.resolution_hz = 1000000;
            config.mem_block_symbols = 128;
            config.trans_queue_depth = 1;
            if (rmt_new_tx_channel(&config, &channel) != ESP_OK) return false;
            owned = true;
            rmt_carrier_config_t carrier{};
            carrier.frequency_hz = optical::carrier;
            carrier.duty_cycle = 0.30f;
            if (rmt_apply_carrier(channel, &carrier) != ESP_OK || rmt_enable(channel) != ESP_OK)
                return false;
            enabled = true;
        } else if (rmt_tx_wait_all_done(channel, 500) != ESP_OK) {
            return false;
        }
        rmt_copy_encoder_config_t copy{};
        return rmt_new_copy_encoder(&copy, &encoder) == ESP_OK;
    }

    bool close()
    {
        if (pending) {
            if (rmt_disable(channel) == ESP_OK) {
                enabled = false;
                restore = !owned;
            } else if (rmt_tx_wait_all_done(channel, 50) != ESP_OK) {
                return false;
            }
            pending = false;
        }
        if (restore && rmt_enable(channel) != ESP_OK) return false;
        restore = false;
        if (owned && enabled && rmt_disable(channel) != ESP_OK) return false;
        enabled = false;
        if (encoder && rmt_del_encoder(encoder) != ESP_OK) return false;
        encoder = nullptr;
        if (owned && rmt_del_channel(channel) != ESP_OK) return false;
        channel = nullptr;
        owned = false;
        return true;
    }
};
} // namespace

bool send(const uint8_t* data, size_t len, bool (*cancel)())
{
    if (!data || !len || len > optical::capacity || (cancel && cancel())) return false;
    // A timed-out driver can still be reading the symbols. Keep them and
    // the encoder alive until completion or a successful stop, even on error.
    static Transmitter tx;
    static rmt_symbol_word_t symbols[optical::maxSymbols]{};
    if (!tx.close()) return false;
    struct Cleanup {
        Transmitter& sender;
        ~Cleanup() { sender.close(); }
    } cleanup{tx};
    if (!tx.open()) return false;
    optical::Symbol frame[optical::maxSymbols];
    rmt_transmit_config_t config{};
    for (unsigned piece = 0; piece * optical::piece < len; ++piece) {
        if (piece) {
            for (unsigned i = 0; i < 6; ++i) {
                if (cancel && cancel()) return false;
                vTaskDelay(pdMS_TO_TICKS(20) ? pdMS_TO_TICKS(20) : 1);
            }
        }
        if (cancel && cancel()) return false;
        const auto n = optical::encode(data, len, piece, frame);
        if (!n) return false;
        for (unsigned i = 0; i < n; ++i) {
            symbols[i].level0 = 1;
            symbols[i].duration0 = frame[i].mark;
            symbols[i].level1 = 0;
            symbols[i].duration1 = frame[i].space;
        }
        if (rmt_transmit(tx.channel, tx.encoder, symbols, n * sizeof(symbols[0]), &config) != ESP_OK)
            return false;
        tx.pending = true;
        if (rmt_tx_wait_all_done(tx.channel, 500) != ESP_OK) return false;
        tx.pending = false;
    }
    return true;
}
} // namespace ircast
