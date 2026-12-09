///////////////////////////////////////////////////////////////////////////////
// unittest.cpp
//
// Unit tests for the CAN4VSCP serial protocol (vscp-can4vscp-serial.cpp)
//
// This file is part of the VSCP (https://www.vscp.org)
//
// The MIT License (MIT)
//
// Copyright (C) 2000-2026 Ake Hedman and contributors, the VSCP project
// <info@vscp.org>
//

#include <gtest/gtest.h>

#include <cstring>
#include <vector>

#include "vscp-can4vscp-serial.h"

namespace {

// Reference CRC-8 (polynomial x^8 + x^2 + x + 1, initial value 0),
// bit by bit
uint8_t
refCrc(const std::vector<uint8_t> &data)
{
  uint8_t crc = 0;
  for (uint8_t b : data) {
    crc ^= b;
    for (int i = 0; i < 8; i++) {
      crc = (crc & 0x80) ? (uint8_t) ((crc << 1) ^ 0x07) : (uint8_t) (crc << 1);
    }
  }
  return crc;
}

// Byte stuff a destuffed frame (header, payload, CRC) the reference way
std::vector<uint8_t>
refStuff(const std::vector<uint8_t> &frame)
{
  std::vector<uint8_t> out = { DLE, STX };
  for (uint8_t b : frame) {
    out.push_back(b);
    if (DLE == b) {
      out.push_back(DLE);
    }
  }
  out.push_back(DLE);
  out.push_back(ETX);
  return out;
}

// Reference frame: header, payload and CRC, then stuffed
std::vector<uint8_t>
refFrame(uint8_t type, uint8_t seq, const std::vector<uint8_t> &payload)
{
  std::vector<uint8_t> frame = { type, 0, seq, (uint8_t) (payload.size() >> 8), (uint8_t) (payload.size() & 0xff) };
  frame.insert(frame.end(), payload.begin(), payload.end());
  frame.push_back(refCrc(frame));
  return refStuff(frame);
}

std::vector<uint8_t>
toVector(const uint8_t *p, uint16_t len)
{
  return std::vector<uint8_t>(p, p + len);
}

// Feed a byte stream to a decoder and collect the destuffed frames
struct Collector {
  uint8_t buf[512];
  vscp_can4vscp_decoder_t dec;
  std::vector<std::vector<uint8_t>> frames;
  std::vector<int> events; // OVERFLOW / FRAMING results

  explicit Collector(uint16_t size = sizeof(buf)) { vscp_can4vscp_decoder_init(&dec, buf, size); }

  void feed(const std::vector<uint8_t> &bytes)
  {
    for (uint8_t c : bytes) {
      int rv = vscp_can4vscp_decoder_feed(&dec, c);
      if (VSCP_CAN4VSCP_DECODER_FRAME == rv) {
        frames.push_back(toVector(dec.buf, dec.len));
      }
      else if (VSCP_CAN4VSCP_DECODER_MORE != rv) {
        events.push_back(rv);
      }
    }
  }
};

// Destuffed frame with a valid CRC, for the parsers
std::vector<uint8_t>
rawFrame(uint8_t type, uint8_t seq, const std::vector<uint8_t> &payload, int sizeOverride = -1)
{
  uint16_t size = (sizeOverride < 0) ? (uint16_t) payload.size() : (uint16_t) sizeOverride;
  std::vector<uint8_t> frame = { type, 0, seq, (uint8_t) (size >> 8), (uint8_t) (size & 0xff) };
  frame.insert(frame.end(), payload.begin(), payload.end());
  frame.push_back(refCrc(frame));
  return frame;
}

} // namespace

//-----------------------------------------------------------------------------
// Encoding
//-----------------------------------------------------------------------------

TEST(Can4vscpSerial, AddEscapedNormalByte)
{
  uint8_t buf[2] = { 0, 0 };
  uint8_t crc    = 0;
  EXPECT_EQ(1, vscp_can4vscp_add_escaped(buf, 0x55, &crc));
  EXPECT_EQ(0x55, buf[0]);
  EXPECT_EQ(refCrc({ 0x55 }), crc);
}

TEST(Can4vscpSerial, AddEscapedDleIsDoubledAndCountedOnce)
{
  uint8_t buf[2] = { 0, 0 };
  uint8_t crc    = 0;
  EXPECT_EQ(2, vscp_can4vscp_add_escaped(buf, DLE, &crc));
  EXPECT_EQ(DLE, buf[0]);
  EXPECT_EQ(DLE, buf[1]);
  EXPECT_EQ(refCrc({ DLE }), crc);
}

