// SPI framing and controller setup follow the CEVTeensy CAN bench test
// and Microchip MCP251863 datasheet DS20006624B.
#include <stdio.h>
#include <string.h>
#include "hardware/spi.h"
#include "pico/stdlib.h"
#include "can_scope.h"
#include "mcp251863.h"

enum {
    MISO = 0, CS = 1, SCK = 2, MOSI = 3, STANDBY = 4,
    CON = 0x000, NBTCFG = 0x004, TBC = 0x010, TSCON = 0x014,
    TREC = 0x034, BDIAG1 = 0x03c,
    TXCON = 0x05c, TXSTA = 0x060, TXUA = 0x064,
    RXCON = 0x068, RXSTA = 0x06c, RXUA = 0x070,
    FLTCON = 0x1d0, FLTOBJ = 0x1f0, MASK = 0x1f4,
    RAM = 0x400, OSC = 0xe00, ECCCON = 0xe0c,
    OBJECT_BYTES = 16,
    BITRATE = 500000,
};

_Static_assert(CAN_CLOCK_HZ == 0 || CAN_CLOCK_HZ == 4000000 || CAN_CLOCK_HZ == 20000000 ||
               CAN_CLOCK_HZ == 40000000, "Unsupported CAN oscillator");
static uint32_t system_clock;

static void begin_spi(uint8_t opcode, uint16_t address)
{
    const uint8_t header[] = {(opcode << 4) | (address >> 8), address & 0xff};
    gpio_put(CS, false);
    busy_wait_us_32(1);
    spi_write_blocking(spi0, header, sizeof(header));
}

static void end_spi(void)
{
    gpio_put(CS, true);
    busy_wait_us_32(1);
}

static void read_bytes(uint16_t reg, uint8_t *data, size_t length)
{
    begin_spi(3, reg);
    spi_read_blocking(spi0, 0, data, length);
    end_spi();
}

static void write_bytes(uint16_t reg, const uint8_t *data, size_t length)
{
    begin_spi(2, reg);
    spi_write_blocking(spi0, data, length);
    end_spi();
}

static uint32_t unpack(const uint8_t *data)
{
    return (uint32_t)data[0] | ((uint32_t)data[1] << 8) |
           ((uint32_t)data[2] << 16) | ((uint32_t)data[3] << 24);
}

static uint32_t read_register(uint16_t reg)
{
    uint8_t data[4];
    read_bytes(reg, data, sizeof(data));
    return unpack(data);
}

static void write_register(uint16_t reg, uint32_t value)
{
    const uint8_t data[] = {value, value >> 8, value >> 16, value >> 24};
    write_bytes(reg, data, sizeof(data));
}

static void write_byte(uint16_t reg, uint8_t value)
{
    write_bytes(reg, &value, 1);
}

static bool wait_register(uint16_t reg, uint32_t mask, uint32_t value)
{
    absolute_time_t deadline = make_timeout_time_ms(100);
    do {
        if ((read_register(reg) & mask) == value) return true;
        sleep_ms(1);
    } while (!time_reached(deadline));
    printf("ERROR CAN register 0x%03x got 0x%08lx\n", reg, (unsigned long)read_register(reg));
    return false;
}

static uint32_t detect_crystal(void)
{
    write_register(TSCON, 1u << 16); // Time base enabled, one tick per system clock.
    const uint32_t start = read_register(TBC);
    const uint32_t start_us = time_us_32();
    sleep_ms(10);
    const uint32_t ticks = read_register(TBC) - start;
    const uint32_t elapsed_us = time_us_32() - start_us;
    write_register(TSCON, 0);
    const uint32_t mhz = (ticks + elapsed_us / 2) / elapsed_us;
    if (mhz >= 38 && mhz <= 42) return 40000000;
    if (mhz >= 19 && mhz <= 21) return 20000000;
    if (mhz == 4) return 4000000;
    printf("ERROR CAN unexpected crystal rate, measured %lu MHz\n", (unsigned long)mhz);
    return 0;
}

