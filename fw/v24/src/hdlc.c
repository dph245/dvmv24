/**
  ******************************************************************************
  * @file           : HDLC.c
  * @brief          : HDLC framing utilities
  ******************************************************************************
  */

// self-referential include
#include "hdlc.h"
#include "health.h"

#include "sync.h"
#include "stdio.h"
#include "string.h"
#include "util.h"
#include "vcp.h"

Health health;
static uint32_t lastRx, lastRR, lastStatus;

// Address of the V24 peer (quantar), received from first SABM
uint8_t peerAddress = 0x0;

bool HDLCPeerConnected = false;

/**
 * @brief Calculate FCS for data array
 * @param *data pointer to data array
 * @param crc seed for CRC generation
 * @param len length of data array
 * @return FCS value, properly reversed for HDLC order
 * 
 * adapted from 
 * https://stackoverflow.com/questions/59966346/how-should-i-implement-crc-for-hdlc-crc16-ccitt
 * 
 * Handy calculator for reference:
 * http://www.sunshine2k.de/coding/javascript/crc/crc_js.html
 * (use CRC16_X_25 preset)
*/
uint16_t crc16(const uint8_t *data, uint8_t len)
{
    uint16_t crc = 0xFFFF;
    while (len--)
    {
        crc = (crc >> 8) ^ crcTable[(crc^*data++)&0xFF];
    }
    crc ^= 0xFFFF;
    return crc;
}

void HdlcReset()
{
    if (HDLCPeerConnected)
    {
        HDLCPeerConnected = false;
        log_info("HDLC reset");
        VCPWriteDebug1("HDLC reset");
    }
}

/**
 * @brief called every loop of main, handles HDLC timers
*/
void HdlcCallback()
{
    const uint32_t now = HAL_GetTick();
    // Inactivity says nothing about the bit clock. Keep receiving flags.
    if (HDLCPeerConnected && now - lastRx >= RX_TIMEOUT) {
        HDLCPeerConnected = false;
        health.stale++;
        VCPWriteDebug1("HDLC peer idle, RX remains active");
    }
    // Probe even before the first peer RR. UI traffic does not move this timer.
    if (SyncRxState == SYNCED && now - lastRR >= RR_INTERVAL) {
        lastRR = now;
        HDLCSendRR();
    }

    // Periodic status print
    #ifdef PERIODIC_STATUS
    if (now - lastStatus >= PERIODIC_STATUS_INT)
    {
        lastStatus = now;
        VCPWriteDebug4("HDLC abort/format/RXfull", health.aborts, health.badFrame, health.rxFull);
        VCPWriteDebug4("HDLC idle/RR/TXfull", health.stale, health.polls, health.txFull);
        VCPWriteDebug4("VCP UART/RXfull/TXfull", health.uartErrors, health.uartFull, health.hostFull);
        VCPWriteDebug4("VCP invalid/timeout/resetCSR", health.parserErrors, health.partialTimeout, health.resetFlags);
        uint32_t errFrames = rxTotalFrames - rxValidFrames;
        if (HDLCPeerConnected)
        {
            log_info("V24 peer connected. Frames RX: %u, TX: %u, ER: %u", rxValidFrames, txTotalFrames, errFrames);
            VCPWriteDebug4("V24 peer connected. Frames RX/TX/ER:", rxValidFrames, txTotalFrames, errFrames);
        }
        else if (SyncRxState == SYNCED)
        {
            log_info("HDLC synced, waiting for peer. Frames: [RX: %u, TX: %u, ER: %u]", rxValidFrames, txTotalFrames, errFrames);
            VCPWriteDebug4("HDLC synced, waiting for peer. RX/TX/ER:", rxValidFrames, txTotalFrames, errFrames);
        }
        else if (SyncRxState == SEARCH)
        {
            log_warn("HDLC frame sync lost");
            VCPWriteDebug1("HDLC frame sync lost");
        }
    }
    #endif
}

// Include both trailing flags in the same FIFO publication as the payload.
static bool hdlcEncodeAndSendFrame(const uint8_t *data, uint8_t len)
{
    if (len > HDLC_MAX_FRAME_SIZE_BYTES - 2) return false;
    uint16_t fcs = crc16(data, len);
    uint8_t frame[HDLC_MAX_FRAME_SIZE_BYTES];
    uint8_t encoded[2 * HDLC_MAX_FRAME_SIZE_BYTES + FRAME_SPACING];
    memcpy(frame, data, len);
    frame[len] = low(fcs);
    frame[len + 1] = high(fcs);
    unsigned n = len + 2;
    n += HDLCEscape(encoded, frame, n);
    memset(encoded + n, HDLC_SYNC_WORD, FRAME_SPACING);
    if (!SyncAddTxBytes(encoded, n + FRAME_SPACING)) {
        health.txFull++;
        return false;
    }
    txTotalFrames++;
    return true;
}

/**
 * @brief Send SABM (Set Asynchronous Balanced Mode) message to address
 * @param address address to send
*/
void HDLCSendSABM(uint8_t address)
{
    const uint8_t data[2] = { address, HDLC_CTRL_SABM };
    hdlcEncodeAndSendFrame(data, 2);
    log_info("Sent SABM frame");
}

