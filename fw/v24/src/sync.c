/**
  ******************************************************************************
  * @file           : sync.c
  * @brief          : Synchronous serial physical layer handling code abstraction
  ******************************************************************************
  */

// self-referential include
#include "sync.h"
#include "health.h"

// Libs
#include "leds.h"
#include "stdio.h"
#include "fifo.h"
#include "log.h"
#include "util.h"
#include "config.h"
#include "hdlc.h"
#include "vcp.h"

bool falling = true;


extern unsigned long rxTotalFrames;
extern unsigned long rxValidFrames;
extern unsigned long txTotalFrames;

// TX fifo buffer
uint8_t syncTxBuf[SYNC_TX_BUF_LEN];
FIFO_t syncTxFifo = {
    .buffer = syncTxBuf,
    .head = 0,
    .tail = 0,
    .maxlen = SYNC_TX_BUF_LEN
};
// Current byte to transmit
uint8_t syncTxByte = 0;
volatile uint8_t syncTxBytePos = 0;

volatile bool syncTxFlag = false;

// RX fifo buffer
uint8_t syncRxBuf[SYNC_RX_BUF_LEN];
FIFO_t syncRxFifo = {
    .buffer = syncRxBuf,
    .head = 0,
    .tail = 0,
    .maxlen = SYNC_RX_BUF_LEN
};
// Delay eight wire bits so a flag is never mistaken for stuffed payload.
// Only the timer IRQ owns this decoder. The main loop sees complete frames.
volatile enum RxState SyncRxState = SEARCH;
static uint8_t window, pending, ones, rawOnes, bits, octet;
static uint8_t packet[1 + HDLC_MAX_FRAME_SIZE_BYTES];
static unsigned used;
static uint32_t seenSyncs, seenAborts;
static uint8_t txOnesCounter;
static bool txLastBit;

static void clearPartial(void)
{
    bits = octet = ones = pending = window = 0;
    used = 0;
}

void SyncStartup(TIM_HandleTypeDef *tim)
{
    HAL_TIM_Base_Start_IT(tim);
    log_info("Sync Serial Clocks Started");
}

/**
 * @brief Initialize the bit decoder and outgoing flag stream
*/
// Startup only, before enabling the timer. Idle and line errors never flush TX.
void SyncReset(void)
{
    clearPartial();
    rawOnes = 0;
    SyncRxState = SEARCH;
    syncTxByte = HDLC_SYNC_WORD;
    syncTxFlag = true;
    syncTxBytePos = 7;
    // Preload a complete opening flag even if the host submits data immediately.
    FifoPush(&syncTxFifo, HDLC_SYNC_WORD);
}

bool SyncAddTxBytes(const uint8_t *bytes, unsigned int len)
{
    return FifoWrite(&syncTxFifo, bytes, len) == 0;
}

void NextTxByte()
{
    // Reset flag
    syncTxFlag = false;
    
    // Check if we have data to send, and pop until we don't
    if (FifoPop(&syncTxFifo, &syncTxByte))
    {
        syncTxByte = HDLC_SYNC_WORD;
        LED_ACT(0);
    }
    else
    {
        LED_ACT(1);
    }

    // If we got a true flag, note it
    if (syncTxByte == HDLC_SYNC_WORD) { syncTxFlag = true; }
    // Unescape things if needed
    if (syncTxByte == HDLC_ESCAPE_CODE)
    {
        // Figure out the escaped byte
        if (FifoPop(&syncTxFifo, &syncTxByte))
        {
            syncTxByte = HDLC_SYNC_WORD;
            syncTxFlag = true;
            return;
        }
        // Escape the 0x7D
        if (syncTxByte == HDLC_ESCAPE_7D)
        {
            syncTxByte = 0x7D;
        }
        // Escape the 0x7E and note that it's not a flag
        else if (syncTxByte == HDLC_ESCAPE_7E)
        {
            syncTxByte = 0x7E; 
            syncTxFlag = false;
        }
    }
}