bool can_init(bool receiver)
{
    gpio_init(CS);
    gpio_put(CS, true);
    gpio_set_dir(CS, GPIO_OUT);
    gpio_init(STANDBY);
    gpio_put(STANDBY, true);
    gpio_set_dir(STANDBY, GPIO_OUT);
    spi_init(spi0, 1000000);
    gpio_set_function(MISO, GPIO_FUNC_SPI);
    gpio_set_function(SCK, GPIO_FUNC_SPI);
    gpio_set_function(MOSI, GPIO_FUNC_SPI);

    begin_spi(0, 0); // SPI reset.
    end_spi();
    sleep_ms(10);
    if (!wait_register(CON, 7u << 21, 4u << 21)) return false;
    write_byte(OSC, 0); // Disable PLL and clock divider to measure the crystal.
    if (!wait_register(OSC, (1u << 10) | (1u << 12), 1u << 10)) return false;
    const uint32_t crystal = CAN_CLOCK_HZ ? CAN_CLOCK_HZ : detect_crystal();
    if (!crystal) return false;
    const bool pll = crystal == 4000000;
    write_byte(OSC, pll);
    const uint32_t ready = (1u << 10) | (pll ? 1u << 8 : 0);
    if (!wait_register(OSC, ready | (1u << 12), ready)) return false;

    system_clock = pll ? 40000000 : crystal;
    const uint32_t quanta = system_clock / BITRATE;
    const uint32_t segment2 = quanta / 5;
    const uint32_t segment1 = quanta - segment2 - 1;
    const uint32_t timing = ((segment1 - 1) << 16) | ((segment2 - 1) << 8) | (segment2 - 1);
    write_register(NBTCFG, timing);
    if (!wait_register(NBTCFG, 0xffffffff, timing)) return false;

    write_register(ECCCON, 1);
    for (uint16_t offset = 0; offset < 2048; offset += 4) write_register(RAM + offset, 0);
    write_register(CON, (4u << 24) | (1u << 16) | (1u << 5));
    write_register(RXCON, (receiver ? 31u : 0u) << 24);
    write_register(FLTOBJ, CAN_SCOPE_FIRST_ID);
    write_register(MASK, (1u << 30) | 0x7fcu);
    write_byte(FLTCON, 0x82); // Filter 0 to FIFO2.
    if (!receiver) {
        write_register(TXCON, (7u << 24) | (1u << 16) | (1u << 7)); // FIFO1, eight TX slots.
        write_byte(CON + 3, 2); // Internal loopback with the transceiver in standby.
        if (!wait_register(CON, 7u << 21, 2u << 21)) return false;
        const uint8_t pattern[8] = {0x43, 0x41, 0x4e, 0x31, 0x55, 0xaa, 0x00, 0xff};
        uint8_t received[8];
        uint16_t id;
        if (!can_send(CAN_SCOPE_FIRST_ID, pattern) || !wait_register(RXSTA, 1, 1) ||
            !can_receive(&id, received) || id != CAN_SCOPE_FIRST_ID ||
            memcmp(pattern, received, sizeof(pattern))) {
            puts("ERROR CAN internal loopback failed");
            return false;
        }
        write_byte(CON + 3, 4);
        if (!wait_register(CON, 7u << 21, 4u << 21)) return false;
    }
    gpio_put(STANDBY, false);
    write_byte(CON + 3, 6); // Normal Classical CAN mode.
    if (!wait_register(CON, 7u << 21, 6u << 21)) {
        gpio_put(STANDBY, true);
        return false;
    }
    return true;
}

static bool fifo_address(uint16_t reg, uint16_t *address)
{
    uint32_t offset = read_register(reg);
    if ((offset & 3) || offset > 2048 - OBJECT_BYTES) return false;
    *address = RAM + offset;
    return true;
}

bool can_send(uint16_t id, const uint8_t data[8])
{
    uint16_t address;
    if (!(read_register(TXSTA) & 1) || !fifo_address(TXUA, &address)) return false;
    uint8_t frame[OBJECT_BYTES] = {id & 0xff, id >> 8, 0, 0, 8};
    memcpy(frame + 8, data, 8);
    write_bytes(address, frame, sizeof(frame));
    write_byte(TXCON + 1, 3); // UINC + TXREQ.
    return true;
}

bool can_receive(uint16_t *id, uint8_t data[8])
{
    uint16_t address;
    if (!(read_register(RXSTA) & 1) || !fifo_address(RXUA, &address)) return false;
    uint8_t frame[OBJECT_BYTES];
    read_bytes(address, frame, sizeof(frame));
    write_byte(RXCON + 1, 1); // UINC.
    *id = (frame[4] == 8) ? unpack(frame) & 0x7ff : UINT16_MAX;
    memcpy(data, frame + 8, 8);
    return true;
}

uint32_t can_error_counters(void)
{
    return read_register(TREC);
}

uint32_t can_bus_diagnostics(void)
{
    return read_register(BDIAG1);
}

uint32_t can_clock_hz(void)
{
    return system_clock;
}

void can_reset_tx_fifo(void)
{
    write_byte(TXCON + 1, 1u << 2);
    wait_register(TXCON, 1u << 10, 0);
}
