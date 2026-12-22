// Independent wire encoder and bit-by-bit oracle, no radio or serial device.
#include "platform.h"
#include <stdlib.h>

typedef struct {
    uint8_t bits[8192];
    unsigned in, out;
} Stream;
static Stream down, up;
static unsigned sent, received, verified, rr, stats, max_delay;
static const unsigned sizes[] = {22,14,17,17,17,17,17,17,16};

static void put(Stream *s, unsigned bit)
{
    assert(s->in-s->out < sizeof s->bits);
    s->bits[s->in++ % sizeof s->bits] = bit;
}
static void idle(Stream *s)
{
    for (unsigned i=0;i<8;i++) put(s,(0x7e>>i)&1);
}
static unsigned take(Stream *s)
{
    if (s->out==s->in) idle(s);
    return s->bits[s->out++ % sizeof s->bits];
}
static void encode(Stream *s, unsigned address, const uint8_t *voice, unsigned len)
{
    uint8_t bytes[32] = {address, voice ? 3 : 1};
    if (len) memcpy(bytes+2,voice,len);
    unsigned crc=65535;
    for (unsigned i=0;i<len+2;i++) {
        crc ^= bytes[i];
        for (int j=0;j<8;j++) crc=(crc>>1)^((crc&1)?0x8408:0);
    }
    bytes[len+2]=~crc;
    bytes[len+3]=(~crc)>>8;
    unsigned ones=0;
    for (unsigned i=0;i<len+4;i++)
        for (unsigned j=0;j<8;j++) {
            unsigned bit=(bytes[i]>>j)&1;
            put(s,bit);
            ones=bit?ones+1:0;
            if (ones==5) {put(s,0);ones=0;}
        }
    idle(s); idle(s);
}
static unsigned payload(uint8_t *p, unsigned seq, unsigned salt)
{
    unsigned n=sizes[seq%9];
    uint32_t x=seq+salt;
    p[0]=0x62+seq%18;
    for (unsigned i=1;i<n;i++) {
        x=x*1664525u+1013904223u;
        p[i]=x>>24;
    }
    return n;
}
static void drain(void)
{
    uint8_t msg[255];
    while (!FifoPop(&vcpTxFifo,msg)) {
        assert(msg[0]==254);
        assert(!FifoPop(&vcpTxFifo,msg+1) && msg[1]>=3);
        for (unsigned i=2;i<msg[1];i++) assert(!FifoPop(&vcpTxFifo,msg+i));
        if (msg[2]==49) {
            uint8_t expected[22];
            unsigned n=payload(expected,verified++,123);
            assert(msg[1]==n+4 && !msg[3] && !memcmp(msg+4,expected,n));
        } else {
            assert(msg[2]>=0xf1 && msg[2]<=0xf4);
            if (msg[2]==0xf4) stats++;
        }
    }
}
static void slot(unsigned i, bool tx, bool rx)
{
    // One 20 ms voice slot. Timer rollover occurs inside the first minute.
    tick+=20;
    uint8_t req[26]={254,0,49,0};
    if (i%3000==0) encode(&up,53,NULL,0);
    if (rx) {
        unsigned n=payload(req+4,received++,123);
        encode(&up,53,req+4,n);
    }
    if (i%250==249) {encode(&down,11,NULL,0);rr++;}
    HdlcCallback();
    if (tx) {
        unsigned n=payload(req+4,sent++,321);
        req[1]=n+4;
        encode(&down,53,req+4,n);
        for (unsigned j=0;j<n+4;j++) {
            usartRxBuffer=req[j];
            HAL_UART_RxCpltCallback(&huart1);
            if (j==2) VCPRxCallback();
        }
    }
    VCPRxCallback();
    for (unsigned k=0;k<192;k++) {
        unsigned actual=NextTxBit(), expected=take(&down);
        if (actual!=expected) {
            fprintf(stderr,"TX mismatch slot=%u bit=%u expected=%u actual=%u\n",i,k,expected,actual);
            abort();
        }
        receiveBit(take(&up));
        if (k%16==15) RxMessageCallback();
    }
    drain();
    assert(received>=verified && received-verified<=2);
    if (received-verified>max_delay) max_delay=received-verified;
    assert(SyncRxState==SYNCED && !health.aborts && !health.badFrame);
    assert(!health.rxFull && !health.txFull && !health.hostFull && !health.uartFull);
    assert(!health.uartErrors && !health.parserErrors && !health.partialTimeout);
}
int main(int argc,char **argv)
{
    unsigned minutes=argc==2 ? atoi(argv[1]) : 1;
    assert(minutes>=1 && minutes<=1440);
    SyncReset();
    tick=UINT32_MAX-23000;
    lastRR=lastStatus=lastRx=tick;
    idle(&up); idle(&down);
    // Acquire the peer address before the first downlink.
    encode(&up,53,NULL,0);
    for (int i=0;i<96;i++) {
        assert(NextTxBit()==take(&down));
        receiveBit(take(&up));
    }
    RxMessageCallback();drain();
    assert(HDLCPeerConnected && peerAddress==53);
    unsigned slots=minutes*3000;
    for (unsigned i=0;i<slots;i++) {
        unsigned phase=i%3000;
        // 20s downlink, 15s uplink, 5s both, 20s idle.
        slot(i,phase<1000 || (phase>=1750 && phase<2000),phase>=1000 && phase<2000);
    }
    slot(slots,false,false);
    assert(received==verified && health.polls==rr && txTotalFrames==sent+rr);
    assert(rxTotalFrames==rxValidFrames && rxValidFrames==received+minutes+2);
    assert(health.stale==minutes && stats==minutes*10);
    printf("PASS: %u virtual minutes, TX %u, RX %u, RR %u, idle %u, status frames %u, max outstanding RX %u\n",
           minutes,sent,verified,rr,health.stale,stats,max_delay);
}
