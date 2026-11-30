# VSCP library reference

This project builds a set of static and shared libraries for the VSCP protocol stack. The library names are generated in the root build tree as `.so` files on Linux, `.dylib` files on macOS, and `.dll` files on Windows.

Typical project setup:

```cmake
cmake_minimum_required(VERSION 3.16)
project(myapp LANGUAGES CXX)

add_subdirectory(external/vscp)

add_executable(myapp main.cpp)
target_link_libraries(myapp PRIVATE vscp_guid vscp_core vscp_client_tcp)
```

A minimal C++ example:

```cpp
#include <vscp/guid.h>
#include <iostream>

int main() {
    cguid id("FF:EE:DD:CC:BB:AA:99:88:77:66:55:44:33:22:11:00");
    std::cout << id.getAsString() << '\n';
    return 0;
}
```

## Library list

| Library | Purpose |
| --- | --- |
| vscp_util | Shared helper functions and crypto utilities |
| vscp_guid | GUID storage, conversion and comparison |
| vscp_guidparser | GUID string parsing helpers |
| vscp_mdf | MDF parser and metadata handling |
| vscp_core | Core protocol and event helpers |
| vscp_client_base | Common client infrastructure |
| vscp_client_canal | CANal client support |
| vscp_client_level2 | VSCP Level II driver (vscpl2drv-*) client support |
| vscp_client_tcp | TCP client support |
| vscp_client_udp | UDP client support |
| vscp_client_ws1 | WebSocket client support (version 1) |
| vscp_client_ws2 | WebSocket client support (version 2) |
| vscp_client_multicast | Multicast client support |
| vscp_client_mqtt | MQTT client support |
| vscp_client_socketcan | Linux SocketCAN client support |
| vscp_common | Aggregated common stack library |
| vscp_all | Single all-in-one aggregate shared library |

---

## Helper and TCP logging

`vscp_util` contains the private, synchronous logger used by `vscphelper.cpp`,
inline functions in `vscphelper.h`, and `VscpRemoteTcpIf` in `vscp_core`.
Both libraries export the configuration API and share the same logging state.
Before configuration, errors go to stderr and debug tracing is disabled.
Applications can configure independent stderr and rotating-file thresholds
through the C-compatible `vscphelperlogging.h` interface without including or
linking spdlog themselves:

```c
#include <vscp.h>
#include <vscphelperlogging.h>

int result = vscphelper_configureLogging(
    VSCP_HELPER_LOG_LEVEL_WARN, VSCP_HELPER_LOG_LEVEL_DEBUG,
    "/path/owned/by/application/vscp.log", 5u * 1024u * 1024u, 3);
if (result != VSCP_ERROR_SUCCESS) {
    /* vscphelper_getLastLoggingError() describes the failure. */
}
```

Use `VSCP_HELPER_LOG_LEVEL_OFF` to disable either sink, and
`vscphelper_flushLogging()` or `vscphelper_disableLogging()` to flush or disable
both sinks. Logging and configuration are thread-safe. File rotation keeps the
requested number of archives in addition to the active file; a single message
may exceed the rotation size. File logging requires a nonempty path, positive
size, and 1 through 200000 archives. Failures are reported to stderr and through
the thread-local `vscphelper_getLastLoggingError()` result. Do not unload the
library while it is in use, or share a rotating file between processes.

Debug logging traces function entry and routine receive timeouts; failures are
logged at error level. Normal false predicate results and empty or timed-out
receive polls are not logged as errors. In particular, the TCP `RETR` response
`-OK - No event(s) available` is logged at debug level without changing the
legacy receive return codes. Function traces do not include arguments,
credentials, responses, or event payloads. Some transport errors do include
hostnames, TLS file paths, and operating-system error codes; protect log files
accordingly.

The logger does not alter spdlog's global default or registry and passes no
spdlog types through its C interface. Libraries linked to the same `vscp_util`
share its configuration; a separately built copy has its own state. Standalone
consumers of the inline helpers must link `vscp_util` or define
`VSCP_DISABLE_HELPER_LOGGING` consistently in their translation units. With
that opt-out, helper debug tracing is disabled and helper errors are reported
to stderr. Direct builds of the TCP source must also define
`VSCP_ENABLE_HELPER_LOGGING` and link the logger to enable its debug tracing
and route its diagnostics through the shared logger.
The optional `test_core_logging_host_compat` test can be enabled by setting
`VSCP_TEST_HOST_SPDLOG_INCLUDE_DIR` to headers for a different spdlog version.
See [Logging design](logging-design.md) for why VSCP uses this approach.

## TCP client transport and TLS

`VscpRemoteTcpIf` (and `vscpClientTcp`, which uses it) communicates through
native POSIX sockets or Windows Winsock. TLS uses the existing OpenSSL dependency.