TEST(Can4vscpSerial, AddEscapedWithoutCrc)
{
  uint8_t buf[2] = { 0, 0 };
  EXPECT_EQ(1, vscp_can4vscp_add_escaped(buf, 0x02, NULL));
  EXPECT_EQ(0x02, buf[0]);
}

TEST(Can4vscpSerial, BuildFrameMatchesReference)
{
  uint8_t buf[VSCP_CAN4VSCP_STUFFED_SIZE(4)];
  const uint8_t payload[] = { 0x01, 0x02, 0x03, 0x04 };
  uint16_t len =
    vscp_can4vscp_build_frame(buf, VSCP_SERIAL_DRIVER_FRAME_TYPE_CANAL, 0, 42, sizeof(payload), payload, sizeof(payload));
  EXPECT_EQ(refFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_CANAL, 42, { 1, 2, 3, 4 }), toVector(buf, len));
}

TEST(Can4vscpSerial, BuildFrameEscapesEveryField)
{
  // Sequence number, payload and (by construction) any byte can be a DLE
  uint8_t buf[VSCP_CAN4VSCP_STUFFED_SIZE(3)];
  const uint8_t payload[] = { DLE, STX, DLE };
  uint16_t len =
    vscp_can4vscp_build_frame(buf, VSCP_SERIAL_DRIVER_FRAME_TYPE_COMMAND, 0, DLE, sizeof(payload), payload, 3);
  EXPECT_EQ(refFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_COMMAND, DLE, { DLE, STX, DLE }), toVector(buf, len));
}

TEST(Can4vscpSerial, BuildFrameWorstCaseFitsStuffedSize)
{
  // All DLE: every byte is doubled, CRC included if it happens to be DLE
  std::vector<uint8_t> payload(100, DLE);
  std::vector<uint8_t> buf(VSCP_CAN4VSCP_STUFFED_SIZE(100) + 16, 0xAA);
  uint16_t len = vscp_can4vscp_build_frame(buf.data(), DLE, DLE, DLE, 100, payload.data(), 100);
  EXPECT_LE(len, VSCP_CAN4VSCP_STUFFED_SIZE(100));
  EXPECT_EQ(0xAA, buf[VSCP_CAN4VSCP_STUFFED_SIZE(100)]); // No write past it
}

TEST(Can4vscpSerial, BuildFrameRejectsBadArguments)
{
  uint8_t buf[64];
  EXPECT_EQ(0, vscp_can4vscp_build_frame(NULL, 0, 0, 0, 0, NULL, 0));
  EXPECT_EQ(0, vscp_can4vscp_build_frame(buf, 0, 0, 0, 1, NULL, 1));
}

TEST(Can4vscpSerial, BuildFrameLargestPayload)
{
  // The largest accepted all-DLE payload gives a length that still fits
  const uint16_t n = VSCP_CAN4VSCP_MAX_BUILD_PAYLOAD;
  std::vector<uint8_t> payload(n + 1, DLE);
  std::vector<uint8_t> buf(VSCP_CAN4VSCP_STUFFED_SIZE(n + 1), 0);
  uint16_t len = vscp_can4vscp_build_frame(buf.data(), DLE, DLE, DLE, n, payload.data(), n);
  EXPECT_GT(len, 2 * n);
  EXPECT_LE(len, VSCP_CAN4VSCP_STUFFED_SIZE(n));
  EXPECT_EQ(DLE, buf[len - 2]);
  EXPECT_EQ(ETX, buf[len - 1]);

  // One byte more could wrap the length, so it is refused
  EXPECT_EQ(0, vscp_can4vscp_build_frame(buf.data(), 0, 0, 0, n + 1, payload.data(), n + 1));
}

TEST(Can4vscpSerial, BuildCanalFrame)
{
  uint8_t buf[VSCP_CAN4VSCP_SMALL_FRAME_BUFFER_SIZE];
  const uint8_t data[] = { 0xAA, 0xBB, 0xCC };
  uint16_t len         = vscp_can4vscp_build_canal_frame(buf, 7, 0x1F123456, 3, data);
  EXPECT_EQ(refFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_CANAL, 7, { 0x1F, 0x12, 0x34, 0x56, 0xAA, 0xBB, 0xCC }),
            toVector(buf, len));
}

