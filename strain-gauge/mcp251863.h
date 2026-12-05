#ifndef MCP251863_H
#define MCP251863_H

#include <stdbool.h>
#include <stdint.h>

bool can_init(bool receiver);
bool can_send(uint16_t id, const uint8_t data[8]);
bool can_receive(uint16_t *id, uint8_t data[8]);
uint32_t can_error_counters(void);
uint32_t can_bus_diagnostics(void);
uint32_t can_clock_hz(void);
void can_reset_tx_fifo(void);

#endif