The synchronous command API is unchanged. `tcp://host:port` and `host:port`
select plain TCP; `stcp://host:port` selects TLS. `enableTLS(true)` forces TLS,
`enableTLS(false)` forces plain TCP, and `setTLSAutoSelect()` restores selection
by prefix. Hostname resolution and TLS handshake time are included in the
connection timeout. Except for the single-channel text and binary modes
described below, use a client from only one thread at a time. Connection
objects are non-copyable.

When a hostname resolves to multiple addresses, connection attempts are
staggered so that a stalled address does not block the others.

If a system DNS lookup outlasts the timeout, it can finish in the background;
unloading the library waits for outstanding lookups to finish.

The former public `VscpRemoteTcpIf::m_conn` Mongoose pointer has been removed.
Consumers using that member must migrate to the client API, and applications
using the C++ library should be rebuilt for the changed class layout.
The `vscp_mongoose` CMake target is no longer provided.
The unbuilt legacy multicast server's `receiveFrame` and `sendFrame` stubs were
also removed.

```cpp
VscpRemoteTcpIf client;
client.setTLSOptions(true, "/etc/vscp/ca.pem");
int result = client.doCmdOpen("stcp://daemon.example.org:9598", "admin", "secret");
```

Certificate and hostname verification are **on by default** for TLS, including
`stcp://` endpoints. Use `setTLSOptions(true, ...)` to configure a private CA
file and/or directory. With neither CA option set,
OpenSSL's default trust paths (including `SSL_CERT_FILE`/`SSL_CERT_DIR`) are
used. Certificate directories contain PEM certificates. Client certificate
and private-key paths enable mutual TLS; encrypted PEM keys use the supplied
key password. Invalid TLS configuration and failed verification return a
connection error; they never fall back to plain TCP.

This intentionally changes the previous unverified TLS default. Deployments
using private or self-signed certificates must configure their CA trust.
Disabling verification requires an explicit `setTLSOptions(false, ...)` (or
`"bverifypeer": false` in `vscpClientTcp` configuration) and is strongly
discouraged outside controlled tests: it permits credential theft by an
on-path attacker. Plain TCP selection is unchanged.

TLS verifies names as DNS hostnames. Use the certificate's DNS hostname for
verified TLS, rather than an IP-address endpoint.
Verified TLS supplies the hostname for SNI and verification. The explicitly
insecure opt-out omits hostname/SNI.

Local integration tests generate temporary certificates and exercise actual
TCP and TLS connections, including mutual TLS and verification failures:

```sh
cmake -S . -B build -DVSCP_BUILD_TESTS=ON
cmake --build build --target test_tcp_transport
```

These tests require Python 3 and the `openssl` command.

### Single-channel TCP receive loop

`vscpClientTcp` offers three text-mode connection choices:

| Mode | Configuration | Connections | Event reception |
| --- | --- | --- | --- |
| Default | `init(..., false)` | Two | Receive loop on a separate connection |
| Polling | `init(..., true)` | One | Polls for events |
| Single-channel receive loop | `init(..., false)` and `setSingleChannelReceiveLoop(true)` | One | Receives events asynchronously while sending commands |

The new mode is opt-in. Configure it, TLS settings, timeouts, and callbacks
before connecting. The receive-loop option cannot be combined with polling:
conflicting `init`, setter, or JSON settings are rejected. Disconnect before
changing the mode or other connection configuration. Applications must rebuild
against the changed C++ class layouts.

```cpp
#include <vscp-client-tcp.h>

int main()
{
    vscpClientTcp client;
    client.setTLSOptions(true, "/etc/vscp/ca.pem");
    client.setResponseTimeout(2000);
    if (client.init("stcp://daemon.example.org:9598", "user", "password", false) != VSCP_ERROR_SUCCESS ||
        client.setSingleChannelReceiveLoop() != VSCP_ERROR_SUCCESS ||
        client.connect() != VSCP_ERROR_SUCCESS) {
        return 1;
    }

    vscpEventEx outgoing = {};
    outgoing.vscp_class = 10;
    outgoing.vscp_type = 6;
    int sendResult = client.send(outgoing);

    vscpEventEx incoming = {};
    int receiveResult = client.receiveBlocking(incoming, 1000);
    // An incoming event is not necessarily an echo of the event just sent.
    int disconnectResult = client.disconnect();
    return (sendResult == VSCP_ERROR_SUCCESS &&
            (receiveResult == VSCP_ERROR_SUCCESS || receiveResult == VSCP_ERROR_TIMEOUT) &&
            disconnectResult == VSCP_ERROR_SUCCESS) ? 0 : 1;
}
```

The equivalent JSON settings can be passed to `initFromJson()` and are
preserved by `getConfigAsJson()`:

```json
{
  "host": "stcp://daemon.example.org:9598",
  "user": "user",
  "password": "password",
  "bpoll": false,
  "single-channel": true,
  "bverifypeer": true,
  "cafile": "/etc/vscp/ca.pem"
}
```