TEST(Can4vscpSerial, BuildCanalFrameMasksIdTo29Bits)
{
  uint8_t buf[VSCP_CAN4VSCP_SMALL_FRAME_BUFFER_SIZE];
  uint16_t len = vscp_can4vscp_build_canal_frame(buf, 0, 0xFFFFFFFF, 0, NULL);
  EXPECT_EQ(refFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_CANAL, 0, { 0x1F, 0xFF, 0xFF, 0xFF }), toVector(buf, len));
}

TEST(Can4vscpSerial, BuildCanalFrameRejectsTooMuchData)
{
  uint8_t buf[VSCP_CAN4VSCP_SMALL_FRAME_BUFFER_SIZE];
  uint8_t data[9] = { 0 };
  EXPECT_EQ(0, vscp_can4vscp_build_canal_frame(buf, 0, 1, 9, data));
  EXPECT_EQ(0, vscp_can4vscp_build_canal_frame(buf, 0, 1, 1, NULL));
}

TEST(Can4vscpSerial, BuildCommand)
{
  uint8_t buf[VSCP_CAN4VSCP_SMALL_FRAME_BUFFER_SIZE];
  uint16_t len = vscp_can4vscp_build_command(buf, 3, VSCP_CAN4VSCP_COMMAND_OPEN, NULL, 0);
  EXPECT_EQ(refFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_COMMAND, 3, { VSCP_CAN4VSCP_COMMAND_OPEN }), toVector(buf, len));

  uint8_t param[16] = { 0 };
  EXPECT_EQ(0, vscp_can4vscp_build_command(buf, 3, 0, param, 16)); // Too many parameters
  EXPECT_NE(0, vscp_can4vscp_build_command(buf, 3, 0, param, 15));
}

TEST(Can4vscpSerial, BuildFilterCommand)
{
  uint8_t buf[VSCP_CAN4VSCP_SMALL_FRAME_BUFFER_SIZE];
  uint16_t len = vscp_can4vscp_build_filter_command(buf, 9, VSCP_CAN4VSCP_COMMAND_SET_MASK, 1, 0x01020304, 1);
  EXPECT_EQ(refFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_COMMAND, 9, { VSCP_CAN4VSCP_COMMAND_SET_MASK, 1, 1, 2, 3, 4, 1 }),
            toVector(buf, len));
  EXPECT_EQ(VSCP_CAN4VSCP_FILTER_COMMAND_SIZE, 7);

  // Only SET_FILTER and SET_MASK
  EXPECT_EQ(0, vscp_can4vscp_build_filter_command(buf, 9, VSCP_CAN4VSCP_COMMAND_OPEN, 1, 0, 0));
}

TEST(Can4vscpSerial, BuildConfig)
{
  uint8_t buf[VSCP_CAN4VSCP_SMALL_FRAME_BUFFER_SIZE];
  const uint8_t code = VSCP_CAN4VSCP_BAUDRATE_460800;
  uint16_t len       = vscp_can4vscp_build_config(buf, 1, VSCP_CAN4VSCP_CONFIG_BAUDRATE, &code, 1);
  EXPECT_EQ(refFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_CONFIGURE, 1, { VSCP_CAN4VSCP_CONFIG_BAUDRATE, 4 }),
            toVector(buf, len));
}

TEST(Can4vscpSerial, BuildCapsRequest)
{
  uint8_t buf[VSCP_CAN4VSCP_SMALL_FRAME_BUFFER_SIZE];
  uint16_t len = vscp_can4vscp_build_caps_request(buf, 5, 1, 10);
  EXPECT_EQ(refFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_CAPS_REQUEST, 5, { 1, 10 }), toVector(buf, len));
}

TEST(Can4vscpSerial, BuildEmptyFrames)
{
  uint8_t buf[VSCP_CAN4VSCP_SMALL_FRAME_BUFFER_SIZE];
  uint16_t len = vscp_can4vscp_build_empty_frame(buf, VSCP_SERIAL_DRIVER_FRAME_TYPE_ACK, 0x10);
  EXPECT_EQ(refFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_ACK, 0x10, {}), toVector(buf, len));
  len = vscp_can4vscp_build_empty_frame(buf, VSCP_SERIAL_DRIVER_FRAME_TYPE_NOOP, 0);
  EXPECT_EQ(refFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_NOOP, 0, {}), toVector(buf, len));
}

