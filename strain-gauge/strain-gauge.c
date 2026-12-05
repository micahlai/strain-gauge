#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>

#include "hardware/spi.h"
#include "pico/stdio_usb.h"
#include "pico/stdlib.h"

#ifdef ADC_SCOPE
#include <stdatomic.h>
#include <string.h>
#include "pico/multicore.h"
#endif
#ifdef ADC_CAN
#include "can_scope.h"
#include "mcp251863.h"
#endif

// StrainGauge schematic, RP2040 GPIO numbers.
enum {
    PIN_CLOCK_ENABLE = 6,
    PIN_LDO_ENABLE = 7,
    PIN_DOUT = 12,
    PIN_CS = 13,
    PIN_SCLK = 14,
    PIN_DIN = 15,
    PIN_SYNC_RESET = 19,
    PIN_DRDY = 21,
};

enum {
    CHANNELS = 8,
    WORD_BYTES = 3,
    CRC_OFFSET = (1 + CHANNELS) * WORD_BYTES,
    FRAME_BYTES = CRC_OFFSET + WORD_BYTES,
    REG_ID = 0x00,
    REG_MODE = 0x02,
    REG_CLOCK = 0x03,
    REG_CH0_CFG = 0x09,
    CHANNEL_REGISTER_STRIDE = 5,
    MODE_24BIT_TIMEOUT = 0x0110, // Clear reset flag, level DRDY, CCITT CRC.
    CLOCK_CONFIG = 0xff8e, // All channels, external clock, internal ref, OSR 1024, HR.
    MUX_PINS = 0,
    MUX_TEST_POSITIVE = 2,
    MUX_TEST_NEGATIVE = 3,
    TEST_CODE = 1118481, // 2/15 of positive full scale at gain 1.
    TEST_TOLERANCE = TEST_CODE / 10, // Bench tolerance, not a calibration spec.
    SETTLE_FRAMES = 8,
    TEST_FRAMES = 32,
};

static void init_output(uint pin, bool level)
{
    gpio_init(pin);
    gpio_put(pin, level);
    gpio_set_dir(pin, GPIO_OUT);
}

static uint16_t read_word(const uint8_t *word)
{
    return ((uint16_t)word[0] << 8) | word[1];
}

static uint16_t frame_crc(const uint8_t *frame)
{
    uint16_t crc = 0xffff;
    for (unsigned i = 0; i < CRC_OFFSET; ++i) {
        crc ^= (uint16_t)frame[i] << 8;
        for (unsigned bit = 0; bit < 8; ++bit) {
            crc = (crc << 1) ^ ((crc & 0x8000u) ? 0x1021u : 0u);
        }
    }
    return crc;
}

static void exchange(uint16_t command, uint16_t value, uint8_t rx[FRAME_BYTES])
{
    uint8_t tx[FRAME_BYTES] = {
        command >> 8, command & 0xff, 0,
        value >> 8, value & 0xff, 0,
    };
    gpio_put(PIN_CS, false);
    busy_wait_us_32(1);
    spi_write_read_blocking(spi1, tx, rx, FRAME_BYTES);
    busy_wait_us_32(1);
    gpio_put(PIN_CS, true);
    busy_wait_us_32(1);
}

static bool transfer(uint16_t command, uint16_t value, uint8_t rx[FRAME_BYTES])
{
    exchange(command, value, rx);
    uint16_t received = read_word(rx + CRC_OFFSET);
    uint16_t expected = frame_crc(rx);
    if (received != expected) {
        printf("ERROR SPI CRC got %04x expected %04x (first word %04x)\n",
               (unsigned)received, (unsigned)expected, (unsigned)read_word(rx));
        return false;
    }
    return true;
}

static bool read_register(uint8_t address, uint16_t *value)
{
    uint8_t rx[FRAME_BYTES];
    // The ADC returns the response to the previous frame's command.
    if (!transfer(0xa000u | (address << 7), 0, rx) || !transfer(0, 0, rx)) {
        return false;
    }
    *value = read_word(rx);
    return true;
}