The server must support `CHID`, `RCVLOOP`, and commands during the receive
loop. In particular, command success replies must contain more than bare
`+OK`, for example `+OK - Success`: bare `+OK` is indistinguishable from a
receive-loop keepalive and is ignored. A command that receives no
unambiguous reply before the response timeout fails and closes the
connection to avoid matching a later reply to the wrong command. Call
`disconnect()` before reconnecting. Use the default mode or polling with a
server that cannot meet these requirements.

In this mode `send()` may run concurrently with queued receives and may also
be called from a receive callback; concurrent sends are serialized. Register
callbacks before connecting and do not change callback registration or other
connection configuration concurrently. Callbacks can begin before
`connect()` returns and run on the client's receive worker: keep them short,
and do not disconnect or destroy the client from a callback. `disconnect()`
called there returns `VSCP_ERROR_NOT_SUPPORTED`.
Registering or replacing a callback while this mode is active also returns
`VSCP_ERROR_NOT_SUPPORTED`; do not change callback activation flags while it
is running. Callbacks must not throw; a `std::exception` escaping a callback
stops the worker and is logged.
The shared interface returned by `getTcpReceive()` is for inspection only
while the client is running; direct operations can interfere with the reader.

With no callback active, `receive()` takes an event from a local queue and
returns `VSCP_ERROR_RCV_EMPTY` when it is empty. `receiveBlocking()` waits
for the supplied number of milliseconds, returns `VSCP_ERROR_TIMEOUT` on
expiry, and rejects negative timeouts. Both return
`VSCP_ERROR_NOT_SUPPORTED` while either callback is active. Events delivered
to callbacks are not queued. For `vscpEvent` receives, initialize the event
and release its data with `vscp_deleteEvent()` before reusing it.

`setfilter()` applies a local filter to future events; it does not change the
server-side filter. `getcount()` reports events already transferred to the
local queue, not events still in transit or buffered by the server, and
returns `VSCP_ERROR_OVERRUN` if the count cannot fit in `uint16_t`. The
queue is not bounded, so applications should consume events promptly.
An incoming event with more than `VSCP_MAX_DATA` (512) data bytes is
rejected and stops the receive worker with a read error.
`clear()` sends `CLRA` and discards locally buffered events after the server
acknowledges it; events arriving concurrently may also be discarded and
callbacks already in progress are not cancelled.

Only `SEND`, `NOOP`, `CLRA`, and `QUITLOOP` are supported by the underlying
connection during this receive loop. The wrapper's `getversion()`,
`getinterfaces()`, and `getwcyd()` return `VSCP_ERROR_NOT_SUPPORTED` in
single-channel mode. These receive-loop command restrictions apply to text
mode; binary mode is described separately below.

### Binary TCP client mode

`vscpClientTcp` can use VSCP-GBP binary frames over TCP or TLS. It is
disabled by default, so existing text-mode applications retain their
behavior. Call `setBinaryMode(true)` while disconnected, or use the
`"binary-mode": true` JSON property. Configuration round-trips through
`getConfigAsJson()`. Rebuild applications against the updated class layout.

The existing connection choices also apply to binary mode:

| `bpoll` | `single-channel` | Connections | Binary reception |
| --- | --- | --- | --- |
| `false` | `false` | Two | `OPEN` on the receive connection; both connections are read |
| `false` | `true` | One | `OPEN` and full-duplex send/receive on the shared connection |
| `true` | `false` | One | The worker issues single-event `RETR` requests |

