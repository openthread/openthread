# Network RCP: Spinel over UDP and QUIC

The network RCP interfaces let a POSIX host (`otbr-agent`, `ot-daemon`, `ot-cli`) drive an RCP that sits behind a network-attached bridge instead of a local UART or SPI bus. The bridge, for example a microcontroller wired to the RCP's UART, unwraps Spinel frames from HDLC and carries them over the network. The host is the server and the bridge dials it.

Two transports are available, each behind its own build option (both off by default):

| URL | Build option | Transport |
| --- | --- | --- |
| `spinel+shim://<bind-address>:<port>` | `OT_POSIX_RCP_SHIM_BUS` | UDP with a small retry layer; no encryption, for trusted links |
| `spinel+quic://<bind-address>:<port>` | `OT_POSIX_RCP_QUIC_BUS` | QUIC v1 with TLS 1.3, both ends authenticated by pinned certificates; needs ngtcp2 (with `ngtcp2_crypto_ossl`) and OpenSSL 3.5 or later |

The design keeps the protocol on top of the transport minimal: the payload is the Spinel frame itself (unescaped, without HDLC flags or FCS, 1 to 1500 bytes), and liveness, ordering and security come from the transport.

## Sessions

A connection is a session. The bridge resets the RCP whenever a new connection comes up, before it forwards anything, so the host sees a genuine RCP reset and the Spinel driver's usual reset handling and RCP recovery apply. A new connection replaces the previous one. When no connection is up, frames from the host are dropped; the Spinel driver's timeouts take over, as on a broken serial link.

`Init()` waits until a bridge has connected, because the Spinel driver resets the RCP right after and expects an answer within 2 s.

`HardwareReset()`, which the Spinel driver calls when a software reset got no answer, ends the session: it closes the connection, whether it still looks alive or not, and waits up to `reset-wait-ms` for the bridge to connect again. The new connection resets the RCP, so the reset notification the driver waits for follows. Over QUIC the bridge learns of the close at once if the path works; over the shim, which has no close message, it learns through its own idle timeout. While the bridge is unreachable (a reboot, a network outage) each recovery attempt thus waits for it instead of failing within 2 s, so an outage shorter than `reset-wait-ms` costs one attempt of the driver's RCP restoration budget. `reset-wait-ms=0` turns this off: `HardwareReset()` then reports that it is not implemented and the connection is kept.

## `spinel+quic://`

```
spinel+quic://<bind-address>:<port>?quic-cert=<file>&quic-key=<file>&quic-peer-pin=<sha256-hex>[&idle-timeout-ms=<ms>][&reset-wait-ms=<ms>][&quic-initial-rtt-ms=<ms>]
```

| Parameter | Meaning |
| --- | --- |
| `quic-cert`, `quic-key` | The host's certificate and private key, PEM or DER. |
| `quic-peer-pin` | SHA-256 of the bridge certificate's DER encoding, 64 hex digits, or `any` to accept any bridge. |
| `idle-timeout-ms` | QUIC idle timeout, 100 to 600000; default 10000. |
| `reset-wait-ms` | How long `HardwareReset()` waits for the bridge, 0 to 600000; default 15000. |
| `quic-initial-rtt-ms` | RTT assumed before the first sample, 1 to 10000; default 333. See below. |

- QUIC version 1, TLS 1.3 only, ALPN `spinel`.
- Both ends present a certificate. The host accepts exactly the client certificate with the configured pin, so self-signed certificates work without a CA; a missing or different client certificate fails the handshake. The bridge is expected to pin the host's certificate the same way. With `quic-peer-pin=any` the host requests no client certificate and accepts any bridge: the link is still encrypted, and the bridge can still authenticate the host, but anyone who can reach the port can take the radio, as with the shim.
- The bridge opens one client-initiated bidirectional stream. Each Spinel frame travels on it, in both directions, as `length (u16, big-endian) | frame`. A length of 0 or more than 1500 closes the connection. The host allows one bidirectional stream and no unidirectional ones; frames from the host wait until the bridge has opened its stream.
- Liveness is QUIC's own: the idle timeout, with keep-alive PINGs at half of it. No DATAGRAM frames are used.
- Loss recovery is QUIC's own. After persistent congestion (RFC 9002 §7.6), ngtcp2 forgets its RTT estimate and falls back to the initial RTT until the next sample, so with the default of 333 ms a burst of loss on a LAN stalls the connection for about a second. On a LAN, set `quic-initial-rtt-ms` near the real round trip (for example 10) on the host and configure the bridge alike.
- Each probe lost in a burst doubles the probe timeout (RFC 9002 §6.2.1). Even with a low initial RTT, five or six probes lost in a row stall the stream for one to two seconds; ngtcp2 has no setting to cap this backoff.

