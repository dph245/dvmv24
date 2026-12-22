/**
  ******************************************************************************
  * @file           : fifo.c
  * @brief          : Simple implementation of a FIFO in c
  * 
  * This was created from the guide at
  * https://embedjournal.com/implementing-circular-buffer-embedded-c/
  ******************************************************************************
  */

#include "fifo.h"
#include <string.h>

_Static_assert(ATOMIC_INT_LOCK_FREE == 2, "FIFO indices must be lock free");

unsigned FifoFree(const FIFO_t *c)
{
    int free = c->tail - c->head - 1;
    return free < 0 ? free + c->maxlen : free;
}

// Publish a whole frame in one store. IRQs stay enabled during both copies.
int FifoWrite(FIFO_t *c, const uint8_t *data, unsigned len)
{
    if (len > FifoFree(c)) return -1;
    unsigned head = c->head;
    unsigned first = c->maxlen - head;
    if (first > len) first = len;
    memcpy(c->buffer + head, data, first);
    if (first < len) memcpy(c->buffer, data + first, len - first);
    head += len;
    if (head >= (unsigned)c->maxlen) head -= c->maxlen;
    c->head = head;
    return 0;
}

int FifoPush(FIFO_t *c, uint8_t data)
{
    return FifoWrite(c, &data, 1);
}

int FifoPop(FIFO_t *c, uint8_t *data)
{
    int tail = c->tail;
    if (tail == c->head) return -1;
    *data = c->buffer[tail];
    c->tail = tail + 1 == c->maxlen ? 0 : tail + 1;
    return 0;
}

int FifoPeek(FIFO_t *c, uint8_t *data)
{
    int tail = c->tail;
    if (tail == c->head) return -1;
    *data = c->buffer[tail];
    return 0;
}

// Consumer only.
void FifoClear(FIFO_t *c)
{
    c->tail = c->head;
}
