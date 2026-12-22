/**
  ******************************************************************************
  * @file           : vcp.c
  * @brief          : Asynchronous VCP serial handling
  ******************************************************************************
  */

// self-referential include
#include "vcp.h"
#include "health.h"

#include "leds.h"
#include "stdio.h"
#include "log.h"
#include "fifo.h"
#include "util.h"
#include "config.h"
#include "string.h"
#include "hdlc.h"
#include "main.h"

#ifdef DVM_V24_V1
#include "usbd_cdc_if.h"
#else
#include "usart.h"
#include "stdlib.h"
#endif

// Indicates if the host has opened the port
extern bool USB_VCP_DTR;

static uint32_t vcpRxLastByte;
static uint8_t vcpRxMsg[VCP_MAX_MSG_LENGTH_BYTES];
static uint16_t vcpRxMsgLength, vcpRxMsgPosition;
static uint32_t seenErrors, seenOverflow;

// VCP RX Fifo
uint8_t vcpRxBuf[VCP_RX_BUF_LEN];
FIFO_t vcpRxFifo = {
    .buffer = vcpRxBuf,
    .head = 0,
    .tail = 0,
    .maxlen = VCP_RX_BUF_LEN
};

// Buffer for tx message
uint8_t txBuffer[VCP_MAX_MSG_LENGTH_BYTES];
// TX message position/length
volatile uint16_t txPos = 0U;

// VCP RX FIFO
uint8_t vcpTxBuf[VCP_TX_BUF_LEN];
FIFO_t vcpTxFifo = {
    .buffer = vcpTxBuf,
    .head = 0,
    .tail = 0,
    .maxlen = VCP_TX_BUF_LEN
};

// Vars for V2 serial implementation
#ifndef DVM_V24_V1

volatile bool usartTx = false;

uint8_t usartRxBuffer = 0;
#endif

static void vcpRxReset()
{
    vcpRxMsgLength = 0U;
    vcpRxMsgPosition = 0U;
}

#ifdef DVM_V24_V1

/**
 * @brief Called by the CDC_Receive_FS interrupt callback and fills the FIFO with the received bytes
*/
void VCPRxITCallback(uint8_t* buf, uint32_t len)
{
    uint32_t start = HAL_GetTick();
    for (uint32_t i = 0; i < len; i++)
    {
        if (FifoPush(&vcpRxFifo, buf[i]))
        {
            log_error("VCP RX FIFO full! Clearing buffer");
            // Clear
            health.uartFull++;
        }
    }
    if (HAL_GetTick() - start > FUNC_TIMER_WARN)
    {
        log_warn("VCPRxITCallback took %u ms!", HAL_GetTick() - start);
    }
    #ifdef TRACE_VCP_RX
    log_debug("Added %u bytes to VCP RX FIFO", len);
    #endif
}

/**
 * @brief Toggles the 1.5k resistor on D+ to renumerate the USB device
*/
void VCPEnumerate()
{
    USB_ENUM(0);
    HAL_Delay(50);
    USB_ENUM(1);
}

#else

/**
 * @brief Interrupt handler for USART1 RX
 * 
 * @param huart uart to handle (should be usart1)
 */
void HAL_UART_RxCpltCallback(UART_HandleTypeDef *huart)
{
    if (huart != &huart1) return;
    if (FifoPush(&vcpRxFifo, usartRxBuffer)) health.uartFull++;
    if (HAL_UART_Receive_IT(huart, &usartRxBuffer, 1) != HAL_OK)
        health.uartErrors++;
}

void HAL_UART_ErrorCallback(UART_HandleTypeDef *huart)
{
    if (huart == &huart1) health.uartErrors++;
}

void VCPTxComplete(void)
{
    txPos = 0;
    LED_USB_TX(0);
    usartTx = false;
}

#endif

