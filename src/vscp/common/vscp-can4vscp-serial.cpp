// vscp-can4vscp-serial.cpp
//
// CAN4VSCP serial protocol, host side. See vscp-can4vscp-serial.h and
// docs/vscp-can4vscp-serial.md.
//
// The MIT License (MIT)
//
// Copyright (C) 2000-2026 Ake Hedman and contributors, the VSCP project
// <info@vscp.org>
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.
//

#include "vscp-can4vscp-serial.h"

#include <stddef.h>
#include <string.h>

// Largest parameter block for the command/config builders
#define MAX_PARAM_SIZE 15

///////////////////////////////////////////////////////////////////////////////
// crc8_update
//
// CRC-8, polynomial x^8 + x^2 + x + 1 (0x07), computed bit by bit. Frames are
// short, and with no table there is no shared state to initialise, so any
// number of threads can build and parse frames at the same time.
//

static uint8_t
crc8_update(uint8_t crc, uint8_t c)
{
  crc ^= c;
  for (int i = 0; i < 8; i++) {
    crc = (uint8_t) ((crc & 0x80) ? ((crc << 1) ^ 0x07) : (crc << 1));
  }
  return crc;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_can4vscp_add_escaped
//

uint8_t
vscp_can4vscp_add_escaped(uint8_t *p, uint8_t c, uint8_t *pcrc)
{
  if (NULL != pcrc) {
    *pcrc = crc8_update(*pcrc, c); // An escaped DLE is only counted once
  }

  p[0] = c;
  if (DLE == c) {
    p[1] = DLE;
    return 2;
  }

  return 1;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_can4vscp_build_frame
//

uint16_t
vscp_can4vscp_build_frame(uint8_t *pbuf,
                          uint8_t type,
                          uint8_t channel,
                          uint8_t seq,
                          uint16_t sizePayload,
                          const uint8_t *pPayload,
                          uint16_t lenPayload)
{
  uint8_t crc  = 0;
  uint16_t pos = 0;

  if ((NULL == pbuf) || ((NULL == pPayload) && (0 != lenPayload))) {
    return 0;
  }

  // The returned length must be able to hold the worst case frame
  if (lenPayload > VSCP_CAN4VSCP_MAX_BUILD_PAYLOAD) {
    return 0;
  }

  // Start of frame
  pbuf[pos++] = DLE;
  pbuf[pos++] = STX;

  // Header
  pos += vscp_can4vscp_add_escaped(pbuf + pos, type, &crc);
  pos += vscp_can4vscp_add_escaped(pbuf + pos, channel, &crc);
  pos += vscp_can4vscp_add_escaped(pbuf + pos, seq, &crc);
  pos += vscp_can4vscp_add_escaped(pbuf + pos, (uint8_t) ((sizePayload >> 8) & 0xff), &crc);
  pos += vscp_can4vscp_add_escaped(pbuf + pos, (uint8_t) (sizePayload & 0xff), &crc);

  // Payload
  for (uint16_t i = 0; i < lenPayload; i++) {
    pos += vscp_can4vscp_add_escaped(pbuf + pos, pPayload[i], &crc);
  }

  // CRC
  pos += vscp_can4vscp_add_escaped(pbuf + pos, crc, NULL);

  // End of frame
  pbuf[pos++] = DLE;
  pbuf[pos++] = ETX;

  return pos;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_can4vscp_build_canal_frame
//

uint16_t
vscp_can4vscp_build_canal_frame(uint8_t *pbuf, uint8_t seq, uint32_t id, uint8_t sizeData, const uint8_t *pData)
{
  uint8_t payload[4 + VSCP_CAN4VSCP_MAX_CAN_DATA];

  if ((sizeData > VSCP_CAN4VSCP_MAX_CAN_DATA) || ((NULL == pData) && (0 != sizeData))) {
    return 0;
  }

  payload[0] = (uint8_t) ((id >> 24) & 0x1f);
  payload[1] = (uint8_t) ((id >> 16) & 0xff);
  payload[2] = (uint8_t) ((id >> 8) & 0xff);
  payload[3] = (uint8_t) (id & 0xff);
  if (sizeData) {
    memcpy(payload + 4, pData, sizeData);
  }

  return vscp_can4vscp_build_frame(pbuf,
                                   VSCP_SERIAL_DRIVER_FRAME_TYPE_CANAL,
                                   0,
                                   seq,
                                   (uint16_t) (4 + sizeData),
                                   payload,
                                   (uint16_t) (4 + sizeData));
}

///////////////////////////////////////////////////////////////////////////////
// buildCodeFrame
//
// Frame with a code byte followed by parameters (commands, configuration)
//

static uint16_t
buildCodeFrame(uint8_t *pbuf, uint8_t type, uint8_t seq, uint8_t code, const uint8_t *pParam, uint8_t sizeParam)
{
  uint8_t payload[1 + MAX_PARAM_SIZE];

  if ((sizeParam > MAX_PARAM_SIZE) || ((NULL == pParam) && (0 != sizeParam))) {
    return 0;
  }

  payload[0] = code;
  if (sizeParam) {
    memcpy(payload + 1, pParam, sizeParam);
  }

  return vscp_can4vscp_build_frame(pbuf, type, 0, seq, (uint16_t) (1 + sizeParam), payload, (uint16_t) (1 + sizeParam));
}

///////////////////////////////////////////////////////////////////////////////
// vscp_can4vscp_build_command
//

uint16_t
vscp_can4vscp_build_command(uint8_t *pbuf, uint8_t seq, uint8_t command, const uint8_t *pParam, uint8_t sizeParam)
{
  return buildCodeFrame(pbuf, VSCP_SERIAL_DRIVER_FRAME_TYPE_COMMAND, seq, command, pParam, sizeParam);
}

///////////////////////////////////////////////////////////////////////////////
// vscp_can4vscp_build_filter_command
//

uint16_t
vscp_can4vscp_build_filter_command(uint8_t *pbuf,
                                   uint8_t seq,
                                   uint8_t command,
                                   uint8_t index,
                                   uint32_t value,
                                   int bPersistent)
{
  uint8_t param[VSCP_CAN4VSCP_FILTER_COMMAND_SIZE - 1];

  if ((VSCP_CAN4VSCP_COMMAND_SET_FILTER != command) && (VSCP_CAN4VSCP_COMMAND_SET_MASK != command)) {
    return 0;
  }

  param[0] = index;
  param[1] = (uint8_t) ((value >> 24) & 0xff);
  param[2] = (uint8_t) ((value >> 16) & 0xff);
  param[3] = (uint8_t) ((value >> 8) & 0xff);
  param[4] = (uint8_t) (value & 0xff);
  param[5] = bPersistent ? 1 : 0;

  return vscp_can4vscp_build_command(pbuf, seq, command, param, sizeof(param));
}

///////////////////////////////////////////////////////////////////////////////
// vscp_can4vscp_build_config
//

uint16_t
vscp_can4vscp_build_config(uint8_t *pbuf, uint8_t seq, uint8_t code, const uint8_t *pParam, uint8_t sizeParam)
{
  return buildCodeFrame(pbuf, VSCP_SERIAL_DRIVER_FRAME_TYPE_CONFIGURE, seq, code, pParam, sizeParam);
}

///////////////////////////////////////////////////////////////////////////////
// vscp_can4vscp_build_caps_request
//

uint16_t
vscp_can4vscp_build_caps_request(uint8_t *pbuf, uint8_t seq, uint8_t maxVscpFrames, uint8_t maxCanalFrames)
{
  const uint8_t payload[2] = { maxVscpFrames, maxCanalFrames };
  return vscp_can4vscp_build_frame(pbuf, VSCP_SERIAL_DRIVER_FRAME_TYPE_CAPS_REQUEST, 0, seq, 2, payload, 2);
}

///////////////////////////////////////////////////////////////////////////////
// vscp_can4vscp_build_empty_frame
//

uint16_t
vscp_can4vscp_build_empty_frame(uint8_t *pbuf, uint8_t type, uint8_t seq)
{
  return vscp_can4vscp_build_frame(pbuf, type, 0, seq, 0, NULL, 0);
}

///////////////////////////////////////////////////////////////////////////////
// vscp_can4vscp_decoder_init
//

void
vscp_can4vscp_decoder_init(vscp_can4vscp_decoder_t *pdec, uint8_t *pbuf, uint16_t size)
{
  if (NULL == pdec) {
    return;
  }

  memset(pdec, 0, sizeof(vscp_can4vscp_decoder_t));
  pdec->buf   = pbuf;
  pdec->size  = (NULL == pbuf) ? 0 : size;
  pdec->state = VSCP_CAN4VSCP_DECODER_WAIT_FOR_START;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_can4vscp_decoder_reset
//

void
vscp_can4vscp_decoder_reset(vscp_can4vscp_decoder_t *pdec)
{
  if (NULL == pdec) {
    return;
  }

  pdec->len   = 0;
  pdec->bDLE  = 0;
  pdec->state = VSCP_CAN4VSCP_DECODER_WAIT_FOR_START;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_can4vscp_decoder_feed
//

int
vscp_can4vscp_decoder_feed(vscp_can4vscp_decoder_t *pdec, uint8_t c)
{
  if (NULL == pdec) {
    return VSCP_CAN4VSCP_DECODER_MORE;
  }

  if (VSCP_CAN4VSCP_DECODER_WAIT_FOR_START == pdec->state) {

    if (pdec->bDLE && (STX == c)) {
      pdec->bDLE  = 0;
      pdec->len   = 0;
      pdec->state = VSCP_CAN4VSCP_DECODER_IN_FRAME;
    }
    else {
      // A DLE may start a frame, anything else is noise
      pdec->bDLE = (DLE == c);
    }

    return VSCP_CAN4VSCP_DECODER_MORE;
  }

  // In a frame

  if (!pdec->bDLE) {

    if (DLE == c) {
      pdec->bDLE = 1;
      return VSCP_CAN4VSCP_DECODER_MORE;
    }
  }
  else {

    pdec->bDLE = 0;

    if (ETX == c) {
      // Frame complete. The frame stays in the buffer until the next byte.
      pdec->state = VSCP_CAN4VSCP_DECODER_WAIT_FOR_START;
      pdec->cntFrames++;
      return VSCP_CAN4VSCP_DECODER_FRAME;
    }

    if (STX == c) {
      // A new frame starts before the old one ended. Drop the old one.
      pdec->len = 0;
      pdec->cntFramingErrors++;
      return VSCP_CAN4VSCP_DECODER_MORE;
    }

    if (DLE != c) {
      // Not a valid escape sequence
      vscp_can4vscp_decoder_reset(pdec);
      pdec->cntFramingErrors++;
      return VSCP_CAN4VSCP_DECODER_FRAMING;
    }

    // DLE DLE is a data byte 0x10
  }

  // Data byte
  if (pdec->len >= pdec->size) {
    vscp_can4vscp_decoder_reset(pdec);
    pdec->cntOverflows++;
    return VSCP_CAN4VSCP_DECODER_OVERFLOW;
  }

  pdec->buf[pdec->len++] = c;
  return VSCP_CAN4VSCP_DECODER_MORE;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_can4vscp_check_crc
//

int
vscp_can4vscp_check_crc(const uint8_t *pbuf, uint16_t len)
{
  uint8_t crc = 0;

  if ((NULL == pbuf) || (0 == len)) {
    return 0;
  }

  for (uint16_t i = 0; i < (uint16_t) (len - 1); i++) {
    crc = crc8_update(crc, pbuf[i]);
  }

  return (crc == pbuf[len - 1]);
}

///////////////////////////////////////////////////////////////////////////////
// vscp_can4vscp_parse_frame
//

int
vscp_can4vscp_parse_frame(const uint8_t *pbuf, uint16_t len, vscp_can4vscp_frame_t *pframe)
{
  if ((NULL == pbuf) || (NULL == pframe)) {
    return VSCP_CAN4VSCP_ERROR_PARAMETER;
  }

  if (len < VSCP_CAN4VSCP_MIN_FRAME_SIZE) {
    return VSCP_CAN4VSCP_ERROR_SIZE;
  }

  if (!vscp_can4vscp_check_crc(pbuf, len)) {
    return VSCP_CAN4VSCP_ERROR_CRC;
  }

  const uint16_t available = (uint16_t) (len - VSCP_CAN4VSCP_MIN_FRAME_SIZE);

  pframe->type        = pbuf[VSCP_SERIAL_DRIVER_POS_FRAME_TYPE];
  pframe->channel     = pbuf[VSCP_SERIAL_DRIVER_POS_FRAME_CHANNEL];
  pframe->seq         = pbuf[VSCP_SERIAL_DRIVER_POS_FRAME_SEQUENCY];
  pframe->sizePayload = (uint16_t) (((uint16_t) pbuf[VSCP_SERIAL_DRIVER_POS_FRAME_SIZE_PAYLOAD_MSB] << 8) |
                                    pbuf[VSCP_SERIAL_DRIVER_POS_FRAME_SIZE_PAYLOAD_LSB]);
  pframe->payload     = pbuf + VSCP_SERIAL_DRIVER_POS_FRAME_PAYLOAD;
  pframe->lenPayload  = (pframe->sizePayload < available) ? pframe->sizePayload : available;

  return VSCP_CAN4VSCP_OK;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_can4vscp_get_canal_msg
//

int
vscp_can4vscp_get_canal_msg(const vscp_can4vscp_frame_t *pframe, uint16_t *ppos, vscp_can4vscp_canal_msg_t *pmsg)
{
  int bTimestamp;

  if ((NULL == pframe) || (NULL == ppos) || (NULL == pmsg)) {
    return VSCP_CAN4VSCP_ERROR_PARAMETER;
  }

  switch (pframe->type) {
    case VSCP_SERIAL_DRIVER_FRAME_TYPE_CANAL:
    case VSCP_SERIAL_DRIVER_FRAME_TYPE_MULTI_FRAME_CANAL:
      bTimestamp = 0;
      break;
    case VSCP_SERIAL_DRIVER_FRAME_TYPE_CANAL_TIMESTAMP:
    case VSCP_SERIAL_DRIVER_FRAME_TYPE_MULTI_FRAME_CANAL_TIMESTAMP:
      bTimestamp = 1;
      break;
    default:
      return VSCP_CAN4VSCP_ERROR_TYPE;
  }

  if (*ppos >= pframe->lenPayload) {
    return 0; // End of payload
  }

  const uint8_t *p      = pframe->payload + *ppos;
  const uint16_t remain = (uint16_t) (pframe->lenPayload - *ppos);
  const uint16_t posDlc = bTimestamp ? 8 : 4;

  // The header up to and including dlc must be there
  if (remain <= posDlc) {
    *ppos = pframe->lenPayload;
    return VSCP_CAN4VSCP_ERROR_FORMAT;
  }

  const uint8_t dlc = p[posDlc];
  if ((dlc > VSCP_CAN4VSCP_MAX_CAN_DATA) || ((uint16_t) (posDlc + 1 + dlc) > remain)) {
    *ppos = pframe->lenPayload;
    return VSCP_CAN4VSCP_ERROR_FORMAT;
  }

  memset(pmsg, 0, sizeof(vscp_can4vscp_canal_msg_t));
  pmsg->flags = VSCP_CAN4VSCP_FLAG_EXTENDED;
  pmsg->id    = (((uint32_t) p[0] << 24) & 0x1f000000) | ((uint32_t) p[1] << 16) | ((uint32_t) p[2] << 8) | p[3];
  if (bTimestamp) {
    pmsg->timestamp = ((uint32_t) p[4] << 24) | ((uint32_t) p[5] << 16) | ((uint32_t) p[6] << 8) | p[7];
  }
  pmsg->sizeData = dlc;
  if (dlc) {
    memcpy(pmsg->data, p + posDlc + 1, dlc);
  }

  *ppos = (uint16_t) (*ppos + posDlc + 1 + dlc);
  return 1;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_can4vscp_parse_command_reply
//

int
vscp_can4vscp_parse_command_reply(const vscp_can4vscp_frame_t *pframe, uint8_t *pReplyCode, uint8_t *pCommand)
{
  if (NULL == pframe) {
    return VSCP_CAN4VSCP_ERROR_PARAMETER;
  }

  if (VSCP_SERIAL_DRIVER_FRAME_TYPE_COMMAND_REPLY != pframe->type) {
    return VSCP_CAN4VSCP_ERROR_TYPE;
  }

  if (pframe->lenPayload < 2) {
    return VSCP_CAN4VSCP_ERROR_SIZE;
  }

  if (NULL != pReplyCode) {
    *pReplyCode = pframe->payload[0];
  }
  if (NULL != pCommand) {
    *pCommand = pframe->payload[1];
  }

  return VSCP_CAN4VSCP_OK;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_can4vscp_parse_caps
//

int
vscp_can4vscp_parse_caps(const vscp_can4vscp_frame_t *pframe, vscp_can4vscp_caps_t *pcaps)
{
  if ((NULL == pframe) || (NULL == pcaps)) {
    return VSCP_CAN4VSCP_ERROR_PARAMETER;
  }

  if (VSCP_SERIAL_DRIVER_FRAME_TYPE_CAPS_RESPONSE != pframe->type) {
    return VSCP_CAN4VSCP_ERROR_TYPE;
  }

  if (pframe->lenPayload >= VSCP_SERIAL_DRIVER_CAPS_SIZE) {
    pcaps->maxVscpFrames  = (uint16_t) (((uint16_t) pframe->payload[0] << 8) | pframe->payload[1]);
    pcaps->maxCanalFrames = (uint16_t) (((uint16_t) pframe->payload[2] << 8) | pframe->payload[3]);
  }
  else if (2 == pframe->lenPayload) {
    pcaps->maxVscpFrames  = pframe->payload[0];
    pcaps->maxCanalFrames = pframe->payload[1];
  }
  else {
    return VSCP_CAN4VSCP_ERROR_SIZE;
  }

  // Zero is not allowed, one frame can always be sent
  if (0 == pcaps->maxVscpFrames) {
    pcaps->maxVscpFrames = 1;
  }
  if (0 == pcaps->maxCanalFrames) {
    pcaps->maxCanalFrames = 1;
  }

  return VSCP_CAN4VSCP_OK;
}

///////////////////////////////////////////////////////////////////////////////
// Baud rate table, indexed by code
//

static const uint32_t baudrateTable[VSCP_CAN4VSCP_BAUDRATE_MAX] = {
  115200, // VSCP_CAN4VSCP_BAUDRATE_115200
  128000, // VSCP_CAN4VSCP_BAUDRATE_128000
  230400, // VSCP_CAN4VSCP_BAUDRATE_230400
  256000, // VSCP_CAN4VSCP_BAUDRATE_256000
  460800, // VSCP_CAN4VSCP_BAUDRATE_460800
  500000, // VSCP_CAN4VSCP_BAUDRATE_500000
  625000, // VSCP_CAN4VSCP_BAUDRATE_625000
  921600, // VSCP_CAN4VSCP_BAUDRATE_921600
  1000000, // VSCP_CAN4VSCP_BAUDRATE_1000000
  9600,   // VSCP_CAN4VSCP_BAUDRATE_9600
  19200,  // VSCP_CAN4VSCP_BAUDRATE_19200
  38400,  // VSCP_CAN4VSCP_BAUDRATE_38400
  57600,  // VSCP_CAN4VSCP_BAUDRATE_57600
};

///////////////////////////////////////////////////////////////////////////////
// vscp_can4vscp_baudrate_from_code
//

uint32_t
vscp_can4vscp_baudrate_from_code(uint8_t code)
{
  return (code < VSCP_CAN4VSCP_BAUDRATE_MAX) ? baudrateTable[code] : 0;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_can4vscp_code_from_baudrate
//

int
vscp_can4vscp_code_from_baudrate(uint32_t baudrate)
{
  for (int code = 0; code < VSCP_CAN4VSCP_BAUDRATE_MAX; code++) {
    if (baudrateTable[code] == baudrate) {
      return code;
    }
  }

  return -1;
}

///////////////////////////////////////////////////////////////////////////////
// vscp_can4vscp_frame_type_name
//

const char *
vscp_can4vscp_frame_type_name(uint8_t type)
{
  switch (type) {
    case VSCP_SERIAL_DRIVER_FRAME_TYPE_NOOP:
      return "NOOP";
    case VSCP_SERIAL_DRIVER_FRAME_TYPE_VSCP_EVENT:
      return "VSCP_EVENT";
    case VSCP_SERIAL_DRIVER_FRAME_TYPE_CANAL:
      return "CANAL";
    case VSCP_SERIAL_DRIVER_FRAME_TYPE_CONFIGURE:
      return "CONFIGURE";
    case VSCP_SERIAL_DRIVER_FRAME_TYPE_POLL:
      return "POLL";
    case VSCP_SERIAL_DRIVER_FRAME_TYPE_NO_EVENT:
      return "NO_EVENT";
    case VSCP_SERIAL_DRIVER_FRAME_TYPE_MULTI_FRAME_CANAL:
      return "MULTI_FRAME_CANAL";
    case VSCP_SERIAL_DRIVER_FRAME_TYPE_MULTI_FRAME_VSCP:
      return "MULTI_FRAME_VSCP";
    case VSCP_SERIAL_DRIVER_FRAME_TYPE_CAPS_REQUEST:
      return "CAPS_REQUEST";
    case VSCP_SERIAL_DRIVER_FRAME_TYPE_CAPS_RESPONSE:
      return "CAPS_RESPONSE";
    case VSCP_SERIAL_DRIVER_FRAME_TYPE_VSCP_EVENT_TIMESTAMP:
      return "VSCP_EVENT_TIMESTAMP";
    case VSCP_SERIAL_DRIVER_FRAME_TYPE_CANAL_TIMESTAMP:
      return "CANAL_TIMESTAMP";
    case VSCP_SERIAL_DRIVER_FRAME_TYPE_MULTI_FRAME_CANAL_TIMESTAMP:
      return "MULTI_FRAME_CANAL_TIMESTAMP";
    case VSCP_SERIAL_DRIVER_FRAME_TYPE_MULTI_FRAME_VSCP_TIMESTAMP:
      return "MULTI_FRAME_VSCP_TIMESTAMP";
    case VSCP_SERIAL_DRIVER_FRAME_TYPE_SENT_ACK:
      return "SENT_ACK";
    case VSCP_SERIAL_DRIVER_FRAME_TYPE_SENT_NACK:
      return "SENT_NACK";
    case VSCP_SERIAL_DRIVER_FRAME_TYPE_ACK:
      return "ACK";
    case VSCP_SERIAL_DRIVER_FRAME_TYPE_NACK:
      return "NACK";
    case VSCP_SERIAL_DRIVER_FRAME_TYPE_ERROR:
      return "ERROR";
    case VSCP_SERIAL_DRIVER_FRAME_TYPE_COMMAND_REPLY:
      return "COMMAND_REPLY";
    case VSCP_SERIAL_DRIVER_FRAME_TYPE_COMMAND:
      return "COMMAND";
    default:
      return "UNKNOWN";
  }
}
