// vscp-can4vscp-serial.h
//
// CAN4VSCP serial protocol, host side.
//
// The CAN4VSCP serial protocol is the VSCP serial protocol (vscp-serial.h)
// as it is spoken between a host (for example the vscpl1drv-can4vscp CANAL
// driver) and a serial CAN adapter (for example the Frankfurt RS-232
// module). This file holds the CAN4VSCP specific codes and the routines a
// host needs to talk to an adapter:
//
//   - frame construction with DLE byte stuffing and CRC
//   - an incremental decoder that turns the incoming byte stream into frames
//   - frame and payload parsers (CAN frames, command replies, capabilities)
//   - baud rate code conversion
//
// None of the routines do any I/O or keep global state, so they can be used
// from any number of connections and are easy to test. The protocol is
// described in docs/vscp-can4vscp-serial.md.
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

#ifndef VSCP_CAN4VSCP_SERIAL_H
#define VSCP_CAN4VSCP_SERIAL_H

#include <stdint.h>

// Frame types, frame positions, DLE/STX/ETX and the error codes
#include "vscp-serial.h"

// ----------------------------------------------------------------------------
// Commands (VSCP_SERIAL_DRIVER_FRAME_TYPE_COMMAND, first payload byte).
// Answered with a VSCP_SERIAL_DRIVER_FRAME_TYPE_COMMAND_REPLY frame with the
// payload { reply code, command }.
// ----------------------------------------------------------------------------

#define VSCP_CAN4VSCP_COMMAND_NOOP 0     // Do nothing (used as a ping)
#define VSCP_CAN4VSCP_COMMAND_OPEN 1     // Open the CAN interface (normal mode)
#define VSCP_CAN4VSCP_COMMAND_LISTEN 2   // Open the CAN interface listen only
#define VSCP_CAN4VSCP_COMMAND_LOOPBACK 3 // Open the CAN interface in loopback
#define VSCP_CAN4VSCP_COMMAND_CLOSE 4    // Close the CAN interface
#define VSCP_CAN4VSCP_COMMAND_SET_FILTER 5 // Set an acceptance filter
#define VSCP_CAN4VSCP_COMMAND_SET_MASK 6   // Set an acceptance mask

// Reply codes (first payload byte of a command reply)
#define VSCP_CAN4VSCP_REPLY_OK 0    // Command carried out
#define VSCP_CAN4VSCP_REPLY_ERROR 1 // Bad parameters

// Payload size of a SET_FILTER/SET_MASK command:
// command, index, id (4 bytes MSB first), persistent (0/1)
#define VSCP_CAN4VSCP_FILTER_COMMAND_SIZE 7

// ----------------------------------------------------------------------------
// Configuration (VSCP_SERIAL_DRIVER_FRAME_TYPE_CONFIGURE, first payload
// byte). Answered with ACK or NACK. The second payload byte is the value.
// ----------------------------------------------------------------------------

#define VSCP_CAN4VSCP_CONFIG_NOOP 0      // Do nothing
#define VSCP_CAN4VSCP_CONFIG_MODE 1      // Working mode (VSCP_CAN4VSCP_MODE_...)
#define VSCP_CAN4VSCP_CONFIG_TIMESTAMP 2 // Timestamps on received frames (0/1)
#define VSCP_CAN4VSCP_CONFIG_BAUDRATE 3  // Serial baud rate code

// Working modes (VSCP_CAN4VSCP_CONFIG_MODE)
#define VSCP_CAN4VSCP_MODE_VERBOSE 0 // Human readable text interface
#define VSCP_CAN4VSCP_MODE_VSCP 1    // This binary protocol
#define VSCP_CAN4VSCP_MODE_SLCAN 2   // Lawicel SLCAN
#define VSCP_CAN4VSCP_MODE_NODE 3    // Plain VSCP node

// ----------------------------------------------------------------------------
// Serial baud rate codes (VSCP_CAN4VSCP_CONFIG_BAUDRATE)
// ----------------------------------------------------------------------------

#define VSCP_CAN4VSCP_BAUDRATE_115200 0
#define VSCP_CAN4VSCP_BAUDRATE_128000 1
#define VSCP_CAN4VSCP_BAUDRATE_230400 2
#define VSCP_CAN4VSCP_BAUDRATE_256000 3
#define VSCP_CAN4VSCP_BAUDRATE_460800 4
#define VSCP_CAN4VSCP_BAUDRATE_500000 5
#define VSCP_CAN4VSCP_BAUDRATE_625000 6
#define VSCP_CAN4VSCP_BAUDRATE_921600 7
#define VSCP_CAN4VSCP_BAUDRATE_1000000 8
#define VSCP_CAN4VSCP_BAUDRATE_9600 9
#define VSCP_CAN4VSCP_BAUDRATE_19200 10
#define VSCP_CAN4VSCP_BAUDRATE_38400 11
#define VSCP_CAN4VSCP_BAUDRATE_57600 12
#define VSCP_CAN4VSCP_BAUDRATE_MAX 13 // First invalid code