TEST(Can4vscpSerial, KnownAckFrame)
{
  // ACK for sequence number 5, as sent by the Frankfurt RS-232 firmware
  uint8_t buf[VSCP_CAN4VSCP_SMALL_FRAME_BUFFER_SIZE];
  uint16_t len = vscp_can4vscp_build_empty_frame(buf, VSCP_SERIAL_DRIVER_FRAME_TYPE_ACK, 5);
  const std::vector<uint8_t> expected = { DLE, STX, 0xFB, 0x00, 0x05, 0x00, 0x00, refCrc({ 0xFB, 0, 5, 0, 0 }), DLE, ETX };
  EXPECT_EQ(expected, toVector(buf, len));
}

//-----------------------------------------------------------------------------
// Decoder
//-----------------------------------------------------------------------------

TEST(Can4vscpSerial, DecoderRoundTrip)
{
  uint8_t buf[VSCP_CAN4VSCP_STUFFED_SIZE(8)];
  const uint8_t payload[] = { DLE, 0, DLE, DLE, STX, ETX, 0xFF, DLE };
  uint16_t len = vscp_can4vscp_build_frame(buf, VSCP_SERIAL_DRIVER_FRAME_TYPE_CANAL, 0, DLE, 8, payload, 8);

  Collector c;
  c.feed(toVector(buf, len));
  ASSERT_EQ(1u, c.frames.size());
  EXPECT_EQ(rawFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_CANAL, DLE, { DLE, 0, DLE, DLE, STX, ETX, 0xFF, DLE }), c.frames[0]);
  EXPECT_EQ(1u, c.dec.cntFrames);
  EXPECT_TRUE(c.events.empty());
}

TEST(Can4vscpSerial, DecoderSkipsNoiseBeforeFrame)
{
  Collector c;
  std::vector<uint8_t> stream = { 0x00, STX, ETX, DLE, 0x41, 0xFF, DLE, DLE };
  auto frame                  = refFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_NOOP, 1, {});
  stream.insert(stream.end(), frame.begin(), frame.end());
  c.feed(stream);
  ASSERT_EQ(1u, c.frames.size());
  EXPECT_EQ(rawFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_NOOP, 1, {}), c.frames[0]);
}

TEST(Can4vscpSerial, DecoderBackToBackFrames)
{
  Collector c;
  auto a = refFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_ACK, 1, {});
  auto b = refFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_NACK, 2, {});
  a.insert(a.end(), b.begin(), b.end());
  c.feed(a);
  ASSERT_EQ(2u, c.frames.size());
  EXPECT_EQ(VSCP_SERIAL_DRIVER_FRAME_TYPE_ACK, c.frames[0][0]);
  EXPECT_EQ(VSCP_SERIAL_DRIVER_FRAME_TYPE_NACK, c.frames[1][0]);
}

TEST(Can4vscpSerial, DecoderRestartsOnDleStx)
{
  Collector c;
  std::vector<uint8_t> stream = { DLE, STX, 0x01, 0x02, 0x03 }; // Abandoned frame
  auto frame                  = refFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_ACK, 9, {});
  stream.insert(stream.end(), frame.begin(), frame.end());
  c.feed(stream);
  ASSERT_EQ(1u, c.frames.size());
  EXPECT_EQ(rawFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_ACK, 9, {}), c.frames[0]);
  EXPECT_EQ(1u, c.dec.cntFramingErrors);
}

TEST(Can4vscpSerial, DecoderBadEscapeDropsFrame)
{
  Collector c;
  std::vector<uint8_t> stream = { DLE, STX, 0x01, DLE, 0x41, 0x02, DLE, ETX };
  c.feed(stream);
  EXPECT_TRUE(c.frames.empty());
  ASSERT_EQ(1u, c.events.size());
  EXPECT_EQ(VSCP_CAN4VSCP_DECODER_FRAMING, c.events[0]);
  EXPECT_EQ(1u, c.dec.cntFramingErrors);

  // The decoder is in sync again for the next frame
  c.feed(refFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_ACK, 1, {}));
  EXPECT_EQ(1u, c.frames.size());
}

