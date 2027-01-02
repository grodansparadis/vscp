# Changes in vscp

Every change that goes into a release is listed here, newest release first.
Add each change under **Unreleased** when it is made. When a release is
tagged, rename **Unreleased** to the version and date, and start a new
**Unreleased** section above it.

## Unreleased

- `vscp_makeTimeStamp()` returned neither microseconds nor any one unit: on Linux it added the seconds times 1000 (milliseconds) to the nanoseconds divided by 1000 (microseconds), on Windows it returned seconds. It now returns the low 32 bits of the microseconds since the epoch, the wrapping microsecond counter of the event timestamp, on both, and 0 if the clock cannot be read (the timespec was used uninitialised)
- `vscpdatetime`: a date outside the nanosecond timestamp's range (about 1678 to 2261) overflowed `seconds * 1e9` (undefined behaviour, e.g. `set(9999, ...)`), and milliseconds of 4295 or more were cut to 32 bits. `set()`, `setDate()`, `setTime()`, `setYear()` and the other setters now return false and leave the time unchanged for such a date, for a failed `timegm()` and for milliseconds of 1000 or more
- JSON to event (`vscp_convertJSONToEvent()`, `vscp_convertJSONToEventEx()`): every data element must be an integer 0-255; a float was converted straight to `uint8_t` (undefined behaviour for e.g. `1e300`) and 256 or -1 silently wrapped. Such data, and a `datetime` before 1970 (no unsigned nanosecond timestamp), now make the conversion fail
- CANAL JSON messages (`vscplevel2device.cpp`, `vscpcanaldeviceif.cpp`): the data array was always read as 8 bytes, past the end of a shorter array, and `sizeData` was taken from an unrelated event. The array's own bytes (at most 8, each 0-255) are used

- Docs: the repository appendix links the manuals of pyvscpudp, pyvscpmulticast, pyvscpws1 and pyvscpws2, now on PyPI
- Docs: link to the documentation at the top of the README
- Dates in events read from JSON and XML were one month late: `vscp_parseISOCombined()` stored the month 1-12 in `tm_mon`, which counts from 0, so `2026-01-02T03:04:05Z` became February 2 in every event made by `vscp_convertJSONToEvent()`, `vscp_convertJSONToEventEx()`, `vscp_convertXMLToEvent()`, `vscp_convertXMLToEventEx()` and the string conversion. The tests that expected the wrong month are corrected, and tests in tests/vscphelper check the exact times now
- JSON to event: the legacy key `vscpObId` is read, as `vscpHead`, `vscpClass` and the other legacy keys are (only `obid` was)
- MQTT client (`vscpClientMqtt`): the libmosquitto connection object was never freed (no `mosquitto_destroy`), and each `connect()` made a new one, so every connect leaked one. `disconnect()` now frees it, `connect()` frees one left by an earlier connect, and the destructor always disconnects. `disconnect()` without a connection (never connected, or called twice) does nothing and no longer logs "mosquitto_disconnect failed" / "mosquitto_loop_stop failed". `disconnect()` no longer joins a worker thread that was never started (undefined behaviour when both event callbacks were set). Tests in tests/vscp-client-mqtt with a small fake broker
- VSCP bootloader uploader (`CBootDevice_VSCP`, used by the VSCP Works bootloader wizard): `deviceReboot()` returned success without sending anything, so a node was never told to use the new image (a resident loader never committed it, a bridge never programmed its target). It now sends ACTIVATE NEW IMAGE (CLASS1.PROTOCOL, 22) with the activation CRC, the sum of the CRCs of the programmed blocks (`getActivationCrc()`), and waits for its ACK; an unanswered ACTIVATE is sent once more (a node answers a repeated ACTIVATE again), a NACK gives `VSCP_ERROR_NACK`. `deviceInit()` sends ENTER BOOT LOADER a second time when the first gets no answer (an application that resets into its loader without answering). Fixed in the same class: a Level I NACK was returned as success; Level I answers were matched against the last byte of the node GUID and not its nickname, so nodes whose GUID does not end in the nickname never got an answer through; a missing status callback threw in `deviceLoad()`; the response wait is in milliseconds and sleeps between polls (it spun with a one second resolution). New `setEnterTimeout()`, `setProgramTimeout()` (default 10 s) and `setActivateTimeout()` (default 60 s, a bridge answers after programming its target). Tests in tests/bootdevice-vscp with a simulated node
- `vscp_convertFloatToNormalizedEventData()` (normalized integer coding of CLASS1.MEASUREMENT and others) coded negative values wrong: it cast the scaled value to `uint64_t`, which is undefined for a negative number (the call failed on x86 and gave 0 on ARM). It also took the number of decimals from `%g`, so values printed with an exponent were wrong (2e-05 gave 0, 1.5e-05 the wrong number of decimals), and positive values needing all bits of the integer were read back as negative (215 was sent as one byte, 0xD7 = -41). Values are now coded as a signed integer of one to six bytes, MSB first, with up to seven significant digits, and an exponent that moves the decimal point up to 31 steps left or right; NaN and infinity are refused. Tests in tests/vscphelper
- Docs: install with apt from the VSCP apt repository, https://apt.vscp.org
- README: install with apt from the VSCP apt repository, https://apt.vscp.org
- TCP/IP interface list (`VscpRemoteTcpIf::doCmdInterfaceList()`, `vscpClientTcp::getinterfaces()`): every reply line but "+OK" was taken as an interface, so the "1 rows" count line servers send first became an interface too (VSCP Works showed it as a broken entry). Only interface rows ("id,type,GUID,name") are kept now (`VscpRemoteTcpIf::isInterfaceRow()`, tested)
- MDF parser, firmware entries: `targetcode`, `version_major`, `version_minor`, `version_patch` and `size` were each checked as a number and as a string, so a valid value always gave a warning ("No firmware target code" and so on). Each is read once, as a number or a numeric string, and warns only when missing
- MDF download (`CMDF::downLoadMDF()`): a location without a scheme was refused ("Unsupported URL scheme"), but nodes store it that way (standard registers 0xE0-0xFF, at most 32 characters, "http://" not included), so VSCP Works could not load the MDF of a node. A location without a scheme is fetched over http again; schemes other than http and https are still refused. Tests added
- TCP/IP client (`vscpClientTcp`): with two connections (`bpoll` off) and a receive callback set, `receive()`, `receiveBlocking()` and `getcount()` never saw an event: the worker queues events only when no callback is set, and since 2026-11-11 these functions read only that queue. Register reads that wait for the answer with `receive()` (`vscp_readLevel2RegisterBlock()` and the other register functions) timed out, so the VSCP Works node configuration could read no registers over TCP/IP ("Failed to init standard registers rv=32"). With a callback set they now ask the server on the main connection again, as before; the server keeps a queue for each connection
- New `vscp-can4vscp-serial.h/.cpp` (src/vscp/common, in `vscp_util`): the host side of the CAN4VSCP serial protocol, moved out of the vscpl1drv-can4vscp driver. Frame building with byte stuffing and CRC, an incremental decoder for the received byte stream, parsers for CAN frames (single, multi, timestamped), command replies and capabilities (both the four and the two byte form), baud rate codes and frame type names. No I/O and no global state. Protocol and API in docs/vscp-can4vscp-serial.md, tests in tests/can4vscp-serial