bool NextTxBit()
{
    // Check for stuffing first
    if (txOnesCounter == 5 && !syncTxFlag)
    {
        // Reset the counter
        txOnesCounter = 0;
        // Don't increment the position counter and return an extra 0
        return 0;
    }
    else
    {
        // Increment the bit in our current byte
        syncTxBytePos++;
        // Get the next byte if we've done all 8 bits
        if (syncTxBytePos >= 8)
        {
            syncTxBytePos = 0;
            NextTxByte();
        }
        // Get new bit
        txLastBit = GetBitAtPos(syncTxByte, syncTxBytePos);
        // If it's a 1, increment our ones counter
        if (txLastBit) {
            txOnesCounter++;
        // If it's a zero, reset our ones counter
        } else {
            txOnesCounter = 0;
        }
        return txLastBit;
    }
}

/**
 * @brief called from main loop and tries to parse bytes from the fifo into messages
*/
void RxMessageCallback(void)
{
    uint8_t len, msg[HDLC_MAX_FRAME_SIZE_BYTES];
    if (seenAborts != health.aborts) {
        seenAborts = health.aborts;
        HdlcReset();
        VCPWriteDebug1("HDLC frame sync lost");
    }
    if (seenSyncs != health.syncs) {
        seenSyncs = health.syncs;
        VCPWriteDebug1("HDLC RX now synced");
    }
    if (FifoPop(&syncRxFifo, &len)) return;
    for (unsigned i = 0; i < len; ++i)
        if (FifoPop(&syncRxFifo, &msg[i])) return;
    // A bad FCS invalidates one frame, not the next flag or a pending TX.
    HDLCParseMsg(msg, len);
}

static void loseCarrier(void)
{
    if (SyncRxState == SYNCED) health.aborts++;
    SyncRxState = SEARCH;
    clearPartial();
}

static void receiveBit(bool bit)
{
    if (bit) {
        if (rawOnes < 7) rawOnes++;
        if (rawOnes == 7) {
            loseCarrier();
            return;
        }
    } else rawOnes = 0;

    uint8_t delayed = window & 1;
    window = (window >> 1) | ((uint8_t)bit << 7);
    if (pending == 8) {
        if (SyncRxState == SYNCED) {
            if (ones == 5) {
                if (delayed) {
                    loseCarrier();
                    return;
                }
                ones = 0; // discard the stuffed zero
            } else {
                ones = delayed ? ones + 1 : 0;
                octet |= delayed << bits;
                if (++bits == 8) {
                    if (used == HDLC_MAX_FRAME_SIZE_BYTES) {
                        health.badFrame++;
                        SyncRxState = SEARCH;
                        used = bits = octet = ones = 0;
                    } else {
                        packet[++used] = octet;
                        bits = octet = 0;
                    }
                }
            }
        }
    } else pending++;

    if (pending == 8 && window == HDLC_SYNC_WORD) {
        if (SyncRxState != SYNCED) {
            SyncRxState = SYNCED;
            health.syncs++;
        } else if (bits || ones == 5 || (used && used < 4)) {
            health.badFrame++;
        } else if (used) {
            packet[0] = used;
            if (FifoWrite(&syncRxFifo, packet, used + 1)) health.rxFull++;
        }
        // Every closing flag can also start the next frame.
        clearPartial();
    }
}

void SyncTimerCallback(void)
{
    // We do serial stuff on the rising edge of the clock.
    if (falling)
    {
        falling = false;
        // Set clocks high before we do anything
        TXCLK_HIGH();
        // Set TX pins to their proper state
        SET_TXD(NextTxBit());
        //SET_CTS(cts);
        // Read RX pins
        receiveBit(GET_RXD());
    }
    // On the falling edge we do nothing
    else
    {
        falling = true;
        // Gate the TX & RX pins
        TXCLK_LOW();
    }
}

/**
 * @brief Report the free space in the fifo, divided by the LDU frame size in bytes
*/
uint8_t SyncGetTxFree()
{
    return FifoFree(&syncTxFifo) / P25_V24_LDU_FRAME_LENGTH_BYTES;
}