// ----------------------------------------------------------------------------
// Sizes
// ----------------------------------------------------------------------------

// Frame header: type, channel, sequence number, payload size (MSB, LSB)
#define VSCP_CAN4VSCP_HEADER_SIZE 5

// Smallest valid destuffed frame: header and CRC
#define VSCP_CAN4VSCP_MIN_FRAME_SIZE (VSCP_CAN4VSCP_HEADER_SIZE + 1)

// Worst case size of a byte stuffed frame on the wire with a payload of
// len bytes: DLE STX, header, payload and CRC all escaped, DLE ETX.
#define VSCP_CAN4VSCP_STUFFED_SIZE(len) (2 + 2 * (VSCP_CAN4VSCP_HEADER_SIZE + (len) + 1) + 2)

// Largest CAN data size
#define VSCP_CAN4VSCP_MAX_CAN_DATA 8

// Buffer size that holds any frame built by the vscp_can4vscp_build_...
// helpers that take a fixed size payload (commands, configuration, CAN
// frames, capabilities, ACK/NACK).
#define VSCP_CAN4VSCP_SMALL_FRAME_BUFFER_SIZE VSCP_CAN4VSCP_STUFFED_SIZE(16)

// Largest payload vscp_can4vscp_build_frame accepts: the worst case stuffed
// frame must fit in its uint16_t return value.
#define VSCP_CAN4VSCP_MAX_BUILD_PAYLOAD ((0xffff - VSCP_CAN4VSCP_STUFFED_SIZE(0)) / 2)

// Extended CAN id flag in vscp_can4vscp_canal_msg_t::flags (same value as
// CANAL_IDFLAG_EXTENDED). The serial protocol only carries extended frames.
#define VSCP_CAN4VSCP_FLAG_EXTENDED 0x00000001

// ----------------------------------------------------------------------------
// Return codes
// ----------------------------------------------------------------------------

#define VSCP_CAN4VSCP_OK 0              // Success
#define VSCP_CAN4VSCP_ERROR_PARAMETER -1 // Bad argument
#define VSCP_CAN4VSCP_ERROR_SIZE -2      // Frame or payload too short
#define VSCP_CAN4VSCP_ERROR_CRC -3       // CRC mismatch
#define VSCP_CAN4VSCP_ERROR_TYPE -4      // Unexpected frame type
#define VSCP_CAN4VSCP_ERROR_FORMAT -5    // Malformed payload

// ----------------------------------------------------------------------------
// Decoder states
// ----------------------------------------------------------------------------

#define VSCP_CAN4VSCP_DECODER_WAIT_FOR_START 0 // Waiting for DLE STX
#define VSCP_CAN4VSCP_DECODER_IN_FRAME 1       // Collecting frame content

// Result of vscp_can4vscp_decoder_feed
#define VSCP_CAN4VSCP_DECODER_MORE 0     // Byte consumed, frame not complete
#define VSCP_CAN4VSCP_DECODER_FRAME 1    // A complete frame is in the buffer
#define VSCP_CAN4VSCP_DECODER_OVERFLOW 2 // Frame too long, it was dropped
#define VSCP_CAN4VSCP_DECODER_FRAMING 3  // Bad escape sequence, frame dropped

