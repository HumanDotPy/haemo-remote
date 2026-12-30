# Haemo Remote — Blood-Native Windows Vertical Slice (v1-compatible)

Branch `haemo/blood-native-v1` shares `protocol/v1.json` with the [Blood contract kit](../kit/src/sdk.blood). Build the independent simulator with the [kit instructions](../README.md).

## Architecture & Language Boundary

The native implementation under `native/` is built in **Blood 0.0.22** (`3,363` lines across 9 `.blood` modules) with **zero third-party dependencies** and **zero vendored crypto/codecs**. Direct Win32 DLL bindings (`BCrypt`, `Winsock2`, `User32`, `GDI32`, `Shcore`, `Kernel32`, `Psapi`) are called directly from pure Blood (`native/src/win_sys.blood`).

### Explicitly Justified Native Win32 C Glue (`native/platform/win32/`)

1. **`win_schannel.c`**: Windows Schannel TLS 1.3 mTLS + CNG (`NCrypt`/`CryptoAPI`) X.509 self-signed identity creation. Strictly required because `docs/desktop.md` mandates a maintained, reviewed platform TLS 1.3 stack with mutual authentication and OS-protected private keys (Blood's `std.crypto`/`pkg/tls` are unaudited pre-alpha), and `SCH_CREDENTIALS`/`TLS_PARAMETERS`/`CERT_EXTENSIONS`/`SecBufferDesc` require Windows SDK C headers. All TCP networking, framing, SHA-256 (`BCrypt`), CSPRNG, peer pinning, and revocation live in Blood.
2. **`win_com_bridge.c`**: Windows COM vtable bridge for DXGI 1.2 Desktop Duplication (`ID3D11Device`, `IDXGIOutputDuplication`, `GetFrameDirtyRects`) and Windows UI Automation (`IUIAutomation`, `Invoke`/`Toggle`/`SelectionItem` patterns, `IsPassword` redaction). Strictly required for Windows SDK GUIDs, multi-slot COM vtables (`COBJMACROS`), and `BSTR` marshaling.
3. **`win_hwnd_bridge.c`**: Win32 `WNDPROC` and `EnumDisplayMonitors` callback bridge for the topmost Host Status Banner (`STOP / REVOKE` button + `Ctrl+Alt+Shift+End` hotkey), Viewer `StretchDIBits` window (Fit / `F11` 1:1 toggle), and standard-user Synthetic Test Target window. Strictly required because `DispatchMessageW` invokes C callbacks synchronously on OS-dispatched GUI threads with `GWLP_USERDATA` + `CRITICAL_SECTION`.

## Working Features

- **Strict v1 Protocol (`native/src/protocol.blood`)**: Closed schemas for all 12 `protocol/v1.json` methods, 64 KiB cap before parsing, duplicate-key rejection, strict token/integer/enum bounds, version negotiation before dispatch, exact `{id, result}` / `{id, error}` responses.
- **Trust, Consent, Revocation & Audit (`native/src/policy.blood`)**: Separate scopes (`connect`, `view`, `window`, `inspect`, `semantic`, `input`, `clipboard`, `file`), explicit revocable peer-fingerprint trust store for user-owned devices, local attended consent dialog defaulting to view-only, always-visible Host Status Banner with instant revoke (fail-closed if banner closes), monotonic TTL, per-session request-ID dedup, scoped SHA-256 verified artifacts with path-traversal rejection, restricted JSONL audit log excluding pixels/paths/text/keystrokes/secrets.
- **Capture & Media (`native/src/win_sys.blood`, `native/src/codec.blood`)**: Multi-monitor enumeration (mixed DPI, negative origins, topology revision), DXGI 1.2 Desktop Duplication with dirty rects and zero-copy static skips, isolated `PrintWindow` window capture respecting `WDA_EXCLUDEFROMCAPTURE` (never expanding failed window capture to full screen), pure Blood `HRM1` dirty-region adaptive tile codec (Q0 lossless SSIM=1.0, Q1 6-bit, Q2 5-bit, 32-byte static skip), pure Blood PNG encoder, pure Blood SSIM evaluator.
- **Semantic Background Controls & Scoped Input (`native/src/win_sys.blood`, `native/src/engine.blood`)**: UIA `tree.read` with `IsPassword`/`ES_PASSWORD` redaction, background `control.act` (`invoke`/`toggle`/`select`) verified for cursor and foreground-window invariance, scoped `SendInput` with monitor bounds, local human activity yield (`GetLastInputInfo`), restricted combo blocking (`Ctrl+Alt+Del`, `Win+L`), and held-key flush on close/revoke.
- **Native CLI & Stdio MCP (`native/src/main.blood`, `native/src/mcp.blood`)**: Standalone `haemo.exe` (`catalog`, `validate`, `mcp`, `host`, `connect`, `bench`, `selftest`), loopback-only (`127.0.0.1`) during development, zero public listeners, zero services/elevation.

## Measured Desktop Baselines (Windows 11 26300, RTX 2080 SUPER, 3-Monitor Mixed DPI, N=30)

Built with `blood 0.0.22` into C: scratch (`--db C:/Users/WillR/AppData/Local/HaemoScratch/haemo-db`).

| Metric | Measured Baseline | Notes / Cost Breakdown |
| --- | --- | --- |
| Binary size (`haemo.exe` / `haemo-runner.exe`) | **1,147 KiB / 749 KiB** | vs RustDesk 1.5.5 x86_64 download 26,389,016 B (~22.5× smaller); OS DLLs only |
| Cold idle CPU / RAM (1s quiescent) | **0.0% CPU / 3.05 MiB private / 8.5 MiB WS** | Pre-allocation idle footprint |
| Post-stream idle CPU / RAM (2s) | **0.0% CPU / 62.2 MiB private / 60.0 MiB WS** | After multi-frame 1440p/1080p + GPU MFT benchmarks |
| Irreducible capture: GDI `BitBlt` (2560×1440) | **35.61 ms med / 39.80 ms p95** | CPU-bound fallback baseline |
| Irreducible capture: DXGI 1.2 (2560×1440) | **5.72 ms first / 1.94 ms poll med (4.53 ms p95)** | 6.2× faster than GDI; 26/30 zero-copy static skips |
| **GPU Zero-Copy `DXGI→NV12→H.264` (2560×1440 NVENC)** | **init 384 ms / IDR 6.29 ms (99.4 KiB) / P-frame 11.6 ms med (155 B avg)** | `NVIDIA H.264 Encoder MFT` (148× vs 14.75 MiB raw); adapted from MIT BloodDesk |
| **MF H.264 Decode (2560×1440 → 14.75 MiB BGRA)** | **IDR 41.6 ms / P-frame 19.4 ms** | Includes scalar CPU NV12→BGRA blit (next optimization: GPU NV12→BGRA) |
| HRM1 1080p Keyframe Q0 (lossless, zero-div) | **5.11 ms enc / 5.31 ms dec / 301.7 KiB** | SSIM = **1.0000** (27.5× vs 8.29 MiB raw) |
| HRM1 1080p Text Scroll Delta Q0 (DXGI dirty rect + SIMD diff) | **0.195 ms enc / 0.153 ms dec / 24.6 KiB** | **0.348 ms** total enc+dec; 56 dirty tiles; SSIM = **1.0000** |
| HRM1 1080p Static Skip (0% dirty, SIMD `std.slice.eq`) | **< 1 µs DXGI-skip / 0.552 ms sw-diff / 32 B wire** | 7.6× faster pure Blood software diff via LLVM SIMD `memcmp` |
| HRM1 1080p Moving Grid Q0 vs Q2 | **Q0: 2.20 ms enc, 1.43 ms dec (SSIM 1.0) / Q2: 2.69 ms (SSIM 0.9998)** | 73.6 KiB wire |
| Pure Blood PNG Snapshot (`640×360`, `std.compress.deflate`) | **1.22 ms / 4,031 B** | **171× smaller** & **3.7× faster** than stored deflate |
| Loopback TCP vs Schannel mTLS 1.3 control RTT | **Raw: 105 µs med / mTLS 1.3: 79 µs med (101 µs p95)** | Coalesced single-record TLS + `TCP_NODELAY` |
| Schannel mTLS 1.3 handshake / throughput | **38.7 ms handshake / 481 MiB/s media** | Strict TLS 1.3 mutual auth (ECDSA-P256 CNG, stable SPKI SHA-256) |
| Full loopback reconnect (mTLS + hello + keyframe) | **35.8 ms** | Fresh auth + keyframe; stuck keys flushed |
| Warm E2E 1080p Text Scroll (enc→mTLS→dec→Viewer) | **14.83 ms med / 15.75 ms p95 / 0 stalls >100 ms** | Fits within 16.67 ms 60 Hz frame budget |
| UIA `tree.read` (with password redaction) | **21.32 ms med / 23.41 ms p95** | One-time per UI update vs continuous video |
| UIA `control.act` (background `Invoke`) | **5.73 ms med / 6.47 ms p95** | **0 video bytes**; foreground & cursor invariant |
| Isolated `window.capture` (`PrintWindow`) | **8.76 ms med / 11.60 ms p95** | Respects `WDA_EXCLUDEFROMCAPTURE`; no fallback |

## Independent Blood-Native Dev Runner (`runner/` → `haemo-runner.exe`)

Separate from `haemo.exe` so failed Haemo updates cannot break recovery:
- **Explicit one-click activation**: Double-clicking `haemo-runner.exe` opens an accessible Win32 activation dialog (standard user, zero startup persistence, zero admin, binds strictly to Tailscale/loopback IPv4, never `0.0.0.0`) transitioning into an always-visible status window with a red **STOP / REVOKE RUNNER (`Ctrl+Alt+Shift+R`)** control.
- **Cryptographic signed-manifest updates (zero arbitrary command execution)**: Accepts only `status`, `rollback`, and `deploy` over Schannel mTLS 1.3 pinned to the trusted publisher's SPKI SHA-256 (`zerorequiem`). Verifies ECDSA-P256 signature (`BCryptVerifySignature`) over canonical `(publisher, channel="haemo-test", sequence > active_seq, version, expires_unix_s, size, sha256)` + payload SHA-256 before staging.
- **Health gate & automatic rollback**: Stages into `runner-state/staging/`, runs bounded `catalog` + `validate` smoke tests, backs up current binary to `last-good/`, restarts only its own child `HANDLE`, probes liveness + port `7443`, and automatically rolls back to SHA-256-verified `last-good/` on crash — preserving existing `trust.json` untouched.
- **Remote Veins alignment**: Signed manifest fields `(publisher, channel, sequence, version, expires_unix_s, size, sha256, pub_key_hex, sig_hex)` and quarantined atomic staging match Remote Veins' dependency manifest & stash discipline without requiring Remote Veins today.
- **Local verification (`haemo-runner.exe selftest`)**: `8/8` passing (signed deploy + live child health, untrusted peer rejection, tampered signature rejection, downgrade rejection, corrupted SHA-256 rejection, smoke-check block, post-start crash automatic rollback to `seq=1`, and `trust.json` preservation).
- **Live two-machine verification (`zerorequiem → raider:7444`, Tailscale mTLS 1.3)**:
  - Signed OTA deploy `seq=1` (`0.1.0-alpha.2`): succeeded in **705 ms** (`child_alive=true`, `1.51 ms` median Tailscale control RTT, `29.7 ms` cold mTLS 1.3 handshake).
  - Live automatic rollback (`seq=2` with `SO_EXCLUSIVEADDRUSE` detecting a pre-runner orphan process on port `7443`): detected `health_failed` and rolled back cleanly to SHA-256-verified `seq=1` in **929 ms** with zero human intervention.
- **Exhaustive security model check (`native/src/verify_tests.blood`)**: BFS over all reachable states of Haemo's v1 session/consent/scope/dedup/TTL/revocation/banner machine verified 6 mandatory invariants with zero violations.

## Live Two-Machine Tailscale Baselines (`zerorequiem` → `raider` @ `100.74.187.46:7443`, N=30)

Direct Tailscale LAN path (`tailscale ping` = **2 ms**). Both peers mutually authenticate via Schannel TLS 1.3 with deterministic SPKI SHA-256 pinning (wrong-pin rejected immediately with exit code 1 in 131 ms).

| Metric | Before `TCP_NODELAY` + Coalescing | Client-Only Fix | Both Ends Fixed (`zerorequiem` ↔ `raider`) |
| --- | --- | --- | --- |
| Cold mTLS 1.3 handshake (over Tailscale) | **37.7 ms** | **76.8 ms** | **136.2 ms** (cold Wi-Fi variance) |
| Control `monitor.list` RTT (N=30) | **101.7 ms med / 140.1 ms p95** | **51.4 ms med / 56.6 ms p95** | **2.28 ms med / 44.9 ms p95** (**44.5× faster**, 0.28 ms over 2 ms `tailscale ping`!) |
| Live 1080p DXGI→HRM1→mTLS→dec keyframe | **356.4 ms** (1.09 MiB wire) | **325.5 ms** (1.09 MiB wire) | **304–687 ms** (708 KiB lossless wire) |
| **Live 1080p Zero-Copy `DXGI→GPU-H264→mTLS→MF-dec`** | — | — | **417.9 ms cold keyframe (`27.8 KiB`, `291×` compression!), `31.9 ms` steady med, `0` stalls >100ms, `20 KiB/s` avg wire (`21.5×` lower than HRM1!)** |
| Live 1080p `screen.capture` + `CHAN_TRANSFER` deflate PNG | **194.0 ms** (6.22 MiB stored) | **119.1 ms** | **`37–40 ms`** remote capture; **`254 ms`** full E2E capture + **`153.9 KiB`** (`157,553` B, `39.5×` smaller!) + BCrypt SHA-256 verify |
| Live 1080p steady frame / stalls>100ms (`HRM1`) | **131.7 ms med / 20 stalls** | **78.1 ms med / 2 stalls** | **31.7 ms med / `0` stalls** (`29/29` `< 1 µs` static skips, `1.72 ms` control RTT) |
| Full reconnect (mTLS + open + topology + keyframe) | **736.1 ms** | **579.2 ms** | **`309.7 ms` (`HRM1`) / `333.3 ms` (`GPU-H264`)**, `ok=true` |
| Live Remote MCP stdio (`haemo mcp --remote`) | — | **449 ms** | **449 ms** full `initialize` + `session.open` + `monitor.list` |

## Coordination Notes for Remote Veins (Astra)

- `protocol/v1.json` is preserved byte-for-byte with zero breaking changes.
- Haemo's `transport.blood` (`RouteProvider` + `CHAN_CONTROL`/`CHAN_MEDIA`/`CHAN_TRANSFER` over Schannel mTLS 1.3) accepts any pre-dialed opaque duplex socket/route from Remote Veins without Remote Veins ever holding desktop grants or plaintext media.
- Proposed additive v1 capability extensions for future coordination (never unilateral):
  1. Monitor descriptor metadata in `monitor.list` extension (`width`, `height`, `x`, `y`, `dpiX`, `dpiY`, `rotation`) negotiated via the pre-dispatch `hello` capability string.
  2. Explicit target picker window handle enumeration & revocation notification push frames on `CHAN_CONTROL`.
  3. Chunked artifact fetch/upload negotiation on `CHAN_TRANSFER` bound to consented `clipboard.offer` / `file.offer` handles.

## Current Limitations & Next Testable Milestones

- **Not yet implemented**: Hardware H.264/HEVC/AV1 video codec (Media Foundation) for full-motion 4K video alongside HRM1 lossless text mode; interactive mouse/keyboard event forwarding inside the Win32 Viewer `WNDPROC` (currently control API & CLI drive scoped input); interactive consent dialog for clipboard/file offer acceptance & chunked file staging; audio; macOS (`ScreenCaptureKit`/`AXUIElement`/Security.framework) and Linux (`PipeWire`/Portal/`AT-SPI`/OpenSSL) adapters; Windows MSIX signing and App Installer release feed.
- **Next milestone**: Wire continuous multi-monitor streaming + live Viewer interactive input forwarding + monitor-switch toolbar + consented clipboard/file transfer staging, then run paired LAN/Tailscale benchmarks against RustDesk 1.5.5 following `docs/performance.md`.