static void dispatch(unsigned offset)
{
    // Process command
    switch (vcpRxMsg[offset])
    {
        // Send P25 data as a UI frame
        case CMD_P25_DATA:
        {
            if (vcpRxMsgLength < offset + 3U) { health.parserErrors++; break; }
            #ifdef DEBUG_VCP_RX
            log_debug("Sending UI frame of length %d via HDLC", vcpRxMsgLength - offset - 2U);
            #endif
            #ifdef TRACE_VCP
            uint8_t hexStrBuf[VCP_MAX_MSG_LENGTH_BYTES * 4U];
            HexArrayToStr((char*)hexStrBuf, &vcpRxMsg[offset + 2U], vcpRxMsgLength - offset - 2U);
            log_trace("P25 Frame: %s", hexStrBuf);
            #endif
            // Send the UI, ignoring the first 0x00 byte
            HDLCSendUI(vcpRxMsg + offset + 2, vcpRxMsgLength - offset - 2);
        }
        break;
        // Reply to version request
        case CMD_GET_VERSION:
            sendVersion();
        break;
        // Reply to status request
        case CMD_GET_STATUS:
            sendStatus();
        break;
        // Ignore config set command
        case CMD_SET_CONFIG:
            #ifdef DEBUG_VCP_RX
            log_debug("Ignoring CMD_SET_CONFIG, no config to set");
            #endif
            VCPWriteAck(CMD_SET_CONFIG);
        break;
        // Ignore mode set command
        case CMD_SET_MODE:
            #ifdef DEBUG_VCP_RX
            log_debug("Ignoring CMD_SET_MODE, always in P25 mode");
            #endif
        break;
        // Ignore RF params config
        case CMD_SET_RFPARAMS:
            #ifdef DEBUG_VCP_RX
            log_debug("Ignoring CMD_SET_RFPARAMS, no RF params to set");
            #endif
            VCPWriteAck(CMD_SET_RFPARAMS);
        break;
        case CMD_P25_CLEAR:
            #ifdef DEBUG_VCP_RX
            log_debug("Ignoring CMD_P25_CLEAR, not implemented yet");
            #endif
            // TODO: this
            //log_info("Clearing and resetting synchronous serial");
            //SyncReset();
        break;
        case CMD_CAL_DATA:
            #ifdef DEBUG_VCP_RX
            log_debug("Ignoring CMD_CAL_DATA and sending ACK");
            #endif
            VCPWriteAck(CMD_CAL_DATA);
        break;

        // Flash read/write is only supported on DVM-V24-V2
        #ifndef DVM_V24_V1
        // Flash Read
        case CMD_FLASH_READ:
            #ifdef DEBUG_VCP_RX
            log_debug("Reading flash to serial port");
            #endif
            flashRead();
        break;
        // Flash Write
        case CMD_FLASH_WRITE:
        {
            #ifdef DEBUG_VCP_RX
            log_debug("Writing data to flash from serial port");
            #endif
            if (vcpRxMsgLength <= offset + 1U) { health.parserErrors++; break; }
            uint8_t err = flashWrite(vcpRxMsg + offset + 1U, vcpRxMsgLength - offset - 1U);
            if (err == RSN_OK)
            {
                VCPWriteAck(CMD_FLASH_WRITE);
            }
            else
            {
                log_error("Invalid flash data write: %u", err);
                VCPWriteNak(CMD_FLASH_WRITE, err);
            }
        }
        break;
        #endif
        // Reset MCU
        case CMD_RESET_MCU:
            if (vcpRxMsgLength == offset + 1U) ResetMCU();
        break;
        // Default handler
        default:
            log_warn("VCP RX: Unhandled DVM command %02X", vcpRxMsg[offset]);
            VCPWriteNak(vcpRxMsg[offset], RSN_INVALID_REQUEST);
        break;
    }

}

// Validate the length as soon as its final byte arrives. A partial or invalid
// header never reaches the dispatcher, even when followed by a valid frame.
static bool acceptByte(uint8_t c)
{
    if (!vcpRxMsgPosition && c != DVM_SHORT_FRAME_START && c != DVM_LONG_FRAME_START)
        return false;
    if (vcpRxMsgPosition >= sizeof vcpRxMsg) {
        health.parserErrors++;
        vcpRxReset();
        return false;
    }
    vcpRxMsg[vcpRxMsgPosition++] = c;
    unsigned offset = vcpRxMsg[0] == DVM_SHORT_FRAME_START ? 2 : 3;
    if (vcpRxMsgPosition == offset) {
        vcpRxMsgLength = offset == 2 ? vcpRxMsg[1] : (vcpRxMsg[1] << 8) | vcpRxMsg[2];
        if (vcpRxMsgLength <= offset || vcpRxMsgLength > sizeof vcpRxMsg) {
            health.parserErrors++;
            vcpRxReset();
        }
    } else if (vcpRxMsgPosition == vcpRxMsgLength) {
        dispatch(offset);
        vcpRxReset();
        return true;
    }
    return false;
}