A pin can be computed with:

```bash
openssl x509 -in bridge.crt -outform DER | sha256sum
```

## `spinel+shim://`

```
spinel+shim://<bind-address>:<port>[?retry-ms=<ms>&idle-timeout-ms=<ms>&reset-wait-ms=<ms>]
```

| Parameter | Meaning |
| --- | --- |
| `retry-ms` | Retry interval, 1 to 1000; default 5. |
| `idle-timeout-ms` | Idle timeout, 100 to 600000; default 10000. |
| `reset-wait-ms` | How long `HardwareReset()` waits for the bridge, 0 to 600000; default 15000. |

The shim is a thin reliability layer over plain UDP, for a bridge too small to run QUIC or a link where encryption is not needed. Each Spinel frame goes in its own datagram with a sequence number, and the receiver acknowledges every datagram at once. Anything not acknowledged is sent again every few milliseconds until it is, and frames are delivered in order, each exactly once. Unlike TCP or QUIC, the retry interval is fixed and never backs off: a Spinel response that comes later than the host's 2 s timeout is useless anyway, so the shim spends a little bandwidth to keep the delay after a lost packet short.

The bridge opens a connection by sending its first datagram from a new source port, and sends an empty keep-alive when it has nothing else to send. The host treats a peer that has been silent for `idle-timeout-ms` as gone. There is no handshake, encryption or authentication.

The shim is a small selective-repeat ARQ. Each datagram is one message, big-endian:

```
DATA = 0x01 | seq (u32) | base (u32) | frame (0 to 1500 bytes)
ACK  = 0x02 | next (u32) | mask (u32)
```

- Each direction has its own sequence, starting at 0 on every connection and wrapping at 2^32; comparisons use serial-number arithmetic (RFC 1982).
- **Sender:** at most 64 frames and 16 KiB in flight. A frame is sent at once, then again every `retry-ms` until acknowledged, at a fixed interval with no backoff: a Spinel answer later than the host's 2 s response timeout is useless, so the shim trades bandwidth for latency. A frame unacknowledged for 2 s is given up. `base` is the oldest `seq` the sender still holds.
- **Receiver:** delivers frames in `seq` order, each once. It accepts up to 64 ahead of `next` and buffers up to 8 out of order; a frame it cannot buffer is not acknowledged, so it comes again. Every DATA is acknowledged at once: `next` is the next `seq` to deliver, bit `i` of `mask` says `next + 1 + i` is buffered. When `base` is ahead of `next`, the sender gave up on the gap: the receiver delivers what it holds from the gap, in order, and continues from `base`.
- **Keep-alive:** a DATA with no frame is sequenced and acknowledged like any other, never delivered. The bridge sends one when it has been idle (recommended: after 1 s); the host's ACK tells the bridge the host is alive. The host sends no keep-alives of its own.
- **Connection:** a DATA with `seq` 0 and `base` 0 from a new source address and port opens a connection and replaces the previous one; the bridge uses a fresh source port for every connection. Any other datagram from a source that is not the connection's peer is dropped, so late datagrams of an old connection never reach the Spinel driver. No datagram from the peer for `idle-timeout-ms` ends the connection.

The shim has no encryption or authentication: anyone who can send UDP to the host can take the radio. Use it only on a trusted link; use `spinel+quic://` otherwise.

## Examples

Over QUIC, with the bridge's certificate pinned:

```bash
otbr-agent -I wpan0 -B eth0 \
    'spinel+quic://0.0.0.0:47104?quic-cert=/etc/otbr/host.crt&quic-key=/etc/otbr/host.key&quic-peer-pin=<sha256-of-bridge-cert>'
```

Over the shim, on a trusted link, with a 10 ms retry interval:

```bash
otbr-agent -I wpan0 -B eth0 'spinel+shim://0.0.0.0:47102?retry-ms=10'
```