TEST(Can4vscpSerial, DecoderOverflow)
{
  Collector c(8);
  c.feed(refFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_CANAL, 1, { 1, 2, 3, 4 })); // 10 bytes destuffed
  EXPECT_TRUE(c.frames.empty());
  ASSERT_EQ(1u, c.events.size());
  EXPECT_EQ(VSCP_CAN4VSCP_DECODER_OVERFLOW, c.events[0]);
  EXPECT_EQ(1u, c.dec.cntOverflows);

  // A frame that fits is still received; exactly full is fine
  c.feed(refFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_CANAL, 1, { 1, 2 })); // 8 bytes
  EXPECT_EQ(1u, c.frames.size());
}

TEST(Can4vscpSerial, DecoderReset)
{
  Collector c;
  c.feed({ DLE, STX, 1, 2 });
  EXPECT_EQ(VSCP_CAN4VSCP_DECODER_IN_FRAME, c.dec.state);
  vscp_can4vscp_decoder_reset(&c.dec);
  EXPECT_EQ(VSCP_CAN4VSCP_DECODER_WAIT_FOR_START, c.dec.state);
  EXPECT_EQ(0, c.dec.len);
  c.feed({ 3, DLE, ETX }); // Rest of the old frame is ignored
  EXPECT_TRUE(c.frames.empty());
}

TEST(Can4vscpSerial, DecoderNullBuffer)
{
  vscp_can4vscp_decoder_t dec;
  vscp_can4vscp_decoder_init(&dec, NULL, 100);
  EXPECT_EQ(0, dec.size);
  EXPECT_EQ(VSCP_CAN4VSCP_DECODER_MORE, vscp_can4vscp_decoder_feed(&dec, DLE));
  EXPECT_EQ(VSCP_CAN4VSCP_DECODER_MORE, vscp_can4vscp_decoder_feed(&dec, STX));
  EXPECT_EQ(VSCP_CAN4VSCP_DECODER_OVERFLOW, vscp_can4vscp_decoder_feed(&dec, 1));
  EXPECT_EQ(VSCP_CAN4VSCP_DECODER_MORE, vscp_can4vscp_decoder_feed(NULL, 1));
}

//-----------------------------------------------------------------------------
// Frame parsing
//-----------------------------------------------------------------------------

TEST(Can4vscpSerial, CrcCheckValue)
{
  // Standard CRC-8 check value: "123456789" gives 0xF4
  uint8_t data[] = { '1', '2', '3', '4', '5', '6', '7', '8', '9', 0xF4 };
  EXPECT_NE(0, vscp_can4vscp_check_crc(data, sizeof(data)));
  EXPECT_EQ(0xF4, refCrc(std::vector<uint8_t>(data, data + 9)));
}

TEST(Can4vscpSerial, CheckCrc)
{
  auto f = rawFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_CANAL, 42, { 1, 2, 3, 4 });
  EXPECT_NE(0, vscp_can4vscp_check_crc(f.data(), (uint16_t) f.size()));
  f[5] ^= 0x01;
  EXPECT_EQ(0, vscp_can4vscp_check_crc(f.data(), (uint16_t) f.size()));
  EXPECT_EQ(0, vscp_can4vscp_check_crc(f.data(), 0));
  EXPECT_EQ(0, vscp_can4vscp_check_crc(NULL, 5));
}

TEST(Can4vscpSerial, ParseFrame)
{
  auto f = rawFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_COMMAND_REPLY, 77, { 0, 4 });
  vscp_can4vscp_frame_t frame;
  ASSERT_EQ(VSCP_CAN4VSCP_OK, vscp_can4vscp_parse_frame(f.data(), (uint16_t) f.size(), &frame));
  EXPECT_EQ(VSCP_SERIAL_DRIVER_FRAME_TYPE_COMMAND_REPLY, frame.type);
  EXPECT_EQ(0, frame.channel);
  EXPECT_EQ(77, frame.seq);
  EXPECT_EQ(2, frame.sizePayload);
  EXPECT_EQ(2, frame.lenPayload);
  EXPECT_EQ(f.data() + 5, frame.payload);
}

