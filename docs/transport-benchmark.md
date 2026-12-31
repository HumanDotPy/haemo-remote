# Haemo Remote — Cross-Network Transport Standards Evaluation & Benchmarks

## 1. Decision Summary

Haemo Remote selects **RFC 5389 STUN + ICE-style Direct-First Candidate Racing + Authenticated Rendezvous + Zero-Trust Blind Relay + End-to-End Windows Schannel mTLS 1.3 (RFC 8446)** as its standalone cross-network connection provider, while keeping **Tailscale (`tailscale_default`)** as the optional personal mesh default (switchable in `settings.json` and the UI).

### Why This Architecture Won Over Alternatives

| Candidate Standard | Security / Auditability | Clean Standard-User Windows Footprint | NAT Traversal & Fallback | Verdict |
| --- | --- | --- | --- | --- |
| **WebRTC (`libwebrtc` / `libdatachannel` + DTLS-SRTP + SCTP)** | Strong when kept current, but requires bundling OpenSSL/BoringSSL + `usrsctp` + `libsrtp` + C++ runtime | +15–40 MiB external C++ stack; duplicates Haemo's DXGI/H.264/HRM1 media & control mux | Full ICE/STUN/TURN | Rejected: disproportionate dependency & security-patch surface for a single-binary Blood desktop app |
| **QUIC (`pkg/quic` in Blood / `msquic.dll`)** | Blood `pkg/quic` & `pkg/tls` are explicitly unaudited (not for production); `msquic.dll` is not preinstalled on clean Windows 10/11 | Requires shipping/patching external `msquic.dll` + Schannel/OpenSSL glue | UDP-based; still requires STUN/ICE + relay fallback when UDP is blocked by corporate firewalls | Deferred until an audited OS-bundled QUIC/TLS 1.3 stack is available on clean Windows PCs |
| **RFC 5389 STUN + Direct-First Candidate Racing + Authenticated Blind Relay + End-to-End Schannel mTLS 1.3 (Selected)** | **Zero invented crypto**: end-to-end confidentiality, forward secrecy, and mutual SPKI-pinned identity use audited OS **Windows Schannel TLS 1.3 (RFC 8446)** + **Windows CNG ECDSA-P256** (`secur32.dll` / `bcrypt.dll` / `ncrypt.dll`) | **0 external DLLs**, single standalone Blood executable (~3.9 MiB), 14 MiB RSS | Direct-first (`host`/`tailscale`/`srflx`) with fast bounded `WSAPoll` probe (`300–450 ms`) and seamless blind relay fallback; relay cannot read plaintext or spoof peer identity | **Selected** |

## 2. Security Properties

1. **End-to-End Peer Identity Through Relays**: The rendezvous/relay server bridges raw opaque ciphertext sockets (`BRIDGE`). Host and viewer run the complete **Schannel mTLS 1.3** handshake end-to-end through the relay and verify each other's pinned 64-hex SPKI SHA-256 fingerprint. A rogue or compromised relay cannot decrypt frames/input or substitute a peer identity (`relay_host_pin_mismatch` fails closed).
2. **Authenticated Rendezvous**: Every host offer is signed by the host's CNG ECDSA-P256 key (`haemo-rdv-v1|...`). Rendezvous verifies the signature, enforces TTL ≤ 900 s, enforces single-use replay protection, and applies sliding-window rate limiting (`rate_limited`).
3. **Tailscale Optional & Preserved**: `settings.json` defaults to `transport_mode: "tailscale_default"` (preferring `100.64.0.0/10` Tailscale interfaces when present for personal mesh peers). Switching to `direct_first` or `relay_only` works with zero VPN, Tailscale, or Remote Veins installed.

## 3. Measured Benchmark Results (ZeroRequiem, Windows x64, Blood 0.0.26)

Command: `haemo.exe bench-transport` (live RFC 5389 UDP STUN + CNG-signed rendezvous + Winsock2 `WSAPoll` direct-first racing + Schannel mTLS 1.3 + 64 KiB media frames).

| Benchmark Arm | Success | Setup p50 / p95 | Control RTT p50 / p95 | Frame Throughput | CPU Time | RSS | Path Selected | E2E Pin Verified |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| `direct_first_mtls13` | 5 / 5 (100%) | 45 ms / 47 ms | 107 µs / 549 µs | **343.4 MB/s** | 46 ms | 14 MiB | `direct:host` | Yes |
| `relay_fallback_mtls13_clean` (direct blocked → relay) | 5 / 5 (100%) | **337 ms** / 337 ms | 210 µs / 730 µs | **375.2 MB/s** | 32 ms | 14 MiB | `relay` | Yes |
| `relay_mtls13_loss1_jitter10ms` (1% loss, 10 ms jitter) | 3 / 3 (100%) | 49 ms / 49 ms | 11.5 ms / 15.1 ms | **3.34 MB/s** (~26.7 Mbps) | 156 ms | 14 MiB | `relay` | Yes |
| `relay_mtls13_loss3_jitter25ms` (3% loss, 25 ms jitter) | 3 / 3 (100%) | 76 ms / 76 ms | 34.0 ms / 43.5 ms | **1.24 MB/s** (~9.9 Mbps) | 78 ms | 14 MiB | `relay` | Yes |

### Direct Failover Optimization Impact

Replacing blocking Winsock `connect()` with non-blocking `ioctlsocket(FIONBIO)` + `WSAPoll(POLLOUT)` bounded direct-candidate probe time from **2,041 ms → 337 ms** (**6.1× faster** failover to relay when direct ports are firewalled).

## 4. Scope & Limitations

- The measurements above validate loopback and isolated private-network execution (plus live ZeroRequiem ↔ Raider tests on authorized private interfaces).
- **No public WAN relay or public STUN infrastructure is deployed or claimed.** Real cross-ISP symmetric-NAT/CGNAT WAN validation requires an owner-approved relay deployment on a public host with TLS termination (or outer mTLS) and a separate WAN test pass.
- Under sustained >3% packet loss on high-RTT WAN links, TCP head-of-line blocking can increase frame jitter compared to an audited QUIC/WebRTC media datagram channel; migrating media frames to an audited QUIC stack remains a clean future upgrade once Windows ships an audited built-in QUIC runtime or Blood's QUIC stack completes external security audit.