void HDLCSendUA(uint8_t address)
{
    const uint8_t data[2] = { address, HDLC_CTRL_UA };
    hdlcEncodeAndSendFrame(data, 2);
    log_info("Sent UA frame");
}

void HDLCSendXID(uint8_t address, uint8_t msg_type, uint8_t site, uint8_t station_type)
{
    const uint8_t data[10] = { address, HDLC_CTRL_XID, msg_type, (site * 2) + 1, station_type, 0, 0, 0, 0, 0xFF };
    hdlcEncodeAndSendFrame(data, 10);
    log_info("Sent XID frame");
}

void HDLCSendRR()
{
    const uint8_t data[2] = { HDLC_ADDRESS, 0x01 };
    if (hdlcEncodeAndSendFrame(data, 2)) health.polls++;
}

void HDLCSendUI(uint8_t *msgData, uint8_t len)
{
    if (len > HDLC_MAX_FRAME_SIZE_BYTES - 4) return;
    // We need 2 extra bytes for address and control
    uint8_t data[HDLC_MAX_FRAME_SIZE_BYTES];
    data[0] = peerAddress;
    data[1] = HDLC_CTRL_UI;
    memcpy(&data[2], msgData, len);
    // Encode frame
    hdlcEncodeAndSendFrame(data, len + 2);
    log_info("Sent UI frame (len: %d)", len);
}

/**
 * @brief Checks an HDLC message for correct FCS
 * 
 * @param msg pointer to HDLC message
 * @param len length of HDLC message
 * 
 * @return true on good FCS, false if not
*/
bool HDLCCheckFCS(uint8_t *msg, uint8_t len)
{
    if (len < 4) return false;
    // Get received FCS from last two bytes of message
    uint16_t msg_fcs = (msg[len-1]<<8) | msg[len-2];
    // Calculate FCS for all bytes except the last two
    uint16_t calc_fcs = crc16(msg, len-2);
    // Return
    if (msg_fcs != calc_fcs)
    {
        log_error("Expected FCS %04X, Got FCS %04X", calc_fcs, msg_fcs);
        return false;
    }
    else
    {
        return true;
    }
}

/**
 * @brief Parse any values that need escaping (0x7E or 0x7D) and escape them
 * 
 * @param *out output buffer to write the unescaped data to (must be big enough!)
 * @param *msg input data to escape
 * @param len input data length
 * 
 * @returns the number of escape sequences
*/
uint8_t HDLCEscape(uint8_t *out, uint8_t *msg, uint8_t len)
{
    uint8_t numEscapes = 0;
    for (int i=0; i<len; i++)
    {
        if (msg[i] == 0x7E)
        {
            out[i+numEscapes] = 0x7D;
            out[i+numEscapes+1] = 0x5E;
            numEscapes++;
        }
        else if (msg[i] == 0x7D)
        {
            out[i+numEscapes] = 0x7D;
            out[i+numEscapes+1] = 0x5D;
            numEscapes++;
        }
        else
        {
            out[i+numEscapes] = msg[i];
        }
    }
    return numEscapes;
}

/**
 * @brief Processes a full HDLC message (exclusing sync words)
 * 
 * @returns 1 on error, 0 on success
*/
uint8_t HDLCParseMsg(uint8_t *msg, uint8_t len)
{
    rxTotalFrames++;
    if (!HDLCCheckFCS(msg, len)) return 1;
    uint8_t msg_addr = msg[0];
    uint8_t msg_ctrl = msg[1];
    uint8_t data_len = len - 4;
    lastRx = HAL_GetTick();
    // Increment valid frames counter
    rxValidFrames++;
    // Update the peer address if needed
    if (!peerAddress) {
        peerAddress = msg_addr;
        log_info("Got HDLC peer address %02X", peerAddress);
    }
    // Handle the message
    switch (msg_ctrl)
    {
        // We respond to an SABM with a UA
        case HDLC_CTRL_SABM:
            log_info("Got SABM frame");
            HDLCSendUA(peerAddress);
            break;
        // We respond to an XID by storing the data and sending our own
        case HDLC_CTRL_XID:
            log_info("Got XID frame");
            HDLCSendXID(HDLC_ADDRESS, HDLC_CTRL_XID, HDLC_SITE, 0x00);
            break;
        case HDLC_CTRL_RR:
            log_info("Got RR frame");
            if (!HDLCPeerConnected)
            {
                log_info("Connected to HDLC peer %02X", peerAddress);
                VCPWriteDebug2("Connected to HDLC peer", peerAddress);
                HDLCPeerConnected = true;
            }
            break;
        case HDLC_CTRL_UI:
            log_info("Got UI frame (len: %d)", data_len);
            // Write frame to VCP
            if (data_len) VCPWriteP25Frame(msg + 2U, data_len);
            break;
        default:
            log_warn("Unhandled HDLC control type %02X", msg_ctrl);
            break;
    }
    return 0;
}