TEST(Can4vscpSerial, ParseFrameErrors)
{
  vscp_can4vscp_frame_t frame;
  auto f = rawFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_ACK, 1, {});
  EXPECT_EQ(VSCP_CAN4VSCP_ERROR_SIZE, vscp_can4vscp_parse_frame(f.data(), 5, &frame));
  f[2] = 2;
  EXPECT_EQ(VSCP_CAN4VSCP_ERROR_CRC, vscp_can4vscp_parse_frame(f.data(), (uint16_t) f.size(), &frame));
  EXPECT_EQ(VSCP_CAN4VSCP_ERROR_PARAMETER, vscp_can4vscp_parse_frame(NULL, 6, &frame));
  EXPECT_EQ(VSCP_CAN4VSCP_ERROR_PARAMETER, vscp_can4vscp_parse_frame(f.data(), 6, NULL));
}

TEST(Can4vscpSerial, ParseFrameClampsDeclaredSize)
{
  // Header says 100 bytes, only 3 are there
  auto f = rawFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_CANAL, 1, { 1, 2, 3 }, 100);
  vscp_can4vscp_frame_t frame;
  ASSERT_EQ(VSCP_CAN4VSCP_OK, vscp_can4vscp_parse_frame(f.data(), (uint16_t) f.size(), &frame));
  EXPECT_EQ(100, frame.sizePayload);
  EXPECT_EQ(3, frame.lenPayload);

  // Header says 1 byte, 3 are there
  f = rawFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_CANAL, 1, { 1, 2, 3 }, 1);
  ASSERT_EQ(VSCP_CAN4VSCP_OK, vscp_can4vscp_parse_frame(f.data(), (uint16_t) f.size(), &frame));
  EXPECT_EQ(1, frame.lenPayload);
}

//-----------------------------------------------------------------------------
// CAN frames from the adapter
//-----------------------------------------------------------------------------

TEST(Can4vscpSerial, GetCanalMsgSingle)
{
  auto f = rawFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_CANAL, 1, { 0xFF, 0x12, 0x34, 0x56, 2, 0xAA, 0xBB });
  vscp_can4vscp_frame_t frame;
  ASSERT_EQ(VSCP_CAN4VSCP_OK, vscp_can4vscp_parse_frame(f.data(), (uint16_t) f.size(), &frame));

  uint16_t pos = 0;
  vscp_can4vscp_canal_msg_t msg;
  ASSERT_EQ(1, vscp_can4vscp_get_canal_msg(&frame, &pos, &msg));
  EXPECT_EQ(VSCP_CAN4VSCP_FLAG_EXTENDED, msg.flags);
  EXPECT_EQ(0x1F123456u, msg.id); // Top three bits are dropped
  EXPECT_EQ(0u, msg.timestamp);
  EXPECT_EQ(2, msg.sizeData);
  EXPECT_EQ(0xAA, msg.data[0]);
  EXPECT_EQ(0xBB, msg.data[1]);
  EXPECT_EQ(0, vscp_can4vscp_get_canal_msg(&frame, &pos, &msg));
}

TEST(Can4vscpSerial, GetCanalMsgMultiWithTimestamp)
{
  auto f = rawFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_MULTI_FRAME_CANAL_TIMESTAMP,
                    1,
                    {
                      0x00, 0x00, 0x01, 0x02, 0x11, 0x22, 0x33, 0x44, 0, // No data
                      0x0C, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x05, 8, 1, 2, 3, 4, 5, 6, 7, 8,
                    });
  vscp_can4vscp_frame_t frame;
  ASSERT_EQ(VSCP_CAN4VSCP_OK, vscp_can4vscp_parse_frame(f.data(), (uint16_t) f.size(), &frame));

  uint16_t pos = 0;
  vscp_can4vscp_canal_msg_t msg;
  ASSERT_EQ(1, vscp_can4vscp_get_canal_msg(&frame, &pos, &msg));
  EXPECT_EQ(0x102u, msg.id);
  EXPECT_EQ(0x11223344u, msg.timestamp);
  EXPECT_EQ(0, msg.sizeData);

  ASSERT_EQ(1, vscp_can4vscp_get_canal_msg(&frame, &pos, &msg));
  EXPECT_EQ(0x0C000003u, msg.id);
  EXPECT_EQ(5u, msg.timestamp);
  EXPECT_EQ(8, msg.sizeData);
  EXPECT_EQ(8, msg.data[7]);

  EXPECT_EQ(0, vscp_can4vscp_get_canal_msg(&frame, &pos, &msg));
}