static bool write_register(uint8_t address, uint16_t value)
{
    uint8_t rx[FRAME_BYTES];
    uint16_t actual;
    if (!transfer(0x6000u | (address << 7), value, rx) ||
        !transfer(0, 0, rx)) {
        return false;
    }
    uint16_t ack = read_word(rx);
    if (ack != (0x4000u | (address << 7))) {
        printf("ERROR WREG 0x%02x acknowledgement 0x%04x\n",
               (unsigned)address, (unsigned)ack);
        return false;
    }
    if (!read_register(address, &actual)) {
        return false;
    }
    if (actual != value) {
        printf("ERROR register 0x%02x read 0x%04x, wrote 0x%04x\n",
               (unsigned)address, (unsigned)actual, (unsigned)value);
        return false;
    }
    return true;
}

static bool set_input_mux(uint16_t mux)
{
    for (unsigned ch = 0; ch < CHANNELS; ++ch) {
        if (!write_register(REG_CH0_CFG + ch * CHANNEL_REGISTER_STRIDE, mux)) {
            return false;
        }
    }
    return true;
}

static int32_t decode_sample(const uint8_t *word)
{
    int32_t code = ((int32_t)word[0] << 16) | ((int32_t)word[1] << 8) | word[2];
    return (code & 0x800000) ? code - 0x1000000 : code;
}

static bool read_conversion(uint8_t rx[FRAME_BYTES])
{
    absolute_time_t deadline = make_timeout_time_ms(20);
    while (gpio_get(PIN_DRDY)) {
        if (time_reached(deadline)) {
            puts("ERROR DRDY timeout on GPIO21 (check ADC power and CLKIN)");
            return false;
        }
        tight_loop_contents();
    }

    if (!transfer(0, 0, rx)) {
        return false;
    }
    uint16_t status = read_word(rx);
    if ((status & 0xff00u) != 0x0100u || (status & 0xffu) != 0xffu) {
        printf("ERROR ADC conversion status 0x%04x\n", (unsigned)status);
        return false;
    }
    return true;
}

static bool capture(unsigned count, int32_t average[CHANNELS])
{
    uint8_t rx[FRAME_BYTES];
    int32_t sum[CHANNELS] = {0};

    // Drain the two-deep FIFO after USB output or configuration, then let
    // the digital filter settle before using the samples.
    if (!transfer(0, 0, rx) || !transfer(0, 0, rx)) {
        return false;
    }
    for (unsigned i = 0; i < SETTLE_FRAMES + count; ++i) {
        if (!read_conversion(rx)) {
            return false;
        }
        if (i >= SETTLE_FRAMES) {
            for (unsigned ch = 0; ch < CHANNELS; ++ch) {
                sum[ch] += decode_sample(rx + (ch + 1) * WORD_BYTES);
            }
        }
    }
    for (unsigned ch = 0; ch < CHANNELS; ++ch) {
        average[ch] = sum[ch] / (int32_t)count;
    }
    return true;
}

static bool start_adc(void)
{
    gpio_put(PIN_SYNC_RESET, false);
    sleep_ms(2); // Reset requires at least 2048 CLKIN cycles (250 us).
    gpio_put(PIN_SYNC_RESET, true);
    sleep_ms(2);

    uint16_t id;
    if (!read_register(REG_ID, &id)) {
        return false;
    }
    if ((id & 0xff00u) != 0x2800u) {
        printf("ERROR ADS131M08 ID 0x%04x (expected 0x28xx)\n", (unsigned)id);
        return false;
    }
    printf("PASS SPI ID 0x%04x\n", (unsigned)id);
    if (!write_register(REG_MODE, MODE_24BIT_TIMEOUT) ||
        !write_register(REG_CLOCK, CLOCK_CONFIG)) {
        return false;
    }
    puts("PASS register readback (gain 1, internal reference, nominal 4 kSPS)");

    int32_t positive[CHANNELS];
    int32_t negative[CHANNELS];
    if (!set_input_mux(MUX_TEST_POSITIVE) || !capture(TEST_FRAMES, positive) ||
        !set_input_mux(MUX_TEST_NEGATIVE) || !capture(TEST_FRAMES, negative) ||
        !set_input_mux(MUX_PINS)) {
        return false;
    }

    bool passed = true;
    for (unsigned ch = 0; ch < CHANNELS; ++ch) {
        bool in_range = positive[ch] >= TEST_CODE - TEST_TOLERANCE &&
                        positive[ch] <= TEST_CODE + TEST_TOLERANCE &&
                        negative[ch] >= -TEST_CODE - TEST_TOLERANCE &&
                        negative[ch] <= -TEST_CODE + TEST_TOLERANCE;
        printf("CH%u %s internal test  positive=%" PRId32 "  negative=%" PRId32 "\n",
               ch, in_range ? "PASS" : "FAIL", positive[ch], negative[ch]);
        passed = passed && in_range;
    }
    printf("%s ADC internal self-test\n", passed ? "PASS" : "FAIL");
    return true; // Keep live readings available even if an analog channel failed.
}