## v26.12.1.3 - 2026-12-01

- tools/update_docs_metadata.py counts the commits of the month from 00:00 on the 1st. `git rev-list --since=YYYY-MM-01` reads a date alone as that date at the current time of day, so commits of the 1st made before that time were not counted (the version number was too low) and on the 1st the metadata workflow failed with "A valid Git commit count is required"
- `vscp_getMeasurementZone()`/`vscp_getMeasurementZoneEx()` gave the subzone (data byte 2) as the zone of CLASS2.MEASUREMENT_STR (1040) and CLASS2.MEASUREMENT_FLOAT (1060); the data is index, zone, subzone, unit, so the zone is byte 1. This also corrects `"zone"` in the JSON measurement block of the MQTT client. Test in tests/vscphelper
- Removed tests/vscphelper/test_vscphelper, a compiled test program committed in 2018 (the test is built as unittest_vscphelper); it is ignored now
- TCP client (`vscpClientTcp`) can keep its line open, off by default: `setReconnect()` reconnects automatically with backoff (linear or exponential, `delay` to `delay-max` seconds) when the line is lost, in every connection mode. While it is down `send()` queues events (at most 1000) and sends them in order after the reconnect; a `setfilter()` server filter is sent again. `setKeepAlive()` enables OS TCP keepalive on the sockets (also `VscpRemoteTcpIf::setKeepAlive()`). JSON: `"keepalive"` and `"reconnect": {"enable", "delay", "delay-max", "exponential-backoff"}`, as for the MQTT client. Tests in tests/tcpiptls (the test server can drop a user's connections and refuse logins) and tests/vscp-client-tcp
- Level II register access (CLASS2.PROTOCOL read/write register, 1024/1-3) for configuring Level II nodes: `vscp_readLevel2Register()`, `vscp_writeLevel2Register()`, `vscp_readLevel2RegisterBlock()` (requests of at most 128 registers; responses split by the node are collected, responses from other GUIDs are ignored) and `vscp_writeLevel2RegisterBlock()` (registers next to each other in one request of at most 100; registers that read back with another value are left in the map and give `VSCP_ERROR_WRITE_ERROR`). `CStandardRegisters::initLevel2()` reads the standard registers at 0xffffff80, `CUserRegisters::initLevel2()` reads the registers an MDF uses (registers, decision matrix, remote variables) at their offset. Tests in tests/register-level2 use a simulated node; also tested against a Level II node (Olimex STM32-P107 Blinky) over the link protocol
- Remote variables of type date and time follow the register abstraction model (issue #331): date is passed as `dd-mm-yyyy` and stored in four registers `yy yy mm dd` (16-bit year, MSB first; it was three registers), time as `hh:mm:ss` in three registers `hh mm ss`. Reading them read past the end of the register buffer (bytes 0, 2 and 4 of a three byte buffer); a date was written with `:` as separator so a read date could not be written back. Invalid values now give `VSCP_ERROR_PARAMETER` instead of being ignored. Tests in tests/mdfparser
- `CUserRegisters::putReg()` creates a page that does not exist yet, as its comment says (it used a null page pointer)
- Measurement units: new `vscp_convertMeasurementUnit()`, `vscp_getMeasurementUnitInfo()` and `vscp_convertMeasurement()`/`vscp_convertMeasurementEx()` in vscphelper convert measurement values between units for all measurement classes (CLASS1.MEASUREMENT, X1-X4, MEASUREMENT32/64, MEASUREZONE, SETVALUEZONE, the Level II variants, MEASUREMENT_STR and MEASUREMENT_FLOAT). They use the generated unit table `vscp-units.h` (scale and offset per unit, from vscp-classes `make_vscphelper_units.py`). Units that can not be converted (latitude/longitude, ppm/percent, ...) give `VSCP_ERROR_NOT_SUPPORTED`
- Measurement units, expression based alternative: new `vscpunitexpr.h/.cpp` with `CVscpUnitExpressions` (loads `vscp-units.json` or `vscp-hashtypeevents.json` at runtime and evaluates the conversion expressions) and `vscp_evalUnitExpression()` (numbers, `+ - * /`, unary minus, parentheses, `{{{val}}}`; locale independent). Tests in tests/vscpunits check both solutions against each other for every pair of units
- Fixed byte order of floating point measurement values, which must be MSB first (the specification: all numbers in an event are big endian): `vscp_convertFloatToFloatEventData()` (and so `vscp_makeFloatMeasurementEvent()`) wrote the float in host byte order, which `vscp_getMeasurementAsString()`/`vscp_getMeasurementAsDouble()` could not read back; `vscp_getMeasurementAsString()` read CLASS1.MEASUREMENT32/64 (and the Level II variants) and `vscp_getMeasurementFloat64AsString()` read the value in host byte order
- TCP/IP client: polling an empty receive queue (`RETR`) returned at once instead of after the response timeout. The server answers `-OK - No event(s) available`, which is neither `+OK` nor `+ERR`, so every poll of an empty queue waited the full timeout (2 s) while holding the connection, and polling clients such as VSCP Works got about one poll per 2 s; now one poll takes a round trip (6 ms on a local node). The TCP transport test checks the time
- MDF: loading and saving no longer loses data. `save_xml()` and `save_json()` are rewritten and write everything the parsers read; an MDF saved in either format and loaded again gives the same model (new round-trip tests cover every test fixture)
- MDF: spanned decision matrix and block registers are saved once with their span instead of once per expanded register; their alternating colours, action and event descriptions, event data value lists and string sizes are saved too. Colours are written as `0x...` (bare hex was read back as 0)
- MDF: the XML parser reads `<state>`, and expanded registers are named `<name> - DM n` / `<name> - BLOCK n` by both parsers (the XML parser left the first one with its plain name)
- MDF: the XML parser no longer lowercases names, defaults and other values; values keep the case they have in the file. `undef` in any case is read as `UNDEF`, which `getDefault()` and VSCP Works test for
- MDF: when an attribute is missing, the JSON parser uses the same defaults as the XML parser (it set its own, and wrote 255 into a bit's `min` when `max` was missing). For JSON files this changes register `max` to 255 and bit `default` to 0
- MDF: the JSON parser reads `files` written as a list, the `path`/`md5`/`language` aliases, the module `level`, event data `offset`, setup `version` and numeric action parameter `max`; the XML parser reads setup `version` and the `md5`/`language` aliases
- MDF: module level is 1 or 2 in both XML and JSON files, as in the specification
- MDF: `getAccessStr()` returned `w` for read only and `r` for write only (registers, bits, remote variables); `getDefault()` reads `0b...` values; `CMDF_Firmware::getFormat()` returns the format as written instead of uppercased
- MDF: `parseMDF()` (and `parseMDF_XML()`/`parseMDF_JSON()`) parse into a new object and only replace the content when the whole file was read. A file that fails to load leaves the loaded MDF as it was (it used to be cleared, or half filled). `getLastError()` tells what went wrong
- MDF: `save()` writes a temporary file in the same folder, flushes it to disk, reads it back and compares it with the MDF in memory, and only then renames it over the file. A failure never leaves the old file empty or half written, and a file that would not read back the same is not written (`VSCP_ERROR_VERIFY`, new). File permissions are kept. `save(path, format, false)` skips the check. An unknown format is an error (it returned success)
- MDF: new `toXmlString()`/`toJsonString()` (what `save()` writes; `toJsonString()` can be used to compare MDF content), `swapContent()`, `getLastError()`, `getRedirectUrl()`/`setRedirectUrl()`
- MDF: everything in the MDF specification is read from both XML and JSON files and written back (new `spec_full`, `spec_variants` and `spec_embedded` test fixtures):
  - XML: telephone/fax/email/web `infourl`, the `<dmatrix level= start-page= start-offset= rowcnt= rowsize=>` attribute form, event `dir`, `version_major`/`version_minor`/`version_subminor` for pictures, videos, manuals and setups, `<vscp><redirect mdf-path="..."/>`, `access="readwrite"` and other spellings, `acess` (spelling in the specification examples)
  - JSON: keys in other letter case (`Region`, `Name` ...), `event` (for `events`), `rowcnt`, `dir`, `version_subminor`, a module name given as a language object; event class/type `"-"` (all) and other strings made the whole file fail to load; numeric remote variable defaults lost sign and decimals
  - Both: a remote variable embedded in a register (the register gives what it does not set), event data without an offset (the position is used), remote variable `min`/`max` (new), versions of pictures, videos and manuals (new). A JSON redirect file with module content keeps the content; `load()` follows redirects
- MDF: bit `min`/`max` were masked with the bit position mask (a bit field at position 3 with `max="7"` got `max` 0, and the result depended on the order of the attributes). A bit without `max` gets the largest value its width allows
- MDF: the defaults of the specification are used when a value is missing: event priority 3, buffer size 8, access read/write for unknown access text (it gave no access)
- MDF: text spread over several lines in an XML file is joined with a space (the last word of a line was glued to the first word of the next). Tab, newline and carriage return in attributes are written as character references so they are not turned into spaces
- MDF: an expanded DMATRIX1/BLOCK register that is changed, renamed or deleted (in VSCP Works) is saved: the group is only written back as one register when all its registers are unchanged, otherwise each register is written on its own. Registers remember their position in the group (`getSpanIndex()`, new). A span of one is no longer renamed `<name> - BLOCK 0`, and a span over 4096 is kept as one register (it was cut to 256)
- MDF: an XML file that is not an MDF (an HTML error page, other XML) is an error; `clearStorage()` also clears copyright, redirect and manufacturer; `CMDF_Event::getClass()` returns `int` (-1 for all classes, it returned 65535); class/type -1 is written as `-`
- tests/mdfparser: builds standalone (`mkdir build && cd build && cmake ..`)
- tests/mdfparser: typos in the simple_*.json fixtures fixed (`Region`, `<description`, `version_spatch`, `parm`), so those values are read and tested
- tests/mdfparser: the obsolete `rowpos`, decision matrix `indexed`, `<reg index=>` and `<abstraction id=>` attributes are removed from the fixtures; they are not part of the MDF format and were never read

## V26.11.15.122 - 26-11-15

- MQTT client: TLS settings in the `tls` object (`cafile`, `capath`, `certfile`, `keyfile`, ...) and `mqtt-options` are read again; they were type checked against the wrong JSON object and ignored, which turned TLS off
- MQTT client: a subscription with a `format` no longer makes the configuration fail (it read the non-existent `subscribe-format` key)
- MQTT client: no warnings for server-only TLS without a client certificate, or for a disconnect the client asked for
- SocketCAN client: received events get the priority and hard coded bit from the CAN id
- `vscp_scanForDevices`: through an interface GUID the "who is there" event had the GUID over the node byte; also accepts CLASS2.LEVEL1.PROTOCOL answers
- `CStandardRegisters::getMDF`: the 32 character MDF URL is always zero terminated
- JSON events: `timestamp_ns` above 2^63 is parsed (it was read as a signed number and dropped)
- Binary TCP client (`VscpRemoteTcpIf`, `vscpClientTcp`) uses the stream prefix from the specification, `[0x55][version:3 | length:13]`, instead of a two byte length, and resyncs on the sync byte. Raw binary frames are limited to 8191 bytes. Servers using the old framing must be updated
- Make Comm build on macOS (afb70e10f)
- Stop Comm from closing fd 0 (947b825b3)
- Add a source code guide for developers (a6ebb32d7)
- Add mdfparser test for the blink JSON MDF (842ad0b0f)
- Resolve outstanding TODOs and fix related bugs (201fc990a)
- Fix register read/write helpers sending random GUIDs (fa44d1cf5)
- Implement the ws1 and ws2 websocket clients (836af1c62)
- Version now clears path on month boundaries (7247b51c3)
- Make the receive filters work in the CANAL, SocketCAN and MQTT clients (7609ef1ad)
- Add a working VSCP Level II driver client (4540d6d89)
- Add authenticated encryption (AES + HMAC-SHA-256) to TCP binary mode (b32488969)
- Store CLASS2.MEASUREMENT_FLOAT double MSB first as in the specification (3cf1713bc)
- Fix memory, logic and security problems in MDF handling (ebcd5dac2)
- Fix memory and security problems in vscphelper (b773d2ad9)
- Fix memory and security problems in VscpRemoteTcpIf (2ef635981)
- Fix memory and security problems in VSCP clients (c70893437)
- Add CAN FD support to CANAL, backward compatible with CANAL 1.0.6 (db8d34acb)
- Fix SocketCAN client crash when destroyed without connecting (c95c34477)
- docs: add appendix listing all VSCP repositories (371302eec)
- Isolate metadata tests from the release revision (04dd4daff)
- Initial plan (f4336c264)
- Updated version (7237c887a)

## v26.11.0.3948 - 2026-11-05

- Restore authenticated datagram test helpers (32b5a83f4)
- Initial plan (e4fc632a8)
- HMAC added to UDP and Multicast (f36c2425f)
- Implemented opt-in HMAC-authenticated frames for the UDP and multicast clients. (784c9f9ab)
- Added binary mode support (78019f01b)
- Implemented opt-in single-channel support Fix #296 (1c4bba119)
- Single channel implemented Fixes #296 (f74c7b541)
- Added missing headers (0af1c946d)
- Added file docs (7b697c8ba)
- Added tests (b03af2449)
- Added debug (d4559a4da)
- Commented uncommented methods (52402d003)
- Added private sunchronious opt-in logger (9e2d8f458)
- Fixed spelling (836c1f7cf)
- Version updated on update (b1916ef34)
- Added test info (dd73192c4)
- Added missing files (ae78c078c)
- Initial plan (d6beda80d)
- IPv6 support for UDP/Multicast (3adff51e6)
- Added missing tests (dfc0ea80c)
- Removed multicast server stub. (776339221)
- Mongoose deps. removed to preserve MIT license (d47471df0)
- Fix Windows pthread include order in clients (614c9276a)
- Fix Windows pthread header collision in TCP interface build (019597048)
- Initial plan (25ff39f8f)
- Fix missing Windows HANDLE definition in common helpers (e50f1f043)
- Initial plan (c9a5c0c9b)
- Initial plan (80e9f5bcd)
- Added untracked files (041a6b5ab)
- Fixed deprecated Expat 2.9+ code (79cd17a25)
- git modules removed (319a01d41)
- Cleaned up legacy junk (a8168dafa)
- sockettcp.c/.h is now retired (41162fc88)
- Added semaphore code for windows (db1d0d7a3)
- Add authenticated frame interoperability vector and usage documentation (0e81ad899)
- Fix documented helper test executable path (16c0c807c)
- Add version 1 binary frames with HMAC-SHA-256 authentication (bc3130a7f)
- Validate frame CRC without lookup-table initialization (d992843ed)
- Align frame crypto with binary protocol encoding (98e97662a)
- Adding alternative encode/decode binary frame code for test (64a69395f)
- Add binary TCP client mode and frame transport (148786512)
- Fix Windows max macro compilation (875810526)
- Address encrypted frame review feedback (df464840c)
- Use PKCS#7 padding for encrypted frames (36df0df54)
- Remove committed CMake build artifacts causing Linux CI failure (eba81a4de)
- Initial plan (f3f8e3732)
- Fixed buf in vscp_copyEvent (6db144eb6)
- Added missing files (1f8d0f2e1)
- All tests work (a855ad93f)
- Version schema is year, month, patch (c4cf5b91d)
- ...and 25 earlier commits (see `git log`)
