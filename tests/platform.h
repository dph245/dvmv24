#pragma once
// Exercise production code with a fake timer, UART and no hardware access.
#include "stm32f1xx_hal.h"
#include "log.h"
#include "util.h"
#include "fifo.h"
#include <stdio.h>
#include <string.h>
uint32_t tick;
UART_HandleTypeDef huart1;
unsigned long rxValidFrames, rxTotalFrames, txTotalFrames;
void log_log(int lv, const char *f, int n, const char *fmt, ...)
{ (void)lv; (void)f; (void)n; (void)fmt; }
bool GetBitAtPos(uint8_t b, uint8_t pos) { return (b>>pos)&1; }
void getUid(uint8_t *b) { memset(b,0,16); }
static bool busy;
static uint8_t capture[1024];
static unsigned captured;
int HAL_UART_Transmit_IT(UART_HandleTypeDef *h, uint8_t *b, uint16_t n)
{
    assert(h==&huart1 && n<=255 && captured+n<=sizeof capture);
    if (busy) return 1;
    memcpy(capture+captured,b,n);
    captured+=n;
    return HAL_OK;
}
#include "../fw/v24/src/sync.c"
#include "../fw/v24/src/hdlc.c"
#include "../fw/v24/src/vcp.c"