`bpoll` and `single-channel` cannot both be true. The server must support
text login and `CHID`, the text `BINARY` transition, and binary `OPEN` or
`RETR` as selected. It must use the **three-byte `[0x55][version:3 | length:13]`
stream prefix** from the VSCP-GBP specification, described in
[Binary TCP/IP client](vscpremotetcpif-binary.md#tcp-stream-framing). Binary `OPEN` must
receive a successful, CRC-valid response before `connect()` succeeds.
Binary `RETR` treats `VSCP_ERROR_RCV_EMPTY` as an ordinary empty poll.

```cpp
#include <vscp-client-tcp.h>

int main()
{
    vscpClientTcp client;
    client.setTLSOptions(true, "/etc/vscp/ca.pem");
    client.setResponseTimeout(2000);
    if (client.init("stcp://daemon.example.org:9598", "user", "password", false) != VSCP_ERROR_SUCCESS ||
        client.setSingleChannelReceiveLoop() != VSCP_ERROR_SUCCESS ||
        client.setBinaryMode() != VSCP_ERROR_SUCCESS ||
        client.connect() != VSCP_ERROR_SUCCESS) {
        return 1;
    }

    vscpEventEx outgoing = {};
    outgoing.vscp_class = 10;
    outgoing.vscp_type = 6;
    int sendResult = client.send(outgoing);
    vscpEventEx incoming = {};
    int receiveResult = client.receiveBlocking(incoming, 1000);
    // The incoming event is not necessarily an echo of outgoing.
    int disconnectResult = client.disconnect();
    return (sendResult == VSCP_ERROR_SUCCESS &&
            (receiveResult == VSCP_ERROR_SUCCESS || receiveResult == VSCP_ERROR_TIMEOUT) &&
            disconnectResult == VSCP_ERROR_SUCCESS) ? 0 : 1;
}
```

Equivalent JSON, suitable for `initFromJson()`:

```json
{
  "host": "stcp://daemon.example.org:9598",
  "user": "user",
  "password": "password",
  "bpoll": false,
  "single-channel": true,
  "binary-mode": true,
  "bverifypeer": true,
  "cafile": "/etc/vscp/ca.pem"
}
```

`send()` serializes unencrypted format-1 events and returns when they are
written, not when the peer confirms them. Unencrypted received format-0 and
format-1 events are size-checked and, unless disabled by the event header,
CRC-checked before delivery to the usual
`receive()`/`receiveBlocking()` APIs or callbacks. Asynchronous events are
confirmed automatically; a `RETR` reply already carries its own response.
Until a raw API is used, successful event confirmations are consumed
internally and a nonzero confirmation error stops the receiver. Once a raw
API is used, subsequent confirmations are placed in the raw queue, including
errors, for the application to inspect.

#### Authenticated encryption in binary mode

Binary mode can optionally encrypt and authenticate every record with
AES-CBC and HMAC-SHA-256 (the version 1 frames of the
[versioned binary frame helpers](vscpremotetcpif-binary.md#authenticated-binary-mode-over-tcp)).
Both peers must be configured with the same algorithm and keys:

```json
{
  "binary-mode": true,
  "binary-encryption": 3,
  "binary-key": "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f",
  "binary-hmac-key": "202122232425262728292a2b2c2d2e2f303132333435363738393a3b3c3d3e3f"
}
```

- `binary-encryption`: `0` off (default), `1` AES-128, `2` AES-192, `3` AES-256.
- `binary-key`: AES key in hex (32/48/64 digits for AES-128/192/256).
- `binary-hmac-key`: independent 32 byte HMAC key in hex (64 digits). It must
  differ from the AES key.
- Only with `"binary-mode": true`; otherwise the configuration is rejected.
  An invalid configuration leaves the client unchanged.
- Both connections (two-channel mode) use it. Events, commands, replies, event
  confirmations and raw frames are all authenticated; the raw API takes and
  returns plain frames.
- A record that does not authenticate, uses another algorithm, or comes from a
  peer that is not configured for it closes the connection. There is no
  fallback to unauthenticated frames.
- The login (`USER`/`PASS`) before `BINARY` is text; use TLS to protect it.
- The keys are included in `getConfigAsJson()`, like the password.

The underlying API is `VscpRemoteTcpIf::setBinaryAuthentication()`.

As in single-channel text mode, configure callbacks, TLS, and timeouts before
connecting. Callbacks run on receive workers, may begin before `connect()`
returns, and may call `send()`; callbacks are serialized in binary mode.
Changing callbacks while connected, calling `disconnect()` or `clear()` from
a callback, and destroying the client from a callback are unsupported.
Queued receives are unavailable when a callback is active. `setfilter()`
applies locally, and `getcount()` counts the local event queue. A successful
`clear()` sends binary `CLEAR` on the receive connection and removes events
already queued when the reply is processed. Events in flight or callbacks
already running can still be delivered. A timeout or invalid internal reply
stops the worker; call `disconnect()` before reconnecting. `getversion()`,
`getinterfaces()`, and `getwcyd()` return `VSCP_ERROR_NOT_SUPPORTED` in
binary mode.

#### Raw commands and encrypted frames

The binary wrapper has a separate raw queue. `sendBinaryFrame()` accepts a
complete VSCP-GBP frame without the TCP length prefix, and
`receiveBinaryFrame()` returns a frame without the prefix plus an optional
source channel. In two-connection mode, select `binary_channel::send` or
`binary_channel::receive` when sending. In one-connection modes both choices
refer to the same connection and received frames are tagged `send`.
Unencrypted events always go to the event API; commands, other replies, and
encrypted frames go to the raw queue. Raw frames are not decrypted or
CRC-validated by the wrapper.

```cpp
// client is connected in binary mode.
std::vector<uint8_t> command(5);
int result = vscp_writeCommandToFrame(command.data(), command.size(), 0x1234, nullptr, 0);
if (result == VSCP_ERROR_SUCCESS) {
    result = client.sendBinaryFrame(command, vscpClientTcp::binary_channel::send);
}
std::vector<uint8_t> frame;
vscpClientTcp::binary_channel source;
if (result == VSCP_ERROR_SUCCESS) {
    result = client.receiveBinaryFrame(frame, 1000, &source);
}
// On success, dispatch by source, frame type, and command code; the first
// raw frame is not necessarily this command's reply. Validate CRC and error
// fields, or decrypt encrypted frames, before using their contents.
```

Use the existing encryption helpers and agreed keys to encrypt and decrypt
raw frames; the wrapper does not manage keys. Encrypted commands are opaque,
so peers must return encrypted replies when a plaintext reply could otherwise
be confused with an internal `RETR` or `CLEAR` on the same connection.
Avoid raw commands that change the peer's binary/receive mode while the
wrapper owns the connection. A raw `RETR` or `CLEAR` conflicting with an
internal request on that channel returns `VSCP_ERROR_ALREADY_DEFINED`;
retry after the pending reply is received. Tracked raw commands require a
valid CRC and a reply within the configured response timeout; on timeout the
receiver stops and the client must disconnect before reconnecting. Raw
`CLEAR` does not clear the wrapper's local event queue; use `clear()` for
that. In polling mode, raw `RETR` requests for more than one event return
`VSCP_ERROR_NOT_SUPPORTED` because their replies cannot be distinguished
reliably from automatic polls.

`receiveBinaryFrame()` with zero timeout returns `VSCP_ERROR_RCV_EMPTY`
without waiting; positive timeouts return `VSCP_ERROR_TIMEOUT` on expiry.
Both local event and raw queues are unbounded: drain them promptly.
Using either raw API enables subsequent event-confirmation delivery to the
raw queue for the lifetime of the connection, even if the application stops
calling the raw API. The interface returned by `getTcpReceive()` is for
inspection only while connected; direct reads or writes would interfere with
the managed workers.

### Keeping the line open (reconnect and keepalive)

`vscpClientTcp` can keep its line open. Both options are off by default and
work in every connection mode (default, polling, single-channel, text and
binary). Set them before `connect()`.

**Reconnect with backoff.** `setReconnect(true, delay, delayMax,
exponentialBackoff)` starts a supervisor thread after a successful
`connect()`. When the line is lost it closes all connections of the client and
opens them again. The first attempt is made at once; then the wait between
attempts grows from `delay` to `delayMax` seconds, doubling with exponential
backoff (`delay`, `2*delay`, `4*delay`, ...) or growing by `delay` without it
(`delay`, `2*delay`, `3*delay`, ...). It starts from `delay` again after each
successful reconnect. The defaults are 2 s, 60 s and exponential.

- If the first `connect()` fails its error is returned and nothing is
  retried.
- While the line is down, `send()` queues the event (at most
  `VSCP_TCP_CLIENT_MAX_SEND_QUEUE`, 1000, then `VSCP_ERROR_TRM_FULL`) and
  returns `VSCP_ERROR_SUCCESS`. An event whose send fails because the line was
  lost is queued first. After the reconnect the queued events are sent, in
  order, before anything else; an event the server rejects then is logged and
  dropped. Other commands return `VSCP_ERROR_NOT_CONNECTED` while the line is
  down.
- A server-side filter set with `setfilter()` (default and polling mode) is
  sent again before the receive loop starts.
- `isConnected()` is false while the line is down, `isReconnecting()` is true
  and `getSendQueueCount()` gives the number of queued events.
- `disconnect()` stops the supervisor at once (also during a backoff wait) and
  drops events that are still queued.

**OS TCP keepalive.** `setKeepAlive(idle)` enables TCP keepalive on the
sockets: the operating system sends the first probe after `idle` seconds
without traffic, then one every `idle/3` seconds (at least 1), and reports the
connection broken after 3 unanswered probes. This keeps NAT and firewall state
for an idle line and lets a dead line be found without VSCP protocol traffic.
`VscpRemoteTcpIf::setKeepAlive()` sets it for a single interface. 0 (the
default) disables it.

```cpp
vscpClientTcp client;
client.init("tcp://daemon.example.org:9598", "user", "password", false);
client.setKeepAlive(30);             // Probe an idle line after 30 s
client.setReconnect(true, 2, 60);    // 2, 4, 8, ... 60 s between attempts
client.connect();
```

The same settings in JSON (`initFromJson()` / `getConfigAsJson()`), with the
names used by the MQTT client:

```json
{
  "keepalive": 30,
  "reconnect": {
    "enable": true,
    "delay": 2,
    "delay-max": 60,
    "exponential-backoff": true
  }
}
```

## UDP and multicast addressing

`vscpClientUdp` and `vscpClientMulticast` support IPv4 and IPv6 destinations.
The existing defaults remain IPv4 broadcast `255.255.255.255:33333` for UDP and
group `224.0.23.158:9598` for multicast. An IPv6 multicast group must be chosen
explicitly.

The JSON `ip` value accepts an IPv4 address or hostname, a bracketed IPv6
address with an optional port, or an unbracketed IPv6 literal without a port.
For example:

```json
{"ip":"udp://[2001:db8::1]:40000"}
{"ip":"fe80::1234%eth0","port":40000}
{"ip":"udp://[ff02::114%25eth0]:9598","interface":"eth0","ttl":1}
```

In a `udp://` URI, `%25` encodes the `%` introducing an IPv6 zone. Bare `%`
zone identifiers are also accepted, and `getConfigAsJson()` returns bracketed
IPv6 URIs with the zone delimiter encoded as `%25`. The `port` property, when
present, overrides the port in `ip`; valid ports are 1 through 65535.

`interface` accepts an interface name or numeric index; the historical
`"name address"` form also uses its first token when the full name is not
found. Link-local IPv6 destinations and link-local multicast groups require an
interface, supplied either through `interface` or an address zone. If both are
present, they must identify the same interface. IPv6 unicast uses the selected
outgoing interface; multicast joins the group on it and uses it for outgoing
traffic. The local socket binds the configured port on the wildcard address.

For multicast, `ttl` specifies the IPv4 TTL or IPv6 hop limit (0-255). Local
multicast loopback remains disabled, as in the previous IPv4 implementation.
Invalid endpoints, ports, groups, interfaces, or conflicting zones fail
configuration or connection instead of falling back to broadcast.
Disconnect before changing a client's JSON configuration.

For encrypted datagrams, `encryption` selects AES-128, AES-192, or AES-256
and `key` contains exactly 32, 48, or 64 hexadecimal digits, respectively.
Filter fields are optional and can be configured independently of the key.
Invalid JSON settings are rejected without changing the existing configuration.

### Authenticated UDP and multicast frames

Both clients support opt-in AES-CBC with HMAC-SHA-256. Set `encryption` to
`1`, `2`, or `3` for AES-128, AES-192, or AES-256, respectively, and provide
an explicit `key` of the corresponding length. Set `hmac-key` to an independent
32-byte key encoded as exactly 64 hexadecimal digits. For example, this UDP
configuration uses AES-256:

```json
{
  "ip": "udp://127.0.0.1:33333",
  "encryption": 3,
  "key": "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f",
  "hmac-key": "202122232425262728292a2b2c2d2e2f303132333435363738393a3b3c3d3e3f"
}
```

These are public **test keys**, not production secrets. Generate two independent
keys with a cryptographically secure generator, for example run
`openssl rand -hex 32` twice for AES-256, and provision identical values on
every peer. For AES-128 or AES-192, use `openssl rand -hex 16` or
`openssl rand -hex 24`; the HMAC key is always 32 bytes. The AES key must not
be reused as the beginning of the HMAC key.

Pass the JSON to `vscpClientUdp::initFromJson()` or
`vscpClientMulticast::initFromJson()` before `connect()`. Multicast uses the
same security options with its group, interface and TTL:

```json
{
  "ip": "udp://239.255.23.158:9598",
  "interface": "eth0",
  "ttl": 1,
  "encryption": 3,
  "key": "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f",
  "hmac-key": "202122232425262728292a2b2c2d2e2f303132333435363738393a3b3c3d3e3f"
}
```

A nonempty `hmac-key` enables authentication for **both sending and receiving**.
The AES key must have been supplied explicitly in the same or a previous
successful configuration; the legacy default key is not used automatically.
Invalid keys, unencrypted mode with HMAC, and an algorithm change without an
appropriately sized AES key are rejected transactionally. Omitted options
retain their current values. Set `"hmac-key": ""` to explicitly disable
authentication; omitting it does not disable an already configured key.
Disconnect and finish any concurrent receive calls before changing the
configuration. Before enabling or disabling authentication, or changing keys
or the AES algorithm while authentication is enabled, drain the receive queue
or call `clear()`. Otherwise configuration fails, so queued events from a
different security policy cannot be delivered under the new one.
`getConfigAsJson()` includes the AES and HMAC keys: protect its output and do
not write it to logs. Use JSON configuration rather than mutating the public
encryption fields directly for authenticated clients.

Authenticated datagrams use VSCP binary packet version 1:

```text
[0x55][version/length:2][type/encryption:1][AES-CBC ciphertext][IV:16][HMAC:16]
```

The big-endian prefix contains version `1` in its three high bits and the
13-bit inner-frame length, including the tag. A fresh random IV is generated
for each packet. The tag is the leftmost 128 bits of HMAC-SHA-256 over the
prefix, type/encryption byte, ciphertext and IV. Receivers require the configured
AES algorithm and version 1, verify the tag in constant time **before**
decryption, then check PKCS#7 padding, event length and CRC. Event data can be
0-512 bytes. Invalid packets are discarded before callbacks or queue delivery.

With `hmac-key` omitted on a new client or explicitly empty, the existing
unprefixed plaintext and AES datagram formats remain unchanged. Authenticated
and legacy clients cannot exchange frames until they are configured alike;
an authenticated client never falls back to legacy packets. HMAC does not
provide replay protection, and AES without HMAC does not provide cryptographic
integrity. The matching format and a deterministic test vector are described
in [versioned binary frame helpers](vscpremotetcpif-binary.md#versioned-binary-frame-helpers).

In legacy (non-HMAC) mode a client accepts plaintext frames even when an AES key
is configured, and the sender selects the AES algorithm in the frame's type
byte. Set `"require-encryption": true` to drop every received frame that is not
encrypted with the configured algorithm. The option needs an AES `encryption`
value and an explicitly configured `key` of matching length (the legacy
default key is not accepted); otherwise the configuration is rejected. It
defaults to `false`, is reported by `getConfigAsJson()`, and affects receiving
only. Frames are still not authenticated in this mode, so anyone who knows the
key can inject events; use `hmac-key` for authenticated datagrams.

```json
{
  "ip": "udp://127.0.0.1:33333",
  "encryption": 3,
  "key": "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f",
  "require-encryption": true
}
```

The client classes' layouts include authentication state and `m_bRun` is an
atomic boolean; C++ consumers must rebuild and should not bind that member to a
`bool &`.
Real link-local and multicast integration tests and their optional isolated
Linux network setup are described in [tests/README.md](../tests/README.md).

## vscp_util

Purpose: shared utility functions such as base64, CRC, AES, MD5, config-file helpers, and password generation.

Example:

```cmake
target_link_libraries(app PRIVATE vscp_util)
```

```cpp
#include <vscp/util/configfile.h>

int main() {
    // Load or write configuration data using VSCP utility helpers.
    return 0;
}
```

## vscp_guid

Purpose: GUID class `cguid` that handles byte-array, string, and compact GUID formats.

Example:

```cmake
target_link_libraries(app PRIVATE vscp_guid)
```

```cpp
#include <vscp/guid.h>
#include <iostream>

int main() {
    cguid guid("01:02:03:04:05:06:07:08:09:0A:0B:0C:0D:0E:0F:10");
    std::cout << guid.toStringUUID() << '\n';
    return 0;
}
```

## vscp_guidparser

Purpose: parsing and formatting GUID strings for C code paths.

Example:

```cmake
target_link_libraries(app PRIVATE vscp_guidparser)
```

```c
#include <vscp/vscp-guid-parser.h>

int main(void) {
    unsigned char guid[16] = {0};
    const char *text = "FF:EE:DD:CC:BB:AA:99:88:77:66:55:44:33:22:11:00";
    vscp_guid_parse(guid, text, NULL);
    return 0;
}
```

## vscp_mdf

Purpose: MDF metadata parsing used by VSCP configuration and device definitions.

Example:

```cmake
target_link_libraries(app PRIVATE vscp_mdf)
```

```cpp
#include <vscp/mdf.h>

int main() {
    // Load and parse an MDF file for device metadata.
    return 0;
}
```

## vscp_core

Purpose: core protocol and event logic used across the stack.

For network address matching, include `<vscp-socket-address.h>` to
construct the `union usa` passed to `vscp_parse_match_net`.

Example:

```cmake
target_link_libraries(app PRIVATE vscp_core)
```

```cpp
#include <vscp/vscphelper.h>

int main() {
    // Use VSCP event helpers, conversions and protocol support.
    return 0;
}
```

## vscp_client_base

Purpose: common client abstraction for transport-independent client logic.

Example:

```cmake
target_link_libraries(app PRIVATE vscp_client_base)
```

```cpp
#include <vscp/vscp-client-base.h>

int main() {
    // Create or configure a client object derived from the base client class.
    return 0;
}
```

## vscp_client_canal

Purpose: client support for CANal-based communication.

Example:

```cmake
target_link_libraries(app PRIVATE vscp_client_canal)
```

```cpp
#include <vscp/vscp-client-canal.h>

int main() {
    // Connect to a Canal-backed VSCP endpoint.
    return 0;
}
```

## vscp_client_level2

Purpose: load and use any VSCP Level II driver (`vscpl2drv-*`) directly from an application, without the VSCP daemon.

The client loads the driver shared library, opens it with a configuration file and a GUID, and exchanges events with it through `VSCPWrite` and `VSCPRead`. A receive thread delivers events to the callbacks or to the receive queue, after the receive filter.

The driver configuration can be given in two ways:

- `path-config`: the path to an existing configuration file.
- `config`: the configuration embedded in the client configuration, as a JSON object or array, or as text (for example XML). When the client connects it is written to a new temporary file, readable by the owner only, that is given to the driver. The file is removed when the client disconnects, also when the driver fails to open. `config` takes precedence over `path-config`.

```json
{
  "name": "Local tcp/ip server",
  "path-driver": "/usr/lib/vscp/drivers/level2/libvscpl2drv-tcpipsrv.so",
  "config": {
    "interface": "tcp://localhost:9598"
  },
  "config-suffix": ".json",
  "guid": "FF:FF:FF:FF:FF:FF:FF:F5:01:00:00:00:00:00:00:00",
  "response-timeout": 1000
}
```

| Option | Meaning |
| --- | --- |
| `path-driver` | Path to the driver shared library. |
| `path-config` | Path to the driver configuration file. |
| `config` | Embedded configuration. An object or array is written as JSON. |
| `config-suffix` | Suffix of the temporary file (`.json`, `.xml`, ...). Guessed from the content when not set. |
| `guid` | GUID given to `VSCPOpen`. |
| `response-timeout` | Timeout in milliseconds for `VSCPWrite`. |
| `priority-filter` ... `guid-mask` | Receive filter, as for the other clients. |

Notes:

- The configuration can not be changed while connected.
- `getversion()` returns the driver version from `VSCPGetVersion`, and `getVendorString()` the vendor string if the driver has one.
- The driver is loaded with `RTLD_NODELETE` where available, so a driver that leaves a thread running after `VSCPClose` does not crash the application when it is unloaded.

Example:

```cmake
target_link_libraries(app PRIVATE vscp_client_level2)
```

```cpp
#include <vscp/vscp-client-level2.h>

int main() {
    vscpClientLevel2 client;
    client.initEmbedded("/usr/lib/vscp/drivers/level2/libvscpl2drv-tcpipsrv.so",
                        "{ \"interface\": \"tcp://localhost:9598\" }");
    if (VSCP_ERROR_SUCCESS == client.connect()) {
        vscpEventEx ex;
        if (VSCP_ERROR_SUCCESS == client.receiveBlocking(ex, 1000)) {
            // Use the event
        }
        client.disconnect();
    }
    return 0;
}
```

## vscp_client_tcp

Purpose: TCP client support for VSCP services.

Example:

```cmake
target_link_libraries(app PRIVATE vscp_client_tcp)
```

```cpp
#include <vscp/vscp-client-tcp.h>

int main() {
    // Connect to a VSCP daemon over TCP.
    return 0;
}
```

## vscp_client_udp

Purpose: UDP client support for broadcast and unicast message exchange.

Example:

```cmake
target_link_libraries(app PRIVATE vscp_client_udp)
```

```cpp
#include <vscp/vscp-client-udp.h>

int main() {
    // Use the UDP client to exchange VSCP messages.
    return 0;
}
```

## vscp_client_ws1 and vscp_client_ws2

Purpose: WebSocket client support for VSCP communication over browser-friendly transports.

Example:

```cmake
target_link_libraries(app PRIVATE vscp_client_ws1 vscp_client_ws2)
```

```cpp
#include <vscp/vscp-client-ws1.h>
#include <vscp/vscp-client-ws2.h>

int main() {
    // Use one of the websocket-enabled client libraries depending on the server API.
    return 0;
}
```

## vscp_client_multicast

Purpose: multicast receive/transmit client support.

Example:

```cmake
target_link_libraries(app PRIVATE vscp_client_multicast)
```

```cpp
#include <vscp/vscp-client-multicast.h>

int main() {
    // Subscribe to or publish multicast VSCP messages.
    return 0;
}
```

## vscp_client_mqtt

Purpose: MQTT-based VSCP client support.

Example:

```cmake
target_link_libraries(app PRIVATE vscp_client_mqtt)
```

```cpp
#include <vscp/vscp-client-mqtt.h>

int main() {
    // Connect to an MQTT broker and exchange VSCP events.
    return 0;
}
```

## vscp_client_socketcan

Purpose: Linux SocketCAN transport support.

Example:

```cmake
target_link_libraries(app PRIVATE vscp_client_socketcan)
```

```cpp
#include <vscp/vscp-client-socketcan.h>

int main() {
    // Use VSCP over a SocketCAN interface.
    return 0;
}
```

## vscp_common

Purpose: compatibility aggregate library that links the common stack components together.

Example:

```cmake
target_link_libraries(app PRIVATE vscp_common)
```

```cpp
#include <vscp/vscp.h>

int main() {
    // Link the full common library set in one dependency.
    return 0;
}
```

## vscp_all

Purpose: combined all-in-one dynamic library target that links the full VSCP stack.

Example:

```cmake
target_link_libraries(app PRIVATE vscp_all)
```

```cpp
#include <vscp/vscp.h>

int main() {
    // A single shared library import for the VSCP suite.
    return 0;
}
```

---

## Recommended linking pattern

For most applications, the best practice is to link the smallest set required:

```cmake
target_link_libraries(myapp PRIVATE
    vscp_guid
    vscp_core
    vscp_client_tcp
)
```

Use `vscp_common` when you want the compatibility aggregate, and `vscp_all` when you want a single all-in-one shared library bundle.