void VCPRxCallback(void)
{
#ifndef DVM_V24_V1
    if (huart1.RxState == HAL_UART_STATE_READY &&
        HAL_UART_Receive_IT(&huart1, &usartRxBuffer, 1) != HAL_OK)
        health.uartErrors++;
#endif
    if (seenErrors != health.uartErrors || seenOverflow != health.uartFull) {
        seenErrors = health.uartErrors;
        seenOverflow = health.uartFull;
        vcpRxReset();
        FifoClear(&vcpRxFifo);
        VCPWriteDebug1("UART receive interrupted");
    }
    if (vcpRxMsgPosition && HAL_GetTick() - vcpRxLastByte > VCP_RX_TIMEOUT) {
        health.partialTimeout++;
        vcpRxReset();
        VCPWriteDebug1("Timed out waiting for full VCP message, resetting");
    }
    // Limit work so malformed traffic cannot starve the watchdog or HDLC.
    for (unsigned budget = 0; budget < sizeof vcpRxMsg; ++budget) {
        uint8_t c;
        if (FifoPop(&vcpRxFifo, &c)) break;
        vcpRxLastByte = HAL_GetTick();
        if (acceptByte(c)) break;
    }
}

/**
 * @brief VCP TX callback for handling outgoing messages to the host
 */
void VCPTxCallback()
{  
    #ifdef DVM_V24_V1
    // On V1, since we use USB, we don't have a CPLT callback and clear these here
    if (txPos > 0)
    {
        memset(txBuffer, 0x00U, VCP_MAX_MSG_LENGTH_BYTES);
        txPos = 0;
    }
    #else
    // On V2, everything is cleared by the complete callback so we just check if we're currently transmitting
    if (usartTx)
    {
        return;
    }

    #endif

    // Write any bytes in the VCP TX queue
    while (txPos < sizeof txBuffer && !FifoPop(&vcpTxFifo, &txBuffer[txPos]))
        txPos++;

    // Return if we didn't get any bytes
    if (txPos == 0)
    {
        return;
    }

    #ifdef DVM_V24_V1
    
    // Directly write to the VCP
    bool sent = false;
    uint8_t attempts = USB_TX_RETRIES;
    while (attempts > 0)
    {
        // Break if USB port is closed
        if (!USB_VCP_DTR)
        {
            log_error("USB VCP disconnected, dropping message");
            return;
        }
        // Try to send
        LED_USB(1);
        // We have to disable the USB interrupts when using CDC_Transmit_FS, apparently
        HAL_NVIC_DisableIRQ(USB_LP_CAN1_RX0_IRQn);
        uint8_t rtn = CDC_Transmit_FS(txBuffer, txPos);
        HAL_NVIC_EnableIRQ(USB_LP_CAN1_RX0_IRQn);
        attempts--;
        LED_USB(0);
        // Check for success
        if (rtn == USBD_OK)
        {
            sent = true;
            break;
        }
        else
        {
            log_warn("USB TX returned %d, retrying %d/%d", rtn, attempts, USB_TX_RETRIES);
        }
    }
    if (!sent)
    {
        log_error("Failed to write to USB port");
    }
    #else

    // Turn LED on (turned off by TX cplt callback)
    LED_USB_TX(1);

    // Set flag
    usartTx = true;

    // Retain staged bytes for retry if the HAL could not start the transfer.
    if (HAL_UART_Transmit_IT(&huart1, txBuffer, txPos) != HAL_OK) {
        usartTx = false;
        LED_USB_TX(0);
    }
    #endif
}

/**
 * @brief write characters to the VCP
 * 
 * @param *data data to write
 * @param len length of data to write
 * 
 * @return true on success, false on failure
*/
bool VCPWrite(uint8_t *data, uint16_t len)
{    
    // Return false if the port isn't open
    #ifdef DVM_V24_V1
    if (!USB_VCP_DTR)
    {
        log_warn("USB VCP not open, dropping message");
        return false;
    }
    #endif

    if (FifoWrite(&vcpTxFifo, data, len)) {
        health.hostFull++;
        return false;
    }
    return true;
}