#ifdef ADC_SCOPE
enum {
    SCOPE_DEFAULT_RATE_KHZ = 4,
    SCOPE_RING_SIZE = 2048,
    SCOPE_BATCH = 16,
};

typedef struct {
    uint32_t rate_khz;
    uint16_t clock;
    uint8_t tag;
} scope_rate;

// The default tag matches the original 4 kS/s scope stream.
static const scope_rate scope_rates[] = {
    {1, (CLOCK_CONFIG & ~0x1c) | (5 << 2), '3'}, // OSR 4096
    {2, (CLOCK_CONFIG & ~0x1c) | (4 << 2), '2'}, // OSR 2048
    {4, CLOCK_CONFIG, '1'},                     // OSR 1024
    {8, (CLOCK_CONFIG & ~0x1c) | (2 << 2), '4'}, // OSR 512
};

// Eight signed, big-endian 24-bit values as received from the ADC.
typedef struct {
    uint8_t magic[4];
    uint8_t sequence_le[4];
    uint8_t samples[CHANNELS * WORD_BYTES];
} scope_record;

_Static_assert(sizeof(scope_record) == 32, "Scope USB record size");
static scope_record scope_ring[SCOPE_RING_SIZE];
static _Atomic uint32_t scope_head;
static _Atomic uint32_t scope_tail;
static _Atomic uint32_t scope_requested_rate = SCOPE_DEFAULT_RATE_KHZ;

static void acquire_scope(void)
{
    uint8_t rx[FRAME_BYTES];
    uint32_t sequence = 0;
    uint32_t previous_us = 0;
    const scope_rate *active = &scope_rates[2];
    uint32_t last_request = active->rate_khz;
    // Drain the two entries that may have queued during the bench report.
    exchange(0, 0, rx);
    exchange(0, 0, rx);

    for (;;) {
        uint32_t requested = atomic_load_explicit(&scope_requested_rate, memory_order_acquire);
        if (requested != last_request) {
            last_request = requested;
            for (unsigned i = 0; i < sizeof(scope_rates) / sizeof(scope_rates[0]); ++i) {
                const scope_rate *next = &scope_rates[i];
                if (next->rate_khz == requested && next != active) {
                    int32_t settled[CHANNELS];
                    if (write_register(REG_CLOCK, next->clock) && capture(1, settled)) {
                        active = next;
                    } else {
                        write_register(REG_CLOCK, active->clock);
                    }
                    previous_us = 0;
                    break;
                }
            }
        }
        if (gpio_get(PIN_DRDY)) {
            tight_loop_contents();
            continue;
        }
        uint32_t now = time_us_32();
        uint32_t period_us = 1000 / active->rate_khz;
        uint32_t intervals = (now - previous_us + period_us / 2) / period_us;
        sequence += previous_us && intervals > 1 ? intervals : 1;
        previous_us = now;
        exchange(0, 0, rx);

        uint32_t head = atomic_load_explicit(&scope_head, memory_order_relaxed);
        uint32_t tail = atomic_load_explicit(&scope_tail, memory_order_acquire);
        if (head - tail == SCOPE_RING_SIZE || read_word(rx) != 0x01ff ||
            read_word(rx + CRC_OFFSET) != frame_crc(rx)) {
            continue;
        }
        scope_record *record = &scope_ring[head % SCOPE_RING_SIZE];
        memcpy(record->magic, "ADC", 3);
        record->magic[3] = active->tag;
        for (unsigned i = 0; i < sizeof(record->sequence_le); ++i) {
            record->sequence_le[i] = sequence >> (8 * i);
        }
        memcpy(record->samples, rx + WORD_BYTES, sizeof(record->samples));
        atomic_store_explicit(&scope_head, head + 1, memory_order_release);
    }
}

