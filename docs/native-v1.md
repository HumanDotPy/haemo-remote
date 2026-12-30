# Haemo Remote — Blood-Native Windows Vertical Slice (v1-compatible)

Branch `haemo/blood-native-v1` shares `protocol/v1.json` with the [Blood contract kit](../kit/src/sdk.blood). Build the independent simulator with the [kit instructions](../README.md).

## Architecture & Language Boundary

The native implementation under `native/` is built in **Blood 0.0.22** (`3,363` lines across 9 `.blood` modules) with **zero third-party dependencies** and **zero vendored crypto/codecs**. Direct Win32 DLL bindings (`BCrypt`, `Winsock2`, `User32`, `GDI32`, `Shcore`, `Kernel32`, `Psapi`) are called directly from pure Blood (`native/src/win_sys.blood`).

### Explicitly Justified Native Win32 C Glue (`native/platform/win32/`)

1. **`win_schannel.c`**: Windows Schannel TLS 1.3 mTLS + CNG (`NCrypt`/`CryptoAPI`) X.509 self-signed identity creation. Strictly required because `docs/desktop.md` mandates a maintained, reviewed platform TLS 1.3 stack with mutual authentication and OS-protected private keys (Blood's `std.crypto`/`pkg/tls` are unaudited pre-alpha), and `SCH_CREDENTIALS`/`TLS_PARAMETERS`/`CERT_EXTENSIONS`/`SecBufferDesc` require Windows SDK C headers. All TCP networking, framing, SHA-256 (`BCrypt`), CSPRNG, peer pinning, and revocation live in Blood.
2. **`win_com_bridge.c`**: Windows COM vtable bridge for DXGI 1.2 Desktop Duplication (`ID3D11Device`, `IDXGIOutputDuplication`, `GetFrameDirtyRects`) and Windows UI Automation (`IUIAutomation`, `Invoke`/`Toggle`/`SelectionItem` patterns, `IsPassword` redaction). Strictly required for Windows SDK GUIDs, multi-slot COM vtables (`COBJMACROS`), and `BSTR` marshaling.
3. **`win_hwnd_bridge.c`**: Win32 `WNDPROC`, `EnumWindows`, and `EnumDisplayMonitors` callback bridge for the topmost Host Status Banner (`Share Win...` modal window picker, `Unshare`, `STOP / REVOKE` button + `Ctrl+Alt+Shift+End` hotkey), Viewer window (Fit / `F11` 1:1 / `F9` monitor switch / GPU direct-present mode), accessible Host/Connect launcher, and standard-user Synthetic Test Target window. Strictly required because `DispatchMessageW` and `EnumWindows` invoke C callbacks synchronously on OS-dispatched GUI threads with `GWLP_USERDATA` + `CRITICAL_SECTION`.
4. **`win_gpu_h264.c`**: Windows COM vtable bridge for Zero-Copy GPU `DXGI → ID3D11VideoProcessor (BGRA→NV12) → HW H.264 MFT` encoding (with dynamic bitrate adaptation, VRAM BGRA mirror, and DWM dirty-pixel count for zero-reinit Hybrid Auto switching), plus DXVA Hardware H.264 Decoding + GPU `ID3D11VideoProcessor` (`1088→1080` `MF_MT_MINIMUM_DISPLAY_APERTURE` crop + NV12→BGRA) and aspect-locked Zero-Readback `IDXGISwapChain` direct presentation for both H.264 and lossless HRM1 settle frames. Strictly required for D3D11 Video, DXGI SwapChain, and Media Foundation COM interfaces.
5. **`win_audio_wasapi.c`**: Minimal standard-user Windows WASAPI COM bridge (`IMMDeviceEnumerator`, `IAudioClient`, `IAudioCaptureClient`, `IAudioRenderClient`) for shared-mode system loopback capture and 48 kHz s16le stereo render (zero drivers/admin). All 4:1 IMA-ADPCM (`HRA1`) compression, silence gating, and mTLS framing live in pure Blood (`native/src/audio.blood`).

## Working Features

- **Real-World Desktop UX (`native/src/addressbook.blood`, `win_hwnd_bridge.c`)**: Polished `Segoe UI` launcher with Saved Computers Address Book (`%LOCALAPPDATA%\HaemoRemote\peers.json`, also `haemo peers list|add|remove`), one-click `Copy ID` + human-friendly 6-digit pairing verification code (`haemo id --verbose`), built-in **Trusted Peers Manager** modal (view/enroll/revoke peers in `trust.json` with explicit scope checkboxes), and Viewer native Menu Bar (`Session`, `View`, `Codec`, `Transfer`, `Audio`) with aspect-ratio-preserving letterboxing, full drag/hold/middle-click/scroll-wheel mouse input, live codec switching (`F10`), monitor switching (`F9`), Fit/1:1 (`F11`), input toggle (`F8`), audio toggle (`F7`), clipboard push/pull (`Ctrl+Shift+V`/`G`), and native file picker (`Ctrl+Shift+F`).
- **Chunked Streaming File Transfer (`native/src/transfer.blood`)**: Streams files up to 1 GiB in `256 KiB` chunks over `CHAN_TRANSFER` with constant `< 512 KiB` RAM, incremental BCrypt SHA-256, safe basename validation, explicit local consent, quarantined `.part-<rand>` temp staging, atomic `MoveFileExW` commit, and automatic temp cleanup on abort/mismatch/revoke.
- **Real-Time Remote Audio (`native/src/audio.blood`, `win_audio_wasapi.c`)**: Explicitly `"audio"`-scoped WASAPI loopback capture compressed 4:1 by pure-Blood `HRA1` self-contained IMA-ADPCM (`23 µs` enc / `16 µs` dec per 20 ms 48 kHz stereo frame; `3,840 B → 983 B`; `0 B` silence gate) over `CHAN_AUDIO`.

- **Strict v1 Protocol (`native/src/protocol.blood`)**: Closed schemas for all 12 `protocol/v1.json` methods, 64 KiB cap before parsing, duplicate-key rejection, strict token/integer/enum bounds, version negotiation before dispatch, exact `{id, result}` / `{id, error}` responses.
- **Trust, Consent, Revocation & Audit (`native/src/policy.blood`)**: Separate scopes (`connect`, `view`, `window`, `inspect`, `semantic`, `input`, `clipboard`, `file`), explicit revocable peer-fingerprint trust store for user-owned devices, local attended consent dialog defaulting to view-only, always-visible Host Status Banner with instant revoke (fail-closed if banner closes), monotonic TTL, per-session request-ID dedup, scoped SHA-256 verified artifacts with path-traversal rejection, restricted JSONL audit log excluding pixels/paths/text/keystrokes/secrets.
- **Capture & Media (`native/src/win_sys.blood`, `native/src/codec.blood`)**: Multi-monitor enumeration (mixed DPI, negative origins, topology revision), DXGI 1.2 Desktop Duplication with dirty rects and zero-copy static skips, isolated `PrintWindow` window capture respecting `WDA_EXCLUDEFROMCAPTURE` (never expanding failed window capture to full screen), pure Blood `HRM1` dirty-region adaptive tile codec (Q0 lossless SSIM=1.0, Q1 6-bit, Q2 5-bit, 32-byte static skip), pure Blood PNG encoder, pure Blood SSIM evaluator.
- **Semantic Background Controls & Scoped Input (`native/src/win_sys.blood`, `native/src/engine.blood`)**: UIA `tree.read` with `IsPassword`/`ES_PASSWORD` redaction, background `control.act` (`invoke`/`toggle`/`select`) verified for cursor and foreground-window invariance, scoped `SendInput` with monitor bounds, local human activity yield (`GetLastInputInfo`), restricted combo blocking (`Ctrl+Alt+Del`, `Win+L`), and held-key flush on close/revoke.
- **Native CLI & Stdio MCP (`native/src/main.blood`, `native/src/mcp.blood`)**: Standalone `haemo.exe` (`catalog`, `validate`, `mcp`, `host`, `connect`, `bench`, `selftest`), loopback-only (`127.0.0.1`) during development, zero public listeners, zero services/elevation.

## Measured Desktop Baselines (Windows 11 26300, RTX 2080 SUPER, 3-Monitor Mixed DPI, N=30)

Built with `blood 0.0.22` into C: scratch (`--db C:/Users/WillR/AppData/Local/HaemoScratch/haemo-db`).

| Metric | Measured Baseline | Notes / Cost Breakdown |
| --- | --- | --- |
| Binary size (`haemo.exe` / `haemo-runner.exe`) | **1,375 KiB (1,408,512 B) / 750 KiB** | vs RustDesk 1.5.5 x86_64 download 26,389,016 B (~18.7× smaller); OS DLLs only |
| Cold idle CPU / RAM (1s quiescent) | **0.0% CPU / 3.4 MiB private / 10.0 MiB WS** | Pre-allocation idle footprint |
| Post-stream idle CPU / RAM (2s) | **0.0% CPU / 157.7 MiB private / 119.6 MiB WS** | After multi-frame 1440p/1080p + DXVA/NVENC/SwapChain benchmarks |
| Irreducible capture: GDI `BitBlt` (2560×1440) | **41.06 ms med / 45.86 ms p95** | CPU-bound fallback baseline |
| Irreducible capture: DXGI 1.2 (2560×1440) | **7.20 ms first / 1.94 ms poll med (1.96 ms p95)** | 15/15 zero-copy static skips |
| **GPU Zero-Copy `DXGI→NV12→H.264` (2560×1440 NVENC)** | **init 381 ms / IDR 7.03 ms (86.1 KiB) / P-frame 5.22–12.4 ms (148 B avg)** | `NVIDIA H.264 Encoder MFT` (171× vs 14.75 MiB raw); dynamic bitrate 2–10 Mbps |
| **DXVA + GPU `ID3D11VideoProcessor` Decode + CPU Readback (2560×1440)** | **IDR 29.5 ms / P-frame 6.67 ms (`exact_crop=true`, `H264_SSIM=0.9799–0.9823`)** | Down from `19.4 ms` CPU decode (`2.9×` faster) |
| **Zero-Readback GPU Direct Present (`DXVA→VP→IDXGISwapChain`, 2560×1440)** | **IDR 14.32 ms / P-frame 3.64 ms (`5.3×` faster) / Lossless BGRA Present 5.71 ms** | Zero PCIe readback, hardware aperture crop + aspect-locked letterboxing |
| **Hybrid Auto Settle (`HRM1 Q0` lossless on 2560×1440)** | **13.20 ms enc / 15.63 ms dec / 1.38 MiB wire / `Settle_SSIM = 1.0000`** | Snaps H.264 `0.98` text/UI to exact pixel-lossless `1.0000` on static settle |
| Pure Blood `std.simd` NV12→BGRA (`1920×1088→1080` crop) | **8.67 ms median** | Pure Blood `std.simd.u8x16` swizzle/weave fallback (informed by MIT `smear`) |
| **Pure Blood `HRA1` 4:1 Stereo Audio (20 ms 48 kHz)** | **23 µs enc / 16 µs dec / `983 B` wire (from `3,840 B`, `0 B` silence)** | Self-contained IMA-ADPCM (`48 KiB/s` active, `0 KiB/s` silent) |
| HRM1 1080p Keyframe Q0 (lossless, zero-div) | **4.86–5.49 ms enc / 5.15 ms dec / 301.7 KiB** | SSIM = **1.0000** (27.5× vs 8.29 MiB raw) |
| HRM1 1080p Text Scroll Delta Q0 (DXGI dirty rect + SIMD diff) | **0.236 ms enc / 0.153 ms dec / 24.6 KiB** | **0.389 ms** total enc+dec; 56 dirty tiles; SSIM = **1.0000** |
| HRM1 1080p Static Skip (0% dirty, SIMD `std.slice.eq`) | **< 1 µs DXGI-skip / 0.81 ms sw-diff / 32 B wire** | LLVM SIMD `memcmp` tile diff |
| HRM1 1080p Moving Grid Q0 vs Q2 | **Q0: 2.42 ms enc, 1.70 ms dec (SSIM 1.0) / Q2: SSIM 0.9998** | 73.6 KiB wire |
| Pure Blood PNG Snapshot (`640×360`, `std.compress.deflate`) | **1.35 ms / 4,031 B** | **171× smaller** than stored deflate |
| Loopback TCP vs Schannel mTLS 1.3 control RTT | **Raw: 80–103 µs med / mTLS 1.3: 67–74 µs med (75–83 µs p95)** | Coalesced single-record TLS + `TCP_NODELAY` |
| Schannel mTLS 1.3 handshake / throughput | **40.8–43.8 ms handshake / 391–420 MiB/s media** | Strict TLS 1.3 mutual auth (ECDSA-P256 CNG, stable SPKI SHA-256) |
| Full loopback reconnect (mTLS + hello + keyframe) | **38.6–41.4 ms** | Fresh auth + keyframe; stuck keys flushed |
| Warm E2E 1080p Text Scroll (enc→mTLS→dec→Viewer) | **15.05 ms med / 15.78 ms p95 / 0 stalls >100 ms** | Fits within 16.67 ms 60 Hz frame budget |
| UIA `tree.read` (with password redaction) | **30.43–32.59 ms med** | One-time per UI update vs continuous video |
| UIA `control.act` (background `Invoke`) | **7.19–9.09 ms med** | **0 video bytes**; foreground & cursor invariant |
| Isolated `window.capture` (`PrintWindow`) | **10.82–14.25 ms med** | Respects `WDA_EXCLUDEFROMCAPTURE`; no fallback |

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

| Metric (`zerorequiem → raider`, `0.1.0-alpha.6`, `seq=5`, N=30) | `--codec hrm1` (Lossless Tiles) | `--codec h264` (Zero-Copy GPU) | `--codec auto` (Hybrid H.264 + HRM1 Q0) |
| --- | --- | --- | --- |
| Decoded output dimensions (exact `1088→1080` crop) | **1920×1080** (`Blood-HRM1`) | **1920×1080** (`DXVA+VP(GPU)`) | **1920×1080** (`DXVA+VP(GPU)` + `Blood-HRM1`) |
| Cold mTLS 1.3 handshake / Control `monitor.list` RTT med | 49.9 ms / 4.17 ms | 30.5 ms / 3.69 ms | 40.3 ms / 4.16 ms |
| Remote `screen.capture` (1080p PNG + SHA-256) | 78.4 ms | 46.3 ms | 42.7 ms |
| First Keyframe latency & wire bytes | 211.1 ms (`267.4 KiB`) | 366.8 ms (**`27.8 KiB`, `298×`**) | 422.9 ms (**`27.9 KiB`** H.264 IDR) |
| Steady frame latency (med / p95 / stalls >100 ms) | 33.2 ms / 69.1 ms / 1 | **31.9 ms / 49.4 ms / 0** | 33.5 ms / 55.7 ms / 1 (settle frame) |
| Frame mix & avg wire bandwidth | `hrm1=2, skip=28/29`, `591 KiB/s` | `h264=2, skip=28/29`, **`20 KiB/s`** | `h264=1, settle=1, skip=28/29`, **`453 KiB/s`** (then `32 B`/frame idle) |
| Client CPU / Private RAM / Pixel fidelity (`SSIM`) | **4.48% / 35.5 MiB / `1.0000`** | **4.42% / 92.2 MiB / `~0.9959`** | **4.79% / 91.6 MiB / `0.9959`→`1.0000` settle** |
| Full Reconnect (mTLS + open + topology + keyframe) | 395.0 ms (`ok=true`) | 375.9 ms (`ok=true`) | **324.5 ms (`ok=true`)** |
| Unauthorized `window.capture` & `tree.read` on Raider | — | — | Both fail-closed **`{"error":"denied"}`** |

### Reference Assessment (`alecharmon/smear`, MIT) & RustDesk Status

- **`alecharmon/smear` (MIT, Blood `0.0.25`)**: Inspected all media libraries (`libs/frames`, `libs/h264`, `libs/h264enc`, `libs/scale`, `libs/mp4`, `libs/mkv`, `libs/ffv1`, `libs/nvidia`, `libs/capture`).
  - **Windows-portable pure-Blood primitives**: `libs/frames/yuv.blood` & `libs/scale/lanes.blood` (`std.simd.u8x16`/`i16x16` swizzle/weave — verified & benchmarked in `native/src/codec.blood` at `9.70 ms` for `1920×1088→1080` NV12→BGRA), plus `libs/frames/png.blood` (row-filter trial + `std.hash.crc32`) and `libs/h264`/`mp4`/`mkv`/`ffv1` as zero-OS-dependency candidates for future headless software decode or session recording.
  - **Not adopted**: `libs/nvidia` (Linux-only `dlopen` for CUDA/NVDEC/NVENC) and `dropin/` CLI/FFmpeg subprocess wrapper (zero CLI process dependency).
- **RustDesk comparison**: RustDesk is not installed on `zerorequiem` (`Program Files`, `AppData/Local/Programs`, `PATH` absent). Per project rules, nothing new was installed and zero AGPL code was consulted; only the published RustDesk 1.5.5 x86_64 binary size (`26.39 MB` vs Haemo's `1.26 MB` standalone) is cited.

## Coordination Notes for Remote Veins (Astra)

- `protocol/v1.json` is preserved byte-for-byte with zero breaking changes.
- Haemo's `transport.blood` (`RouteProvider` + `CHAN_CONTROL`/`CHAN_MEDIA`/`CHAN_TRANSFER` over Schannel mTLS 1.3) accepts any pre-dialed opaque duplex socket/route from Remote Veins without Remote Veins ever holding desktop grants or plaintext media.
- Proposed additive v1 capability extensions for future coordination (never unilateral):
  1. Monitor descriptor metadata in `monitor.list` extension (`width`, `height`, `x`, `y`, `dpiX`, `dpiY`, `rotation`) negotiated via the pre-dispatch `hello` capability string.
  2. Explicit target picker window handle enumeration & revocation notification push frames on `CHAN_CONTROL`.
  3. Chunked artifact fetch/upload negotiation on `CHAN_TRANSFER` bound to consented `clipboard.offer` / `file.offer` handles.

## Current Limitations & Next Testable Milestones

- **Verified working**: Standalone `1.41 MB` Blood-native Windows client/host (`haemo.exe`, `10/10` `selftest`), independent signed-manifest OTA updater with automatic rollback (`haemo-runner.exe`, live `seq=6` `0.1.0-alpha.7` on Raider), polished `Segoe UI` launcher with Saved Computers Address Book + 6-digit pairing verification code + Trusted Peers Enroll/Revoke GUI, zero-copy GPU DXGI→NV12→H.264 encode with dynamic bitrate adaptation, DXVA+GPU `ID3D11VideoProcessor` decode with exact `1088→1080` crop & aspect-locked zero-readback `IDXGISwapChain` direct present, adaptive Hybrid Auto codec (`--codec auto`), live Viewer Menu Bar with full drag/hold/middle-click/scroll-wheel input + live codec/monitor/audio/clipboard/file controls + bounded auto-reconnect, live Host Banner Window Picker (`Share Win...`/`Unshare` + `--allow-window-title`), remote mTLS 1.3 Window/UIA computer-use, constant-RAM chunked streaming file transfer (up to 1 GiB, `256 KiB` chunks, streaming BCrypt SHA-256), real-time WASAPI loopback + pure-Blood `HRA1` 4:1 audio, and local/remote stdio MCP server.
- **Remaining gaps**:
  1. Hardware HEVC / AV1 MFT negotiation for ultra-low-bitrate 4K60 motion + continuous high-motion stress benchmarks.
  2. Cross-platform adapters documented in [native/platform/README.md](../native/platform/README.md): macOS (`ScreenCaptureKit`/`VideoToolbox`/`AXUIElement`/`CoreAudio`/Security.framework) and Linux (`PipeWire`/Portal/`VA-API`/`AT-SPI`/OpenSSL).
  3. External audit of Blood `std.crypto`/`pkg/tls` before retiring `win_schannel.c` / `runner_tls_sign.c` (`TODO(blood-tls-audit)`), plus Windows MSIX/Authenticode signing and official release feed.
  4. Optional Remote Veins all-to-all broker integration (ready via `RouteProvider` opaque stream interface once Remote Veins stabilizes).
