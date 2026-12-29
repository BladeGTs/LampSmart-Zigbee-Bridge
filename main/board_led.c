#include "board_led.h"

#include "driver/rmt_tx.h"
#include "soc/soc_caps.h"

// MuseLab nanoESP32-C6: one WS2812 on GPIO8.
// https://github.com/wuxx/nanoESP32-C6/issues/15
static rmt_channel_handle_t channel;
static rmt_encoder_handle_t encoder;

bool board_led_init(void)
{
    if (channel) return true;
    const rmt_tx_channel_config_t config = {
        .gpio_num = GPIO_NUM_8,
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = 20000000,
        .mem_block_symbols = SOC_RMT_MEM_WORDS_PER_CHANNEL,
        .trans_queue_depth = 1,
    };
    const rmt_copy_encoder_config_t copy = {};
    rmt_channel_handle_t tx;
    if (rmt_new_tx_channel(&config, &tx) != ESP_OK) return false;
    if (rmt_new_copy_encoder(&copy, &encoder) != ESP_OK) {
        rmt_del_channel(tx);
        return false;
    }
    if (rmt_enable(tx) != ESP_OK) {
        rmt_del_encoder(encoder);
        encoder = NULL;
        rmt_del_channel(tx);
        return false;
    }
    channel = tx;
    return true;
}

static uint32_t dim(uint8_t value)
{
    return (value * 15U + 127U) / 255U;
}

bool board_led_set(uint8_t red, uint8_t green, uint8_t blue)
{
    static uint32_t last = UINT32_MAX;
    static rmt_symbol_word_t frame[25];
    if (!channel) return false;
    uint32_t grb = (dim(green) << 16) | (dim(red) << 8) | dim(blue);
    if (grb == last) return true;

    // The encoder borrows frame until TX completes. Wait only before reuse.
    if (rmt_tx_wait_all_done(channel, 20) != ESP_OK) return false;
    // At 20 MHz one bit spans 25 ticks (1.25 us), MSB first, GRB order.
    for (unsigned i = 0; i < 24; ++i) {
        unsigned high = (grb & (1U << (23 - i))) ? 16 : 7;
        frame[i] = (rmt_symbol_word_t){
            .level0 = 1, .duration0 = high,
            .level1 = 0, .duration1 = 25 - high,
        };
    }
    // Latch the pixel with 320 us low, including on newer WS2812 revisions.
    frame[24] = (rmt_symbol_word_t){.duration0 = 3200, .duration1 = 3200};
    const rmt_transmit_config_t config = {.flags.queue_nonblocking = true};
    if (rmt_transmit(channel, encoder, frame, sizeof(frame), &config) != ESP_OK) return false;
    last = grb;
    return true;
}
