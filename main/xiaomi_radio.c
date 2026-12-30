#include "xiaomi_radio.h"

#include <string.h>

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"

#define CE_PIN GPIO_NUM_22

// Nordic nRF24L01+ Product Specification v1.0, sections 6, 8 and 9.
// MJGJD01YL air interface: github.com/lamperez/xiaomi-lightbar-nrf24
// and github.com/ebinf/lightbar2mqtt (receive sync pattern).
enum {
    CSN_PIN = GPIO_NUM_21, CLK_PIN = GPIO_NUM_20,
    MOSI_PIN = GPIO_NUM_19, MISO_PIN = GPIO_NUM_18,
    REG_CONFIG = 0x00, REG_EN_AA = 0x01, REG_EN_RXADDR = 0x02,
    REG_SETUP_AW = 0x03, REG_SETUP_RETR = 0x04, REG_RF_CH = 0x05,
    REG_RF_SETUP = 0x06, REG_STATUS = 0x07, REG_RX_ADDR_P0 = 0x0a,
    REG_TX_ADDR = 0x10, REG_RX_PW_P0 = 0x11, REG_FIFO_STATUS = 0x17,
    REG_DYNPD = 0x1c, REG_FEATURE = 0x1d,
    WRITE_REG = 0x20, READ_RX = 0x61, WRITE_TX = 0xa0,
    FLUSH_TX = 0xe1, FLUSH_RX = 0xe2,
    PWR_UP = 0x02, PRIM_RX = 0x01, RX_DR = 0x40, TX_DS = 0x20, MAX_RT = 0x10,
    TX_EMPTY = 0x10, RX_EMPTY = 0x01,
};

static const uint8_t channels[] = {6, 15, 43, 68};
static spi_device_handle_t radio;
static bool listening;

#define TRY(call) do { esp_err_t result_ = (call); if (result_ != ESP_OK) return result_; } while (0)

static esp_err_t init_bus(void)
{
    if (radio) return ESP_OK;
    const gpio_config_t ce = {
        .pin_bit_mask = 1ULL << CE_PIN,
        .mode = GPIO_MODE_OUTPUT,
    };
    TRY(gpio_config(&ce));
    TRY(gpio_set_level(CE_PIN, 0));
    const spi_bus_config_t bus = {
        .mosi_io_num = MOSI_PIN, .miso_io_num = MISO_PIN, .sclk_io_num = CLK_PIN,
        .quadwp_io_num = -1, .quadhd_io_num = -1,
        .data4_io_num = -1, .data5_io_num = -1, .data6_io_num = -1, .data7_io_num = -1,
    };
    TRY(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_DISABLED));
    const spi_device_interface_config_t chip = {
        .clock_speed_hz = 4000000, .mode = 0, .spics_io_num = CSN_PIN, .queue_size = 1,
    };
    esp_err_t err = spi_bus_add_device(SPI2_HOST, &chip, &radio);
    if (err != ESP_OK) {
        radio = NULL;
        spi_bus_free(SPI2_HOST);
    }
    return err;
}

static esp_err_t transfer(uint8_t cmd, const uint8_t *src, uint8_t *dst, size_t count)
{
    // IDF still owns the descriptor after a timeout. Drain that transaction
    // before ever reusing the buffers, even if a later command retries.
    static spi_transaction_t transaction;
    // The C6 SPI HAL loads its non-DMA TX buffer in whole 32-bit words.
    static uint8_t tx[(1 + XIAOMI_RX_SIZE + 3) & ~3], rx[1 + XIAOMI_RX_SIZE];
    static bool pending;
    spi_transaction_t *done;
    const TickType_t wait = pdMS_TO_TICKS(10) + 1;
    if (count > XIAOMI_RX_SIZE) return ESP_ERR_INVALID_SIZE;
    if (pending) {
        TRY(spi_device_get_trans_result(radio, &done, wait));
        pending = false;
    }
    tx[0] = cmd;
    if (src) memcpy(tx + 1, src, count);
    else memset(tx + 1, 0xff, count);
    transaction = (spi_transaction_t){
        .length = (count + 1) * 8, .tx_buffer = tx, .rx_buffer = rx,
    };
    TRY(spi_device_queue_trans(radio, &transaction, wait));
    pending = true;
    TRY(spi_device_get_trans_result(radio, &done, wait));
    pending = false;
    // STATUS bit 7 is reserved. A floating MISO often returns 0xff.
    if (rx[0] & 0x80) return ESP_ERR_INVALID_RESPONSE;
    if (dst) memcpy(dst, rx + 1, count);
    return ESP_OK;
}

static esp_err_t write_reg(uint8_t reg, uint8_t value)
{
    return transfer(WRITE_REG | reg, &value, NULL, 1);
}

static esp_err_t set_checked(uint8_t reg, uint8_t value)
{
    uint8_t actual;
    TRY(write_reg(reg, value));
    TRY(transfer(reg, NULL, &actual, 1));
    return actual == value ? ESP_OK : ESP_ERR_INVALID_RESPONSE;
}

esp_err_t xiaomi_radio_stop(void)
{
    if (!radio) return ESP_OK;
    TRY(gpio_set_level(CE_PIN, 0));
    listening = false;
    return ESP_OK;
}

