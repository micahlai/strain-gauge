#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"
#include "pico/stdio_usb.h"
#include "can_scope.h"
#include "mcp251863.h"

int main(void)
{
    stdio_init_all();
    while (!can_init(true)) {
        puts("ERROR CEVTeensy CAN init failed");
        sleep_ms(1000);
    }

    uint8_t record[32] = {'A', 'D', 'C', CAN_SCOPE_SERIAL_TAG};
    unsigned next_part = 0;
    uint16_t sample = 0;
    uint16_t previous_sample = 0;
    uint32_t sequence = 0;
    bool have_previous = false;
    absolute_time_t next_report = make_timeout_time_ms(1000);
    uint32_t complete = 0;
    for (;;) {
        uint8_t data[8];
        uint16_t id;
        if (can_receive(&id, data) &&
            id >= CAN_SCOPE_FIRST_ID && id < CAN_SCOPE_FIRST_ID + CAN_SCOPE_PARTS) {
            unsigned part = id - CAN_SCOPE_FIRST_ID;
            uint16_t number = data[0] | ((uint16_t)data[1] << 8);
            if (part == 0) {
                sample = number;
                next_part = 0;
            }
            if (part == next_part && number == sample) {
                memcpy(record + 8 + part * 6, data + 2, 6);
                if (++next_part == CAN_SCOPE_PARTS) {
                    uint16_t step = sample - previous_sample;
                    sequence += have_previous && step < 0x8000 ? step : 1;
                    previous_sample = sample;
                    have_previous = true;
                    for (unsigned i = 0; i < 4; ++i) record[4 + i] = sequence >> (8 * i);
                    if (stdio_usb_connected()) stdio_put_string((const char *)record, sizeof(record), false, false);
                    complete++;
                }
            } else {
                next_part = CAN_SCOPE_PARTS; // Discard incomplete groups until the next part 0.
            }
        }
        if (time_reached(next_report)) {
            if (complete == 0 && stdio_usb_connected()) {
                printf("ERROR Waiting for CAN samples (CEVTeensy %lu MHz, TREC 0x%08lx, BDIAG1 0x%08lx)\n",
                       (unsigned long)(can_clock_hz() / 1000000),
                       (unsigned long)can_error_counters(), (unsigned long)can_bus_diagnostics());
            }
            complete = 0;
            next_report = make_timeout_time_ms(1000);
        }
    }
}