/**
 * @brief Acknowledge a command
 * 
 * @param cmd command to ack
*/
bool VCPWriteAck(uint8_t cmd)
{
    uint8_t buffer[4U];

    buffer[0U] = DVM_SHORT_FRAME_START;
    buffer[1U] = 4U;
    buffer[2U] = CMD_ACK;
    buffer[3U] = cmd;

    return VCPWrite(buffer, 4U);
}

/**
 * @brief Send a NACK back
 * 
 * @param cmd 
 * @param err 
 * @return true 
 * @return false 
 */
bool VCPWriteNak(uint8_t cmd, uint8_t err)
{
    uint8_t buffer[5U];

    buffer[0U] = DVM_SHORT_FRAME_START;
    buffer[1U] = 5U;
    buffer[2U] = CMD_NAK;
    buffer[3U] = cmd;
    buffer[4U] = err;

    return VCPWrite(buffer, 5U);
}

/**
 * @brief Write a P25 frame to the USB port, using the DVMHost modem format
 * 
 * @param *data data array to write
 * @param len length of data array
 * 
 * @return true on success, false on error (buffer full, etc)
*/
bool VCPWriteP25Frame(const uint8_t *data, uint16_t len)
{
    if (len > VCP_MAX_MSG_LENGTH_BYTES - 4U) return false;
    // Start byte, length byte, cmd byte, and a 0x00 pad to maintain dvm compliance
    uint8_t buffer[VCP_MAX_MSG_LENGTH_BYTES];
    buffer[0] = DVM_SHORT_FRAME_START;
    buffer[1] = (uint8_t)len + 4;
    buffer[2] = CMD_P25_DATA;
    buffer[3] = 0x00;

    memcpy(buffer + 4, data, len);

    #ifdef DEBUG_VCP_TX
    log_debug("Writing P25 frame of length %d to VCP", len);
    #endif
    #ifdef TRACE_VCP
    uint8_t hexStrBuf[VCP_MAX_MSG_LENGTH_BYTES * 4];
    printHexArray((char*)hexStrBuf, buffer, len+3);
    log_trace("Sending %s", hexStrBuf);
    #endif

    return VCPWrite(buffer, len+4);
}

/**
 * @brief Send the V24 board version and UID over the VCP
 * 
 * Stolen from the DVM modem firmware
*/
void sendVersion()
{
    uint8_t reply[200U];

    reply[0U] = DVM_SHORT_FRAME_START;
    reply[1U] = 0U;
    reply[2U] = CMD_GET_VERSION;
    reply[3U] = 0x04U;      // protocol version
    reply[4U] = 0x02U;      // CPU type (STM32)

    // 16-byte UDID
    memset(reply + 5U, 0x00U, 16U);
    getUid(reply + 5U);

    // HW description
    uint8_t count = 21;
    for (uint8_t i = 0U; i < (uint8_t)sizeof(HARDWARE_STRING); i++, count++)
        reply[count] = HARDWARE_STRING[i];

    // Total length
    reply[1U] = count;

    VCPWrite(reply, count);

    #ifdef DEBUG_VCP_TX
    log_info("Sent DVM version information");
    #endif
}

/**
 * @brief Send the current status of the V24 board
*/
void sendStatus()
{
    uint8_t reply[15U];
    memset(reply, 0x00U, 15U);

    // Frame start stuff
    reply[0U] = DVM_SHORT_FRAME_START;
    reply[1U] = 12U;
    reply[2U] = CMD_GET_STATUS;

    // Mode (always P25 mode)
    reply[3U] = 0x08U;

    // Report if V24 peer is connected or not
    if (HDLCPeerConnected)
    {
        reply[3U] |= 0x40U;
    }

    // Report P25 mode always
    reply[4U] = STATE_P25;

    // Calculate free space in the VCP RX FIFO
    #ifdef STATUS_SPACE_BLOCKS
    // Flag if we're reporting in 16-byte blocks
    reply[3U] |= 0x80U;
    uint8_t framesFree = FifoFree(&vcpRxFifo) / 16U;
    #else
    uint8_t framesFree = FifoFree(&vcpRxFifo) / P25_V24_LDU_FRAME_LENGTH_BYTES;
    #endif
    
    // Report free space in the VCP buffer (since that's the main one we care about)
    //reply[10U] = SyncGetTxFree();
    reply[10U] = framesFree;

    VCPWrite(reply, reply[1]);

    /*#ifdef TRACE_VCP
    log_trace("Sent DVM status information");
    #endif*/
}