esp_err_t xiaomi_radio_probe(void)
{
    TRY(init_bus());
    bool resume = listening;
    TRY(xiaomi_radio_stop());
    uint8_t saved;
    TRY(transfer(REG_RF_CH, NULL, &saved, 1));
    if (saved > 125) return ESP_ERR_INVALID_RESPONSE;
    // Two distinct patterns reject a stuck MISO or a disconnected MOSI/CSN.
    esp_err_t err = set_checked(REG_RF_CH, 6);
    if (err == ESP_OK) err = set_checked(REG_RF_CH, 68);
    esp_err_t restore = set_checked(REG_RF_CH, saved);
    if (err != ESP_OK) return err;
    if (restore != ESP_OK) return restore;
    if (resume) {
        TRY(gpio_set_level(CE_PIN, 1));
        listening = true;
        esp_rom_delay_us(130);
    }
    return ESP_OK;
}

static esp_err_t configure(bool receive)
{
    TRY(xiaomi_radio_stop());
    TRY(xiaomi_radio_probe());
    // Static packets with software CRC. Disable auto-ack first, otherwise
    // EN_AA forces the radio's hardware CRC on, including when listening.
    TRY(set_checked(REG_EN_AA, 0));
    TRY(set_checked(REG_EN_RXADDR, 1));
    TRY(set_checked(REG_SETUP_AW, 3));
    TRY(write_reg(REG_SETUP_RETR, 0));
    TRY(write_reg(REG_DYNPD, 0));
    TRY(write_reg(REG_FEATURE, 0));
    TRY(write_reg(REG_RF_SETUP, 0x0e));  // 2 Mbit/s, 0 dBm
    TRY(set_checked(REG_RX_PW_P0, XIAOMI_RX_SIZE));
    uint8_t address[5];
    memset(address, receive ? 0xaa : 0x55, sizeof(address));
    uint8_t reg = receive ? REG_RX_ADDR_P0 : REG_TX_ADDR;
    TRY(transfer(WRITE_REG | reg, address, NULL, sizeof(address)));
    uint8_t actual[5];
    TRY(transfer(reg, NULL, actual, sizeof(actual)));
    if (memcmp(address, actual, sizeof(address))) return ESP_ERR_INVALID_RESPONSE;
    TRY(transfer(FLUSH_TX, NULL, NULL, 0));
    TRY(transfer(FLUSH_RX, NULL, NULL, 0));
    TRY(write_reg(REG_STATUS, RX_DR | TX_DS | MAX_RT));
    TRY(set_checked(REG_CONFIG, PWR_UP | (receive ? PRIM_RX : 0)));
    esp_rom_delay_us(5000);  // Allow for a cold crystal start (up to 4.5 ms).
    return ESP_OK;
}

esp_err_t xiaomi_radio_listen(uint8_t channel)
{
    if (!memchr(channels, channel, sizeof(channels))) return ESP_ERR_INVALID_ARG;
    TRY(configure(true));
    TRY(set_checked(REG_RF_CH, channel));
    TRY(gpio_set_level(CE_PIN, 1));
    listening = true;
    esp_rom_delay_us(130);
    return ESP_OK;
}

esp_err_t xiaomi_radio_read(uint8_t raw[XIAOMI_RX_SIZE], bool *available)
{
    if (!raw || !available) return ESP_ERR_INVALID_ARG;
    *available = false;
    if (!listening) return ESP_ERR_INVALID_STATE;
    uint8_t fifo;
    TRY(transfer(REG_FIFO_STATUS, NULL, &fifo, 1));
    if (!(fifo & TX_EMPTY)) return ESP_ERR_INVALID_RESPONSE;
    // Poll the FIFO itself, not RX_DR, which may be cleared with packets queued.
    if (fifo & RX_EMPTY) return ESP_OK;
    TRY(transfer(READ_RX, NULL, raw, XIAOMI_RX_SIZE));
    TRY(write_reg(REG_STATUS, RX_DR));
    *available = true;
    return ESP_OK;
}

static esp_err_t transmit_one(const uint8_t *packet, uint8_t channel)
{
    TRY(write_reg(REG_RF_CH, channel));
    TRY(transfer(WRITE_TX, packet, NULL, XIAOMI_PACKET_SIZE));
    TRY(gpio_set_level(CE_PIN, 1));
    esp_rom_delay_us(15);
    TRY(gpio_set_level(CE_PIN, 0));
    // No receiver acknowledgement. TX_DS merely confirms that CE worked
    // and the local transmitter sent the packet.
    int64_t deadline = esp_timer_get_time() + 3000;
    esp_rom_delay_us(210);
    do {
        uint8_t status;
        TRY(transfer(REG_STATUS, NULL, &status, 1));
        if (status & MAX_RT) return ESP_ERR_INVALID_RESPONSE;
        if (status & TX_DS) return write_reg(REG_STATUS, TX_DS);
        esp_rom_delay_us(30);
    } while (esp_timer_get_time() < deadline);
    return ESP_ERR_TIMEOUT;
}

esp_err_t xiaomi_radio_send(const uint8_t packet[XIAOMI_PACKET_SIZE])
{
    if (!packet) return ESP_ERR_INVALID_ARG;
    TRY(configure(false));
    // All copies keep the original sequence number, including after a hop.
    for (unsigned repeat = 0; repeat < 10; ++repeat) {
        for (size_t i = 0; i < sizeof(channels); ++i) {
            esp_err_t err = transmit_one(packet, channels[i]);
            if (err != ESP_OK) {
                xiaomi_radio_stop();
                transfer(FLUSH_TX, NULL, NULL, 0);
                return err;
            }
        }
    }
    return ESP_OK;
}