#ifdef __cplusplus
extern "C" {
#endif

/*!
  Incremental decoder for the incoming byte stream.

  Initialize it with vscp_can4vscp_decoder_init and feed it every received
  byte with vscp_can4vscp_decoder_feed. When it reports a frame the
  destuffed frame (header, payload and CRC, without DLE STX and DLE ETX)
  is in buf and its length in len. It stays there until the next byte is
  fed.
*/
typedef struct vscp_can4vscp_decoder {
  uint8_t *buf;       // Frame buffer (caller owned)
  uint16_t size;      // Size of the frame buffer
  uint16_t len;       // Bytes in the frame buffer
  uint8_t state;      // VSCP_CAN4VSCP_DECODER_...
  uint8_t bDLE;       // Non zero if the last byte was a DLE
  uint32_t cntFrames; // Complete frames
  uint32_t cntOverflows;    // Frames dropped because they were too long
  uint32_t cntFramingErrors; // Frames dropped because of bad escapes
} vscp_can4vscp_decoder_t;

/*!
  A parsed (destuffed and CRC checked) frame. payload points into the frame
  buffer that was parsed.
*/
typedef struct vscp_can4vscp_frame {
  uint8_t type;           // VSCP_SERIAL_DRIVER_FRAME_TYPE_...
  uint8_t channel;        // Channel, always zero for CAN4VSCP
  uint8_t seq;            // Sequence number
  uint16_t sizePayload;   // Payload size as written in the header
  const uint8_t *payload; // Payload
  uint16_t lenPayload;    // Payload bytes actually in the frame
} vscp_can4vscp_frame_t;

/*!
  A CAN frame as carried by the protocol (always an extended id).
*/
typedef struct vscp_can4vscp_canal_msg {
  uint32_t flags;     // VSCP_CAN4VSCP_FLAG_EXTENDED
  uint32_t id;        // 29 bit CAN id
  uint32_t timestamp; // Adapter timestamp, zero if the frame has none
  uint8_t sizeData;   // Number of data bytes (0-8)
  uint8_t data[VSCP_CAN4VSCP_MAX_CAN_DATA];
} vscp_can4vscp_canal_msg_t;

/*!
  Adapter capabilities (VSCP_SERIAL_DRIVER_FRAME_TYPE_CAPS_RESPONSE).
*/
typedef struct vscp_can4vscp_caps {
  uint16_t maxVscpFrames;  // Max VSCP events in a multi frame
  uint16_t maxCanalFrames; // Max CAN frames in a multi frame
} vscp_can4vscp_caps_t;

// ----------------------------------------------------------------------------
// Encoding
// ----------------------------------------------------------------------------

/*!
  Write a byte with DLE byte stuffing and update a running CRC.

  @param p Where to write. Room for two bytes is needed.
  @param c Byte to write.
  @param pcrc Running CRC to update with c, or NULL. An escaped DLE is only
    counted once in the CRC.
  @return Number of bytes written (1, or 2 if c was a DLE).
*/
uint8_t
vscp_can4vscp_add_escaped(uint8_t *p, uint8_t c, uint8_t *pcrc);

/*!
  Build a complete byte stuffed frame:
  DLE STX | type | channel | seq | size MSB | size LSB | payload | crc | DLE ETX

  @param pbuf Buffer for the frame. It must hold
    VSCP_CAN4VSCP_STUFFED_SIZE(lenPayload) bytes.
  @param type Frame type (VSCP_SERIAL_DRIVER_FRAME_TYPE_...).
  @param channel Channel.
  @param seq Sequence number.
  @param sizePayload Payload size written in the header. This is normally
    lenPayload.
  @param pPayload Payload, can be NULL if lenPayload is zero.
  @param lenPayload Number of payload bytes, at most
    VSCP_CAN4VSCP_MAX_BUILD_PAYLOAD so that the length of the worst case
    stuffed frame fits in the return value.
  @return Number of bytes written, or zero if pbuf is NULL, pPayload is
    NULL with a non zero lenPayload or lenPayload is too large.
*/
uint16_t
vscp_can4vscp_build_frame(uint8_t *pbuf,
                          uint8_t type,
                          uint8_t channel,
                          uint8_t seq,
                          uint16_t sizePayload,
                          const uint8_t *pPayload,
                          uint16_t lenPayload);

/*!
  Build a CAN frame for transmission by the adapter
  (VSCP_SERIAL_DRIVER_FRAME_TYPE_CANAL). The payload is the CAN id (4 bytes,
  MSB first) and the data. The number of data bytes is given by the payload
  size.

  @param pbuf Buffer, VSCP_CAN4VSCP_SMALL_FRAME_BUFFER_SIZE bytes.
  @param seq Sequence number.
  @param id 29 bit CAN id.
  @param sizeData Number of data bytes (0-8).
  @param pData Data, can be NULL if sizeData is zero.
  @return Frame length, or zero on bad arguments.
*/
uint16_t
vscp_can4vscp_build_canal_frame(uint8_t *pbuf, uint8_t seq, uint32_t id, uint8_t sizeData, const uint8_t *pData);

/*!
  Build a command frame (VSCP_SERIAL_DRIVER_FRAME_TYPE_COMMAND).

  @param pbuf Buffer, VSCP_CAN4VSCP_SMALL_FRAME_BUFFER_SIZE bytes.
  @param seq Sequence number.
  @param command VSCP_CAN4VSCP_COMMAND_...
  @param pParam Parameters after the command byte, can be NULL.
  @param sizeParam Number of parameter bytes (at most 15).
  @return Frame length, or zero on bad arguments.
*/
uint16_t
vscp_can4vscp_build_command(uint8_t *pbuf, uint8_t seq, uint8_t command, const uint8_t *pParam, uint8_t sizeParam);

/*!
  Build a SET_FILTER or SET_MASK command frame.

  @param pbuf Buffer, VSCP_CAN4VSCP_SMALL_FRAME_BUFFER_SIZE bytes.
  @param seq Sequence number.
  @param command VSCP_CAN4VSCP_COMMAND_SET_FILTER or _SET_MASK.
  @param index Filter (0-15) or mask (0-1) number.
  @param value Filter or mask value (29 bit id).
  @param bPersistent Non zero to have the adapter store the value.
  @return Frame length, or zero on bad arguments.
*/
uint16_t
vscp_can4vscp_build_filter_command(uint8_t *pbuf,
                                   uint8_t seq,
                                   uint8_t command,
                                   uint8_t index,
                                   uint32_t value,
                                   int bPersistent);

/*!
  Build a configuration frame (VSCP_SERIAL_DRIVER_FRAME_TYPE_CONFIGURE).

  @param pbuf Buffer, VSCP_CAN4VSCP_SMALL_FRAME_BUFFER_SIZE bytes.
  @param seq Sequence number.
  @param code VSCP_CAN4VSCP_CONFIG_...
  @param pParam Parameters after the code byte, can be NULL.
  @param sizeParam Number of parameter bytes (at most 15).
  @return Frame length, or zero on bad arguments.
*/
uint16_t
vscp_can4vscp_build_config(uint8_t *pbuf, uint8_t seq, uint8_t code, const uint8_t *pParam, uint8_t sizeParam);

/*!
  Build a capabilities request (VSCP_SERIAL_DRIVER_FRAME_TYPE_CAPS_REQUEST)
  that tells the adapter what the host accepts.

  @param pbuf Buffer, VSCP_CAN4VSCP_SMALL_FRAME_BUFFER_SIZE bytes.
  @param seq Sequence number.
  @param maxVscpFrames Max VSCP events the host accepts in one frame.
  @param maxCanalFrames Max CAN frames the host accepts in one frame.
  @return Frame length.
*/
uint16_t
vscp_can4vscp_build_caps_request(uint8_t *pbuf, uint8_t seq, uint8_t maxVscpFrames, uint8_t maxCanalFrames);

/*!
  Build an ACK, NACK or NOOP frame (no payload).

  @param pbuf Buffer, VSCP_CAN4VSCP_SMALL_FRAME_BUFFER_SIZE bytes.
  @param type VSCP_SERIAL_DRIVER_FRAME_TYPE_ACK, _NACK or _NOOP.
  @param seq Sequence number, for ACK/NACK the one of the frame answered.
  @return Frame length.
*/
uint16_t
vscp_can4vscp_build_empty_frame(uint8_t *pbuf, uint8_t type, uint8_t seq);

// ----------------------------------------------------------------------------
// Decoding
// ----------------------------------------------------------------------------

/*!
  Initialize a decoder.

  @param pdec Decoder.
  @param pbuf Frame buffer. It must hold the largest destuffed frame
    expected (header, payload and CRC).
  @param size Size of the frame buffer.
*/
void
vscp_can4vscp_decoder_init(vscp_can4vscp_decoder_t *pdec, uint8_t *pbuf, uint16_t size);

/*!
  Throw away a partly received frame and wait for the next DLE STX.
  The counters are kept.

  @param pdec Decoder.
*/
void
vscp_can4vscp_decoder_reset(vscp_can4vscp_decoder_t *pdec);

/*!
  Feed one received byte to the decoder.

  A DLE STX always starts a new frame, also in the middle of a frame (the
  partly received frame is dropped). A DLE DLE is a data byte 0x10. A DLE
  followed by anything else than STX, ETX or DLE inside a frame is a
  framing error.

  @param pdec Decoder.
  @param c Received byte.
  @return VSCP_CAN4VSCP_DECODER_FRAME when a frame is complete in
    pdec->buf/pdec->len, VSCP_CAN4VSCP_DECODER_OVERFLOW or
    VSCP_CAN4VSCP_DECODER_FRAMING when a frame was dropped, else
    VSCP_CAN4VSCP_DECODER_MORE.
*/
int
vscp_can4vscp_decoder_feed(vscp_can4vscp_decoder_t *pdec, uint8_t c);

/*!
  Check the CRC of a destuffed frame. The last byte is the CRC.

  @param pbuf Frame.
  @param len Frame length including the CRC.
  @return Non zero if the CRC is valid.
*/
int
vscp_can4vscp_check_crc(const uint8_t *pbuf, uint16_t len);

/*!
  Parse a destuffed frame (as delivered by the decoder).

  @param pbuf Frame.
  @param len Frame length including the CRC.
  @param pframe Filled in on success. The payload points into pbuf.
    lenPayload is the smaller of the size in the header and the number of
    bytes actually received.
  @return VSCP_CAN4VSCP_OK, VSCP_CAN4VSCP_ERROR_SIZE for a frame shorter
    than VSCP_CAN4VSCP_MIN_FRAME_SIZE, VSCP_CAN4VSCP_ERROR_CRC or
    VSCP_CAN4VSCP_ERROR_PARAMETER.
*/
int
vscp_can4vscp_parse_frame(const uint8_t *pbuf, uint16_t len, vscp_can4vscp_frame_t *pframe);

/*!
  Get the next CAN frame from the payload of a CAN frame from the adapter.

  The adapter sends received CAN frames in frames of type CANAL,
  CANAL_TIMESTAMP, MULTI_FRAME_CANAL or MULTI_FRAME_CANAL_TIMESTAMP. The
  payload holds one or more CAN frames, each

    id (4 bytes, MSB first) [timestamp (4 bytes, MSB first)] dlc data

  Call this repeatedly with the same pos (start it at zero) until it does
  not return 1.

  @param pframe Parsed frame.
  @param ppos Position in the payload, updated.
  @param pmsg Filled in with the next CAN frame.
  @return 1 if a CAN frame was returned, 0 at the end of the payload,
    VSCP_CAN4VSCP_ERROR_FORMAT if the rest of the payload is malformed
    (truncated or dlc > 8) and VSCP_CAN4VSCP_ERROR_TYPE if the frame does
    not carry CAN frames.
*/
int
vscp_can4vscp_get_canal_msg(const vscp_can4vscp_frame_t *pframe, uint16_t *ppos, vscp_can4vscp_canal_msg_t *pmsg);

/*!
  Parse a command reply (VSCP_SERIAL_DRIVER_FRAME_TYPE_COMMAND_REPLY).

  @param pframe Parsed frame.
  @param pReplyCode Set to the reply code (VSCP_CAN4VSCP_REPLY_...).
  @param pCommand Set to the command the reply is for.
  @return VSCP_CAN4VSCP_OK, VSCP_CAN4VSCP_ERROR_TYPE or
    VSCP_CAN4VSCP_ERROR_SIZE.
*/
int
vscp_can4vscp_parse_command_reply(const vscp_can4vscp_frame_t *pframe, uint8_t *pReplyCode, uint8_t *pCommand);

/*!
  Parse a capabilities response (VSCP_SERIAL_DRIVER_FRAME_TYPE_CAPS_RESPONSE).

  Two layouts are accepted: four bytes (two 16 bit values, MSB first, as
  given by VSCP_SERIAL_DRIVER_CAPS_SIZE) and two bytes (two 8 bit values,
  as sent by the Frankfurt RS-232 firmware). Zero values are returned as
  one.

  @param pframe Parsed frame.
  @param pcaps Filled in on success.
  @return VSCP_CAN4VSCP_OK, VSCP_CAN4VSCP_ERROR_TYPE or
    VSCP_CAN4VSCP_ERROR_SIZE.
*/
int
vscp_can4vscp_parse_caps(const vscp_can4vscp_frame_t *pframe, vscp_can4vscp_caps_t *pcaps);

// ----------------------------------------------------------------------------
// Helpers
// ----------------------------------------------------------------------------

/*!
  Get the baud rate for a baud rate code.

  @param code VSCP_CAN4VSCP_BAUDRATE_...
  @return Baud rate in bits per second, or zero for an invalid code.
*/
uint32_t
vscp_can4vscp_baudrate_from_code(uint8_t code);

/*!
  Get the baud rate code for a baud rate.

  @param baudrate Baud rate in bits per second.
  @return Code (VSCP_CAN4VSCP_BAUDRATE_...), or -1 if the adapter has no
    code for that rate.
*/
int
vscp_can4vscp_code_from_baudrate(uint32_t baudrate);

/*!
  Get a printable name for a frame type, for logging.

  @param type Frame type.
  @return Name, for example "CANAL" or "ACK". "UNKNOWN" for undefined types.
*/
const char *
vscp_can4vscp_frame_type_name(uint8_t type);

#ifdef __cplusplus
}
#endif

#endif // VSCP_CAN4VSCP_SERIAL_H
