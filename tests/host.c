#include "platform.h"

static void flag(void)
{
    for (unsigned i=0;i<8;i++) receiveBit((0x7e>>i)&1);
}
static void wire(const uint8_t *p, unsigned n)
{
    unsigned run=0;
    for (unsigned i=0;i<n;i++)
        for (int j=0;j<8;j++) {
            bool bit=(p[i]>>j)&1;
            receiveBit(bit);
            run=bit ? run+1 : 0;
            if (run==5) {receiveBit(0);run=0;}
        }
    flag();
}

static void uart(void)
{
    uint8_t input[740];
    for (unsigned i=0;i<sizeof input;i++) input[i]=i;
    assert(VCPWrite(input,739));
    assert(!VCPWrite(input,1));
    busy=true;
    VCPTxCallback();
    assert(!usartTx && txPos==255);
    busy=false;
    for (int i=0;i<3;i++) {
        VCPTxCallback();
        assert(usartTx);
        VCPTxCallback();
        VCPTxComplete();
    }
    assert(captured==739 && !memcmp(capture,input,739));
    uint8_t bad[]={0xfe,0,0xfe,2,0xfd,1,0,0xfe,3,0x31,0xfe,3,1};
    assert(!FifoWrite(&vcpRxFifo,bad,sizeof bad));
    VCPRxCallback();
    VCPRxCallback();
    assert(health.parserErrors==4 && FifoFree(&vcpTxFifo)==739-12);
    FifoClear(&vcpTxFifo);
    assert(!FifoPush(&vcpRxFifo,0xfe));
    VCPRxCallback();
    tick+=101;
    VCPRxCallback();
    assert(health.partialTimeout==1 && !vcpRxMsgPosition);
    FifoClear(&vcpTxFifo);
    HAL_UART_ErrorCallback(&huart1);
    VCPRxCallback();
    assert(health.uartErrors==1);
    FifoClear(&vcpTxFifo);
    for (int i=0;i<5000;i++) {
        uint8_t d[]={0xfd,0,4,0x01};
        assert(!FifoWrite(&vcpRxFifo,d,sizeof d));
        VCPRxCallback();
        assert(FifoFree(&vcpTxFifo)==739-12);
        FifoClear(&vcpTxFifo);
    }
}

static void framing(void)
{
    SyncReset();
    flag();
    RxMessageCallback();
    FifoClear(&vcpTxFifo);
    uint8_t msg[]={53,1,0,0};
    uint16_t crc=crc16(msg,2);
    msg[2]=crc;msg[3]=crc>>8;
    wire(msg,4);
    RxMessageCallback();
    assert(HDLCPeerConnected);
    FifoClear(&vcpTxFifo);
    tick+=5000;
    HdlcCallback();
    assert(health.polls==1);
    unsigned freeBefore=FifoFree(&syncTxFifo);
    tick+=5000;
    HdlcCallback();
    assert(!HDLCPeerConnected && SyncRxState==SYNCED && health.stale==1);
    assert(health.polls==2 && FifoFree(&syncTxFifo)<freeBefore);
    FifoClear(&syncTxFifo);
    FifoClear(&vcpTxFifo);
    // Shared flag, corrupted FCS, then valid frame without any delay.
    msg[3]^=1;wire(msg,4);msg[3]^=1;wire(msg,4);
    RxMessageCallback(); RxMessageCallback();
    assert(HDLCPeerConnected && rxTotalFrames==3 && rxValidFrames==2);
    for (int j=0;j<8;j++) receiveBit(1);
    assert(SyncRxState==SEARCH);
    flag();wire(msg,4);RxMessageCallback();
    assert(HDLCPeerConnected && rxValidFrames==3);
    FifoClear(&vcpTxFifo);
    uint8_t oversize[270]={0};
    wire(oversize,sizeof oversize);
    assert(health.badFrame && SyncRxState==SYNCED);
    RxMessageCallback();
    FifoClear(&vcpTxFifo);
    // Loop the actual TX bit stuffer through the actual RX decoder.
    for (int j=0;j<10000;j++) {
        uint8_t body[251],r;
        unsigned n=j%251+1;
        for (unsigned i=0;i<n;i++) body[i]=j%3 ? i+j : 0x7e;
        HDLCSendUI(body,n);
        for (unsigned i=0;i<2700;i++) receiveBit(NextTxBit());
        RxMessageCallback();
        uint8_t header[]={0xfe,n+4,0x31,0};
        for (unsigned i=0;i<4;i++) assert(!FifoPop(&vcpTxFifo,&r) && r==header[i]);
        for (unsigned i=0;i<n;i++) assert(!FifoPop(&vcpTxFifo,&r) && r==body[i]);
        assert(FifoPop(&vcpTxFifo,&r));
    }
    tick=UINT32_MAX-2000;
    HdlcCallback();
    unsigned probes=health.polls;
    tick=3000;
    HdlcCallback();
    assert(health.polls==probes+1);
}
static void turnaround(void)
{
    uint8_t call[]={53,3,0x62,0x7d,0x7e,0xff,0,0};
    uint16_t fcs=crc16(call,6);
    call[6]=fcs;
    call[7]=fcs>>8;
    for (int delta=-10; delta<=1010; ++delta) {
        FifoClear(&vcpTxFifo);
        FifoClear(&syncTxFifo);
        flag();
        uint8_t rr[]={53,1,0,0};
        uint16_t check=crc16(rr,2);
        rr[2]=check; rr[3]=check>>8;
        wire(rr,4); RxMessageCallback();
        assert(HDLCPeerConnected);
        tick+=10000+delta;
        // Pending network voice plus an incoming PTT close to the timeout.
        HDLCSendUI(call+2,4);
        int tail=syncTxFifo.tail;
        HdlcCallback();
        FifoClear(&vcpTxFifo);
        wire(call,sizeof call);
        RxMessageCallback();
        assert(SyncRxState==SYNCED && syncTxFifo.tail==tail);
        uint8_t b, expected[]={254,8,49,0,0x62,0x7d,0x7e,0xff};
        for (unsigned j=0;j<sizeof expected;j++)
            assert(!FifoPop(&vcpTxFifo,&b) && b==expected[j]);
    }
    puts("PASS: 1021 PTT starts around peer timeout with queued TX");
}

int main(void)
{
    assert(crc16((const uint8_t*)"123456789",9)==0x906e);
    uart();
    framing();
    turnaround();
    puts("PASS: UART, FIFO, timers, FCS, resync, 10000 HDLC loopbacks");
}