TEST(Can4vscpSerial, GetCanalMsgMalformed)
{
  vscp_can4vscp_frame_t frame;
  vscp_can4vscp_canal_msg_t msg;
  uint16_t pos;

  // dlc larger than eight
  auto f = rawFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_CANAL, 1, { 0, 0, 0, 1, 9, 1, 2, 3, 4, 5, 6, 7, 8, 9 });
  ASSERT_EQ(VSCP_CAN4VSCP_OK, vscp_can4vscp_parse_frame(f.data(), (uint16_t) f.size(), &frame));
  pos = 0;
  EXPECT_EQ(VSCP_CAN4VSCP_ERROR_FORMAT, vscp_can4vscp_get_canal_msg(&frame, &pos, &msg));
  EXPECT_EQ(0, vscp_can4vscp_get_canal_msg(&frame, &pos, &msg)); // Parsing stops

  // Data cut short
  f = rawFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_MULTI_FRAME_CANAL, 1, { 0, 0, 0, 1, 1, 0xAA, 0, 0, 0, 2, 4, 1 });
  ASSERT_EQ(VSCP_CAN4VSCP_OK, vscp_can4vscp_parse_frame(f.data(), (uint16_t) f.size(), &frame));
  pos = 0;
  EXPECT_EQ(1, vscp_can4vscp_get_canal_msg(&frame, &pos, &msg));
  EXPECT_EQ(VSCP_CAN4VSCP_ERROR_FORMAT, vscp_can4vscp_get_canal_msg(&frame, &pos, &msg));

  // Header cut short
  f = rawFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_CANAL_TIMESTAMP, 1, { 0, 0, 0, 1, 0, 0, 0, 0 });
  ASSERT_EQ(VSCP_CAN4VSCP_OK, vscp_can4vscp_parse_frame(f.data(), (uint16_t) f.size(), &frame));
  pos = 0;
  EXPECT_EQ(VSCP_CAN4VSCP_ERROR_FORMAT, vscp_can4vscp_get_canal_msg(&frame, &pos, &msg));

  // Not a CAN frame
  f = rawFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_ACK, 1, {});
  ASSERT_EQ(VSCP_CAN4VSCP_OK, vscp_can4vscp_parse_frame(f.data(), (uint16_t) f.size(), &frame));
  pos = 0;
  EXPECT_EQ(VSCP_CAN4VSCP_ERROR_TYPE, vscp_can4vscp_get_canal_msg(&frame, &pos, &msg));
}

//-----------------------------------------------------------------------------
// Replies
//-----------------------------------------------------------------------------

TEST(Can4vscpSerial, ParseCommandReply)
{
  auto f = rawFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_COMMAND_REPLY, 1, { VSCP_CAN4VSCP_REPLY_ERROR, 5 });
  vscp_can4vscp_frame_t frame;
  ASSERT_EQ(VSCP_CAN4VSCP_OK, vscp_can4vscp_parse_frame(f.data(), (uint16_t) f.size(), &frame));
  uint8_t code = 0xFF, cmd = 0xFF;
  ASSERT_EQ(VSCP_CAN4VSCP_OK, vscp_can4vscp_parse_command_reply(&frame, &code, &cmd));
  EXPECT_EQ(VSCP_CAN4VSCP_REPLY_ERROR, code);
  EXPECT_EQ(VSCP_CAN4VSCP_COMMAND_SET_FILTER, cmd);

  f = rawFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_COMMAND_REPLY, 1, { 0 });
  ASSERT_EQ(VSCP_CAN4VSCP_OK, vscp_can4vscp_parse_frame(f.data(), (uint16_t) f.size(), &frame));
  EXPECT_EQ(VSCP_CAN4VSCP_ERROR_SIZE, vscp_can4vscp_parse_command_reply(&frame, &code, &cmd));

  f = rawFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_ACK, 1, { 0, 0 });
  ASSERT_EQ(VSCP_CAN4VSCP_OK, vscp_can4vscp_parse_frame(f.data(), (uint16_t) f.size(), &frame));
  EXPECT_EQ(VSCP_CAN4VSCP_ERROR_TYPE, vscp_can4vscp_parse_command_reply(&frame, &code, &cmd));
}

