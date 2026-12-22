#pragma once
#include <stdint.h>

// Single writer per counter. Snapshot in main, never format text in an IRQ.
typedef struct {
    volatile uint32_t aborts, badFrame, rxFull, syncs;
    volatile uint32_t uartErrors, uartFull;
    uint32_t txFull, hostFull, parserErrors, partialTimeout, stale, polls;
    uint32_t resetFlags;
} Health;
extern Health health;
