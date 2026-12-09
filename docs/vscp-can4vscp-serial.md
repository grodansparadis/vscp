# CAN4VSCP serial protocol (host side)

`src/vscp/common/vscp-can4vscp-serial.h` and `vscp-can4vscp-serial.cpp`
implement the host end of the CAN4VSCP serial protocol: the protocol a
host uses to talk to a serial CAN adapter such as the
[Frankfurt RS-232](https://github.com/grodansparadis/can4vscp-frankfurt-rs232).
The [vscpl1drv-can4vscp](https://github.com/grodansparadis/vscpl1drv-can4vscp)
CANAL driver uses it.

The code builds frames, decodes the received byte stream and parses
replies. It does no I/O and keeps no global state, so one copy serves any
number of connections, also from several threads at once. It is part of
the `vscp_util` library and has no other dependencies, so it can also be
compiled into a program on its own.

The adapter end is in the vscp-firmware repository
(`src/vscp-can4vscp-adapter.c`, documented in
`docs/vscp-can4vscp-adapter.md` there).

## The protocol

The host and the adapter exchange frames over a serial line (8N1; the
Frankfurt RS-232 starts at 115200 baud). Every frame has the same layout:

```
DLE STX | type | channel | seq | size MSB | size LSB | payload ... | crc | DLE ETX
```

| Field | Size | Meaning |
|---|---|---|
| `DLE STX` | 2 | Start of frame (`0x10 0x02`) |
| type | 1 | Frame type, `VSCP_SERIAL_DRIVER_FRAME_TYPE_...` in `vscp-serial.h` |
| channel | 1 | Always zero |
| seq | 1 | Sequence number |
| size | 2 | Number of payload bytes, MSB first |
| payload | size | Depends on the frame type |
| crc | 1 | CRC-8 over type to last payload byte |
| `DLE ETX` | 2 | End of frame (`0x10 0x03`) |

**Byte stuffing.** Every byte between `DLE STX` and `DLE ETX` that is a
`DLE` (`0x10`) is sent twice. The receiver turns `DLE DLE` back into one
`0x10`. A `DLE STX` inside a frame starts a new frame (the partial one is
dropped). A `DLE` followed by anything other than `STX`, `ETX` or `DLE`
is an error and the frame is dropped.

**CRC.** CRC-8 with polynomial x^8 + x^2 + x + 1 (`0x07`), start value
zero, no reflection and no final XOR, computed over the destuffed bytes
from type to the last payload byte. An escaped `DLE` counts once. The CRC
over a whole destuffed frame, CRC byte included, is zero.

**Sequence numbers.** Each side numbers the frames it starts with its own
8-bit counter. A reply (ACK, NACK, command reply, error, capabilities
response) carries the sequence number of the frame it answers.

### Host to adapter

| Frame type | Payload | Adapter answers |
|---|---|---|
| `NOOP` (0) | none | ACK |
| `CANAL` (2) | CAN id (4 bytes, MSB first), data (0-8 bytes). The number of data bytes is size - 4 | ACK when the frame was queued for transmission, NACK if it could not be sent or the interface is closed or listen only |
| `CONFIGURE` (3) | code, value | ACK or NACK, see below |
| `CAPS_REQUEST` (8) | max VSCP events, max CAN frames the host accepts in one frame | `CAPS_RESPONSE` |
| `COMMAND` (255) | command, parameters | `COMMAND_REPLY` with the payload { reply code, command }; NACK for an unknown command |

Frames with a bad CRC, or a size that does not match the payload, are
NACKed. Unknown frame types give an `ERROR` frame with the error code
`VSCP_SERIAL_DRIVER_ERROR_UNKNOWN_OPERATION`. The other VSCP serial frame
types (VSCP events, poll, multi frames from the host) are NACKed.

**Commands** (reply code 0 is OK, 1 is error):

| Command | Code | Parameters |
|---|---|---|
| `NOOP` | 0 | none |
| `OPEN` | 1 | none. CAN interface on, normal mode |
| `LISTEN` | 2 | none. CAN interface on, listen only (never transmits, not even ACK bits) |
| `LOOPBACK` | 3 | none. CAN interface in loopback mode |
| `CLOSE` | 4 | none. CAN interface off |
| `SET_FILTER` | 5 | index (0-15 on the Frankfurt RS-232), filter (4 bytes, MSB first), persistent (0/1) |
| `SET_MASK` | 6 | index (0-1 on the Frankfurt RS-232), mask (4 bytes, MSB first), persistent (0/1) |

**Configuration** (`CONFIGURE` frames, the value is one byte):

| Code | Name | Value |
|---|---|---|
| 0 | `NOOP` | none |
| 1 | `MODE` | working mode: 0 verbose, 1 VSCP (this protocol), 2 SLCAN, 3 VSCP node |
| 2 | `TIMESTAMP` | 0 off, 1 on: CAN frames to the host carry a timestamp |
| 3 | `BAUDRATE` | serial baud rate code, see below. The adapter sends the ACK at the old rate, then switches; the host switches when it has the ACK |

**Baud rate codes:**

| Code | Baud | Code | Baud | Code | Baud |
|---|---|---|---|---|---|
| 0 | 115200 | 5 | 500000 | 10 | 19200 |
| 1 | 128000 | 6 | 625000 | 11 | 38400 |
| 2 | 230400 | 7 | 921600 | 12 | 57600 |
| 3 | 256000 | 8 | 1000000 | | |
| 4 | 460800 | 9 | 9600 | | |

### Adapter to host

| Frame type | Payload |
|---|---|
| `CANAL` (2) | one received CAN frame: id (4 bytes), dlc (1), data (dlc bytes) |
| `CANAL_TIMESTAMP` (11) | id (4), timestamp (4, microseconds, MSB first), dlc (1), data |
| `MULTI_FRAME_CANAL` (6) | several CAN frames, each id, dlc, data |
| `MULTI_FRAME_CANAL_TIMESTAMP` (12) | several CAN frames, each id, timestamp, dlc, data |
| `CAPS_RESPONSE` (9) | max VSCP events and max CAN frames the adapter accepts in one frame, two 16-bit values, MSB first. The Frankfurt RS-232 firmware sends two 8-bit values instead |
| `ACK` (251), `NACK` (252) | none |
| `COMMAND_REPLY` (254) | reply code, command |
| `ERROR` (253) | error code |

Note that a `CANAL` frame from the adapter has a dlc byte, while a `CANAL`
frame from the host does not. All CAN ids are 29-bit extended ids. The
adapter only sends multi frames after the host has said, in a
capabilities request, that it accepts more than one CAN frame per frame.
The host does not ACK CAN frames from the adapter.

### A typical session

1. Host: `COMMAND NOOP` until the adapter replies (it may still be starting).
2. Host: `CONFIGURE BAUDRATE` if a higher rate is wanted, then switches its own rate.
3. Host: `CAPS_REQUEST` { 1, 10 }; adapter: `CAPS_RESPONSE`.
4. Host: `COMMAND OPEN` (or `LISTEN` or `LOOPBACK`); adapter: `COMMAND_REPLY` { 0, 1 }.
5. CAN traffic both ways: `CANAL` frames from the host (each ACKed or
   NACKed), `CANAL`/`MULTI_FRAME_CANAL` frames from the adapter.
6. Host: `COMMAND CLOSE`.

## Using the code

```c
#include "vscp-can4vscp-serial.h"
```

All names start with `vscp_can4vscp_` (functions) or `VSCP_CAN4VSCP_`
(constants). The frame types, frame positions, `DLE`/`STX`/`ETX` and the
error codes come from `vscp-serial.h`.

### Sending

Each builder writes a complete, byte stuffed frame to a buffer and returns
its length (zero on bad arguments). Write the bytes to the serial port.

| Function | Frame |
|---|---|
| `vscp_can4vscp_build_frame` | any frame type and payload |
| `vscp_can4vscp_build_canal_frame` | a CAN frame for the adapter to transmit |
| `vscp_can4vscp_build_command` | a command |
| `vscp_can4vscp_build_filter_command` | `SET_FILTER` or `SET_MASK` |
| `vscp_can4vscp_build_config` | a configuration request |
| `vscp_can4vscp_build_caps_request` | a capabilities request |
| `vscp_can4vscp_build_empty_frame` | ACK, NACK or NOOP |

A buffer of `VSCP_CAN4VSCP_SMALL_FRAME_BUFFER_SIZE` bytes holds any frame
from the builders except `vscp_can4vscp_build_frame`, which needs
`VSCP_CAN4VSCP_STUFFED_SIZE(payload length)` bytes. `vscp_can4vscp_build_frame`
accepts at most `VSCP_CAN4VSCP_MAX_BUILD_PAYLOAD` (32 759) payload bytes, so
that the worst case frame length fits in its `uint16_t` return value; it
returns 0 for a larger payload.

```c
uint8_t buf[VSCP_CAN4VSCP_SMALL_FRAME_BUFFER_SIZE];
const uint8_t data[] = { 0x01, 0x02 };
uint16_t len = vscp_can4vscp_build_canal_frame(buf, seq++, 0x0c0a0b01, 2, data);
write(fd, buf, len);
```

### Receiving

Feed every received byte to a decoder. When it reports a frame, parse it
(this checks the CRC) and look at the type.

```c
uint8_t rxbuf[512];
vscp_can4vscp_decoder_t dec;
vscp_can4vscp_decoder_init(&dec, rxbuf, sizeof(rxbuf));

// For every received byte c
if (VSCP_CAN4VSCP_DECODER_FRAME == vscp_can4vscp_decoder_feed(&dec, c)) {

  vscp_can4vscp_frame_t frame;
  if (VSCP_CAN4VSCP_OK != vscp_can4vscp_parse_frame(dec.buf, dec.len, &frame)) {
    return; // Runt or bad CRC
  }

  switch (frame.type) {

    case VSCP_SERIAL_DRIVER_FRAME_TYPE_CANAL:
    case VSCP_SERIAL_DRIVER_FRAME_TYPE_CANAL_TIMESTAMP:
    case VSCP_SERIAL_DRIVER_FRAME_TYPE_MULTI_FRAME_CANAL:
    case VSCP_SERIAL_DRIVER_FRAME_TYPE_MULTI_FRAME_CANAL_TIMESTAMP: {
      uint16_t pos = 0;
      vscp_can4vscp_canal_msg_t msg;
      while (1 == vscp_can4vscp_get_canal_msg(&frame, &pos, &msg)) {
        // msg.id, msg.timestamp, msg.sizeData, msg.data
      }
      break;
    }

    case VSCP_SERIAL_DRIVER_FRAME_TYPE_COMMAND_REPLY: {
      uint8_t code, command;
      if (VSCP_CAN4VSCP_OK == vscp_can4vscp_parse_command_reply(&frame, &code, &command)) {
        // code == VSCP_CAN4VSCP_REPLY_OK on success; frame.seq is the
        // sequence number of the command
      }
      break;
    }

    case VSCP_SERIAL_DRIVER_FRAME_TYPE_ACK:
    case VSCP_SERIAL_DRIVER_FRAME_TYPE_NACK:
      // frame.seq is the frame that was answered
      break;
  }
}
```

`vscp_can4vscp_decoder_feed` returns `VSCP_CAN4VSCP_DECODER_OVERFLOW` or
`VSCP_CAN4VSCP_DECODER_FRAMING` when it drops a frame, and counts frames,
overflows and framing errors in the decoder. The frame stays in the buffer
until the next byte is fed. `frame.payload` points into that buffer, and
`frame.lenPayload` is never larger than what was received, whatever the
header says.

### Other functions

| Function | Purpose |
|---|---|
| `vscp_can4vscp_parse_caps` | read a capabilities response (both the four and the two byte layout) |
| `vscp_can4vscp_check_crc` | check the CRC of a destuffed frame |
| `vscp_can4vscp_add_escaped` | write one byte with stuffing and update a running CRC |
| `vscp_can4vscp_decoder_reset` | drop a partly received frame, for example after a baud rate change |
| `vscp_can4vscp_baudrate_from_code`, `vscp_can4vscp_code_from_baudrate` | baud rate code conversion |
| `vscp_can4vscp_frame_type_name` | frame type name for logging |

## Tests

`tests/can4vscp-serial` holds the unit tests. They check every builder
against an independent reference implementation of the stuffing and the
CRC, and test the decoder and parsers with noise, bad escapes, overflows,
truncated payloads and bad CRCs.

```sh
cmake -S tests/can4vscp-serial -B build-can4vscp
cmake --build build-can4vscp
./build-can4vscp/unittest_can4vscp_serial
```

The test is also part of the combined test build in `tests/`.
