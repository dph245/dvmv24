#include "platform.h"

static void check_headers(void)
{
    // Test header boundaries only. Never dispatch a reset or flash command.
    for (unsigned n=0;n<65536;n++) {
        assert(!acceptByte(253));
        assert(!acceptByte(n>>8));
        assert(!acceptByte(n));
        assert(vcpRxMsgPosition==(n>=4 && n<=255 ? 3 : 0));
        vcpRxReset();
        if (n<256) {
            assert(!acceptByte(254));
            assert(!acceptByte(n));
            assert(vcpRxMsgPosition==(n>=3 ? 2 : 0));
            vcpRxReset();
        }
    }
    assert(health.parserErrors==65536-252+3);
    puts("PASS: 65792 VCP header lengths");
}

static void uart_recovery(void)
{
    uint8_t msg[]={254,3,1};
    for (unsigned i=0;i<1000;i++) {
        assert(!FifoWrite(&vcpRxFifo,msg,2));
        VCPRxCallback();
        tick+=100;
        VCPRxCallback();
        assert(vcpRxMsgPosition==2);
        // A fresh status frame waiting after timeout must survive.
        tick++;
        assert(!FifoWrite(&vcpRxFifo,msg,3));
        VCPRxCallback();
        assert(!vcpRxMsgPosition && health.partialTimeout==i+1);
        FifoClear(&vcpTxFifo);
        if (i%2) {
            HAL_UART_ErrorCallback(&huart1);
        } else {
            for (unsigned j=0;j<VCP_RX_BUF_LEN;j++) HAL_UART_RxCpltCallback(&huart1);
        }
        VCPRxCallback();
        FifoClear(&vcpTxFifo);
        assert(!FifoWrite(&vcpRxFifo,msg,3));
        VCPRxCallback();
        assert(FifoFree(&vcpTxFifo)==VCP_TX_BUF_LEN-1-12);
        FifoClear(&vcpTxFifo);
    }
    assert(health.uartErrors==500 && health.uartFull==500);
    puts("PASS: 1000 partial timeouts, 500 UART errors, 500 UART overflows");
}

static void congestion(void)
{
    SyncReset();
    for (int i=0;i<8;i++) receiveBit(NextTxBit());
    RxMessageCallback();
    FifoClear(&vcpTxFifo);
    peerAddress=53;
    uint8_t p[251];
    memset(p,0x7e,sizeof p);
    // Two escaped maximum-size frames fit, a third must not publish a prefix.
    HDLCSendUI(p,sizeof p);
    HDLCSendUI(p,sizeof p);
    int h=syncTxFifo.head;
    HDLCSendUI(p,sizeof p);
    assert(syncTxFifo.head==h && health.txFull==1);
    for (int i=0;i<6000;i++) receiveBit(NextTxBit());
    for (int i=0;i<2;i++) {
        RxMessageCallback();
        uint8_t b, header[]={254,255,49,0};
        for (int j=0;j<4;j++) assert(!FifoPop(&vcpTxFifo,&b) && b==header[j]);
        for (int j=0;j<251;j++) assert(!FifoPop(&vcpTxFifo,&b) && b==0x7e);
        assert(FifoPop(&vcpTxFifo,&b));
    }
    for (int i=0;i<5;i++) {
        p[0]=i;
        HDLCSendUI(p,sizeof p);
        for (int j=0;j<2700;j++) receiveBit(NextTxBit());
    }
    assert(health.rxFull==1);
    for (int i=0;i<4;i++) {
        RxMessageCallback();
        uint8_t b;
        for (int j=0;j<5;j++) assert(!FifoPop(&vcpTxFifo,&b));
        assert(b==i);
        FifoClear(&vcpTxFifo);
    }
    HDLCSendUI(p,1);
    for (int j=0;j<100;j++) receiveBit(NextTxBit());
    RxMessageCallback();
    assert(rxValidFrames==7 && rxTotalFrames==7);
    assert(FifoFree(&vcpTxFifo)==VCP_TX_BUF_LEN-1-5);
    FifoClear(&vcpTxFifo);
    puts("PASS: HDLC TX/RX saturation, ordered recovery, no partial frames");
}

static void noise(void)
{
    uint32_t seed=0x5a305116;
    unsigned good=rxValidFrames;
    // Negative control: after abort the wire has no opening flag. A payload
    // alone must not be interpreted as a complete frame. Its trailing flags
    // permit the following voice to be received.
    for (int j=0;j<8;j++) receiveBit(1);
    while (syncTxBytePos != 7) (void)NextTxBit();
    uint8_t sample[]={0x62,1,2};
    HDLCSendUI(sample,sizeof sample);
    for (int j=0;j<128;j++) receiveBit(NextTxBit());
    RxMessageCallback();
    assert(rxValidFrames==good && SyncRxState==SYNCED);
    FifoClear(&vcpTxFifo);
    HDLCSendUI(sample,sizeof sample);
    for (int j=0;j<128;j++) receiveBit(NextTxBit());
    RxMessageCallback();
    assert(rxValidFrames==good+1);
    good++;
    FifoClear(&vcpTxFifo);
    puts("PASS: missing opening flag rejected, next frame accepted");
    for (int i=0;i<10000;i++) {
        for (int j=0;j<i%113;j++) {
            seed=1664525u*seed+1013904223u;
            receiveBit(seed>>31);
        }
        for (int j=0;j<8;j++) receiveBit(1);
        // Drain any preceding noise, then prove immediate recovery.
        for (int j=0;j<5;j++) RxMessageCallback();
        FifoClear(&vcpTxFifo);
        // Finish the interrupted idle byte before transmitting exactly one opening flag.
        while (syncTxBytePos != 7) (void)NextTxBit();
        for (int j=0;j<8;j++) receiveBit(NextTxBit());
        RxMessageCallback();
        assert(SyncRxState==SYNCED);
        FifoClear(&vcpTxFifo); // sync notification
        uint8_t voice[]={0x62, i>>8, i};
        HDLCSendUI(voice,sizeof voice);
        for (int j=0;j<128;j++) receiveBit(NextTxBit());
        RxMessageCallback();
        if (rxValidFrames!=good+1) fprintf(stderr,"i=%d good=%lu want=%u txpos=%u state=%d bad=%u\n",i,rxValidFrames,good+1,syncTxBytePos,SyncRxState,health.badFrame);
        good++;
        assert(SyncRxState==SYNCED && rxValidFrames==good);
        uint8_t b;
        uint8_t expected[]={254,7,49,0,0x62,i>>8,i};
        for (int j=0;j<7;j++) assert(!FifoPop(&vcpTxFifo,&b) && b==expected[j]);
        assert(FifoPop(&vcpTxFifo,&b));
        FifoClear(&vcpTxFifo);
    }
    puts("PASS: 10000 noise/abort sequences followed by valid voice");
}
int main(void)
{
    check_headers();
    uart_recovery();
    congestion();
    noise();
}
