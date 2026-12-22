#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include "fifo.h"

static uint8_t bytes[257];
static FIFO_t fifo = {.buffer=bytes, .maxlen=sizeof bytes};
enum { FRAMES = 100000 };

static void *producer(void *ignored)
{
    (void)ignored;
    for (unsigned i=0; i<FRAMES; ++i) {
        uint8_t packet[64];
        packet[0] = i%63 + 1;
        for (int j=1; j<=packet[0]; ++j) packet[j] = i+j;
        while (FifoWrite(&fifo,packet,packet[0]+1)) {}
    }
    return NULL;
}

int main(void)
{
    pthread_t writer;
    assert(!pthread_create(&writer,NULL,producer,NULL));
    for (unsigned i=0; i<FRAMES; ++i) {
        uint8_t len, value;
        while (FifoPop(&fifo,&len)) {}
        assert(len == i%63+1);
        for (int j=1; j<=len; ++j) {
            assert(!FifoPop(&fifo,&value));
            assert(value == (uint8_t)(i+j));
        }
    }
    assert(!pthread_join(writer,NULL));
    assert(FifoFree(&fifo)==sizeof bytes-1);
    puts("PASS: 100000 concurrent FIFO frame transfers");
}