TEST(Can4vscpSerial, ParseCaps)
{
  vscp_can4vscp_frame_t frame;
  vscp_can4vscp_caps_t caps;

  // Four byte layout
  auto f = rawFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_CAPS_RESPONSE, 1, { 0x01, 0x02, 0x00, 0x05 });
  ASSERT_EQ(VSCP_CAN4VSCP_OK, vscp_can4vscp_parse_frame(f.data(), (uint16_t) f.size(), &frame));
  ASSERT_EQ(VSCP_CAN4VSCP_OK, vscp_can4vscp_parse_caps(&frame, &caps));
  EXPECT_EQ(0x0102, caps.maxVscpFrames);
  EXPECT_EQ(5, caps.maxCanalFrames);

  // Two byte layout (Frankfurt RS-232), zero becomes one
  f = rawFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_CAPS_RESPONSE, 1, { 1, 0 });
  ASSERT_EQ(VSCP_CAN4VSCP_OK, vscp_can4vscp_parse_frame(f.data(), (uint16_t) f.size(), &frame));
  ASSERT_EQ(VSCP_CAN4VSCP_OK, vscp_can4vscp_parse_caps(&frame, &caps));
  EXPECT_EQ(1, caps.maxVscpFrames);
  EXPECT_EQ(1, caps.maxCanalFrames);

  // Bad size
  f = rawFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_CAPS_RESPONSE, 1, { 1, 0, 3 });
  ASSERT_EQ(VSCP_CAN4VSCP_OK, vscp_can4vscp_parse_frame(f.data(), (uint16_t) f.size(), &frame));
  EXPECT_EQ(VSCP_CAN4VSCP_ERROR_SIZE, vscp_can4vscp_parse_caps(&frame, &caps));

  // Wrong type
  f = rawFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_CAPS_REQUEST, 1, { 1, 0 });
  ASSERT_EQ(VSCP_CAN4VSCP_OK, vscp_can4vscp_parse_frame(f.data(), (uint16_t) f.size(), &frame));
  EXPECT_EQ(VSCP_CAN4VSCP_ERROR_TYPE, vscp_can4vscp_parse_caps(&frame, &caps));
}

//-----------------------------------------------------------------------------
// Helpers
//-----------------------------------------------------------------------------

TEST(Can4vscpSerial, BaudrateCodes)
{
  EXPECT_EQ(115200u, vscp_can4vscp_baudrate_from_code(VSCP_CAN4VSCP_BAUDRATE_115200));
  EXPECT_EQ(625000u, vscp_can4vscp_baudrate_from_code(VSCP_CAN4VSCP_BAUDRATE_625000));
  EXPECT_EQ(1000000u, vscp_can4vscp_baudrate_from_code(VSCP_CAN4VSCP_BAUDRATE_1000000));
  EXPECT_EQ(9600u, vscp_can4vscp_baudrate_from_code(VSCP_CAN4VSCP_BAUDRATE_9600));
  EXPECT_EQ(57600u, vscp_can4vscp_baudrate_from_code(VSCP_CAN4VSCP_BAUDRATE_57600));
  EXPECT_EQ(0u, vscp_can4vscp_baudrate_from_code(VSCP_CAN4VSCP_BAUDRATE_MAX));
  EXPECT_EQ(0u, vscp_can4vscp_baudrate_from_code(0xFF));

  for (uint8_t code = 0; code < VSCP_CAN4VSCP_BAUDRATE_MAX; code++) {
    EXPECT_EQ(code, vscp_can4vscp_code_from_baudrate(vscp_can4vscp_baudrate_from_code(code)));
  }
  EXPECT_EQ(-1, vscp_can4vscp_code_from_baudrate(300));
}

TEST(Can4vscpSerial, FrameTypeNames)
{
  EXPECT_STREQ("CANAL", vscp_can4vscp_frame_type_name(VSCP_SERIAL_DRIVER_FRAME_TYPE_CANAL));
  EXPECT_STREQ("ACK", vscp_can4vscp_frame_type_name(VSCP_SERIAL_DRIVER_FRAME_TYPE_ACK));
  EXPECT_STREQ("COMMAND", vscp_can4vscp_frame_type_name(VSCP_SERIAL_DRIVER_FRAME_TYPE_COMMAND));
  EXPECT_STREQ("MULTI_FRAME_CANAL_TIMESTAMP",
               vscp_can4vscp_frame_type_name(VSCP_SERIAL_DRIVER_FRAME_TYPE_MULTI_FRAME_CANAL_TIMESTAMP));
  EXPECT_STREQ("UNKNOWN", vscp_can4vscp_frame_type_name(100));
}