static void stream_scope(void)
{
#ifdef ADC_CAN
    while (!can_init(false)) {
        puts("ERROR strain-gauge CAN init failed");
        sleep_ms(1000);
    }
    absolute_time_t next_report = make_timeout_time_ms(1000);
    unsigned queued = 0;
#endif
    multicore_launch_core1(acquire_scope);
    for (;;) {
        uint32_t tail = atomic_load_explicit(&scope_tail, memory_order_relaxed);
        uint32_t head = atomic_load_explicit(&scope_head, memory_order_acquire);
#ifdef ADC_CAN
        for (; tail != head; ++tail) {
            const scope_record *record = &scope_ring[tail % SCOPE_RING_SIZE];
            uint32_t sequence = 0;
            for (unsigned i = 0; i < 4; ++i) sequence |= (uint32_t)record->sequence_le[i] << (8 * i);
            if (sequence % CAN_SCOPE_DECIMATION) continue;
            uint16_t number = sequence / CAN_SCOPE_DECIMATION;
            for (unsigned part = 0; part < CAN_SCOPE_PARTS; ++part) {
                uint8_t data[8] = {number & 0xff, number >> 8};
                memcpy(data + 2, record->samples + part * 6, 6);
                if (!can_send(CAN_SCOPE_FIRST_ID + part, data)) break;
                queued++;
            }
        }
        atomic_store_explicit(&scope_tail, tail, memory_order_release);
        if (time_reached(next_report)) {
            printf("CAN %lu MHz, queued %u frames, TREC 0x%08lx, BDIAG1 0x%08lx\n",
                   (unsigned long)(can_clock_hz() / 1000000), queued,
                   (unsigned long)can_error_counters(), (unsigned long)can_bus_diagnostics());
            if (!queued) can_reset_tx_fifo();
            queued = 0;
            next_report = make_timeout_time_ms(1000);
        }
        sleep_us(100);
#else
        if (!stdio_usb_connected()) {
            atomic_store_explicit(&scope_tail, head, memory_order_release);
            sleep_ms(1);
            continue;
        }
        int command = getchar_timeout_us(0);
        if (command == '1' || command == '2' || command == '4' || command == '8') {
            atomic_store_explicit(&scope_requested_rate, (uint32_t)(command - '0'), memory_order_release);
        }
        if (head - tail < SCOPE_BATCH) {
            sleep_us(100);
            continue;
        }
        // A reconnect can leave tail unaligned. Stop at the physical ring end.
        uint32_t count = SCOPE_RING_SIZE - tail % SCOPE_RING_SIZE;
        if (count > SCOPE_BATCH) {
            count = SCOPE_BATCH;
        }
        stdio_put_string((const char *)&scope_ring[tail % SCOPE_RING_SIZE],
                         count * sizeof(scope_record), false, false);
        atomic_store_explicit(&scope_tail, tail + count, memory_order_release);
#endif
    }
}
#endif

int main(void)
{
    init_output(PIN_CS, true);
    init_output(PIN_SYNC_RESET, true);
    init_output(PIN_CLOCK_ENABLE, true);
    init_output(PIN_LDO_ENABLE, true);
    gpio_init(PIN_DRDY);
    gpio_pull_up(PIN_DRDY);

    uint spi_hz = spi_init(spi1, 4000000);
    spi_set_format(spi1, 8, SPI_CPOL_0, SPI_CPHA_1, SPI_MSB_FIRST);
    gpio_set_function(PIN_DOUT, GPIO_FUNC_SPI);
    gpio_set_function(PIN_SCLK, GPIO_FUNC_SPI);
    gpio_set_function(PIN_DIN, GPIO_FUNC_SPI);

    stdio_init_all();
#ifndef ADC_CAN
    while (!stdio_usb_connected()) {
        sleep_ms(20);
    }
#endif

    for (;;) {
        printf("\nADS131M08 bench test (SPI1 mode 1, %u Hz)\n", spi_hz);
        if (start_adc()) {
#ifdef ADC_SCOPE
            stream_scope();
#else
            puts("ch0,ch1,ch2,ch3,ch4,ch5,ch6,ch7");
            int32_t sample[CHANNELS];
            while (capture(1, sample)) {
                for (unsigned ch = 0; ch < CHANNELS; ++ch) {
                    printf("%s%" PRId32, ch ? "," : "", sample[ch]);
                }
                putchar('\n');
                sleep_ms(250);
            }
#endif
        }
        puts("Retrying ADC in 2 seconds");
        sleep_ms(2000);
    }
}