#ifndef DVM_V24_V1

/**
 * @brief Read out the STM32 config flash page and send to the serial port
 * 
 * @return uint8_t 
 */
void flashRead()
{
    uint8_t reply[249U];
    reply[0U] = DVM_SHORT_FRAME_START;
    reply[1U] = 249U;
    reply[2U] = CMD_FLASH_READ;

    memcpy(reply + 3U, (void*)STM32_CNF_PAGE, 246U);

    VCPWrite(reply, 249U);
}

/**
 * @brief Write to STM32 config flash page
 * 
 * @param data data to write
 * @param length length of data to write
 * @return uint8_t return reason
 */
uint8_t flashWrite(const uint8_t* data, uint8_t length)
{
    if (length > 249U)
    {
        log_error("Flash write too big! %u > %u", length, 249U);
        return RSN_FLASH_WRITE_TOO_BIG;
    }

    // Unlock flash
    HAL_FLASH_Unlock();

    // Erase
    static FLASH_EraseInitTypeDef EraseInitStruct;
    uint32_t sectorError;
    EraseInitStruct.TypeErase   = FLASH_TYPEERASE_PAGES;
    EraseInitStruct.PageAddress = STM32_CNF_PAGE_ADDR;
    EraseInitStruct.NbPages     = 1;
    HAL_StatusTypeDef status;
    status = HAL_FLASHEx_Erase(&EraseInitStruct, &sectorError);
    if (status != HAL_OK)
    {
        HAL_FLASH_Lock();
        log_error("HAL_FLASHEx_Erase failed with code %u", status);
        return RSN_FAILED_ERASE_FLASH;
    }

    // Compile bytes into words
    uint32_t address = STM32_CNF_PAGE_ADDR;
    uint8_t i = 0;
    while (i < length)
    {
        uint32_t word = UINT32_MAX;
        unsigned remaining = length - i;
        memcpy(&word, data + i, remaining < sizeof word ? remaining : sizeof word);

        status = HAL_FLASH_Program(FLASH_TYPEPROGRAM_WORD, address, word);
        if (status != HAL_OK)
        {
            HAL_FLASH_Lock();
            log_error("HAL_FLASH_Program failed to write address %08X with code %u", address, status);
            return RSN_FAILED_WRITE_FLASH;
        }
        else
        {
            address += 4;
            i += 4;
        }
    }
    HAL_FLASH_Lock();
    return RSN_OK;
}

#endif

// Main-loop only. No heap allocation or formatting in interrupt handlers.
static bool debugMessage(const char *text, const int16_t *values, unsigned count)
{
    uint8_t msg[VCP_MAX_MSG_LENGTH_BYTES];
    size_t len = strlen(text);
    if (!len || len + 3 + count * 2 > sizeof msg) return false;
    msg[0] = DVM_SHORT_FRAME_START;
    msg[1] = len + 3 + count * 2;
    msg[2] = CMD_DEBUG1 + count;
    memcpy(msg + 3, text, len);
    for (unsigned i = 0; i < count; ++i) {
        msg[3 + len + i * 2] = (uint16_t)values[i] >> 8;
        msg[4 + len + i * 2] = values[i];
    }
    return VCPWrite(msg, msg[1]);
}

bool VCPWriteDebug1(const char *text) { return debugMessage(text, NULL, 0); }
bool VCPWriteDebug2(const char *text, int16_t a)
{
    return debugMessage(text, &a, 1);
}
bool VCPWriteDebug3(const char *text, int16_t a, int16_t b)
{
    return debugMessage(text, (int16_t[]){a,b}, 2);
}
bool VCPWriteDebug4(const char *text, int16_t a, int16_t b, int16_t c)
{
    return debugMessage(text, (int16_t[]){a,b,c}, 3);
}
