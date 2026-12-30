# Haemo Remote — Cross-Platform Architecture & Build Guide

Haemo Remote is built **Blood-first** (Blood `0.0.26`+): the entire protocol (`protocol/v1.json`), pure-Blood `pkg/ui` desktop application (`native/src/ui_app.blood`), signed self-updater (`native/src/updater.blood`), all-to-all mesh authorization & 6 service surfaces (`mesh_auth.blood`, `mesh_services.blood`), resident CUA orchestration (`cua.blood`), HRM1 lossless video codec, HRA1 4:1 audio codec, chunked file transfer, and MCP server (`mcp.blood`) are shared across OSes.

## Wire Compatibility Across Windows, macOS & Linux

Every OS adapter implements [native/platform/haemo_platform.h](../native/platform/haemo_platform.h) with identical cryptographic wire representations so a Windows, macOS, and Linux peer can mutually authenticate, delegate subagent mesh tokens, and verify signed updates interchangeably:

- **Transport**: mTLS 1.3 (`TLS1_3_VERSION`), mutual certificate required, peer pinned by lowercase 64-hex SHA-256 over the 65-byte uncompressed NIST P-256 public key (`0x04 || X || Y`).
- **Delegation & Update Signatures**: raw 64-byte big-endian `(r || s)` ECDSA-P256 over UTF-8 canonical payloads (Windows CNG `NCryptSignHash`, macOS `SecKeyCreateSignature` DER↔raw64, Linux OpenSSL 3 `EVP_DigestSign` DER↔raw64).
- **UI**: Blood's native `pkg/ui` + `pkg/ui/app` renders via `pkg/ui/win` (Direct2D/Win32), `pkg/ui/mac` (Metal/AppKit), and `pkg/ui/linux` (Wayland/X11) from the exact same `native/src/ui_app.blood`.

## Platform Status & Prerequisites

### 1. Windows 10/11 x64 (`native/platform/win32/` — Verified End-to-End)
- **Compiler/Toolchain**: Blood `0.0.26`+, Clang 16+, MSVC Build Tools & Windows SDK.
- **Build & Install**:
  ```powershell
  cd F:\HaemoRemote\native
  blood build -o haemo.exe
  .\haemo.exe install
  ```
- Links as `SUBSYSTEM:WINDOWS` (no console window on Start Menu launch) while preserving full stdio pipes for `haemo mcp`, `haemo selftest`, and `veins-tools.exe mesh-contract`.

### 2. macOS 15+ arm64 (`native/platform/macos/` — Adapter Implemented, Native macOS CI Pending)
- **Frameworks**: `CoreFoundation`, `Security`, `CoreGraphics`, `ApplicationServices` (wired in `native/package.blood` `ffi.macos`). For full mTLS 1.3 sockets before Blood's external TLS audit completes, link OpenSSL 3 (`-DHAEMO_USE_OPENSSL -lssl -lcrypto`) or `Network.framework`.
- **OS Privacy & Consent**:
  - **Screen Recording** (`CGPreflightScreenCaptureAccess`): host refuses desktop/window capture fail-closed until the owner explicitly grants Screen Recording in *System Settings → Privacy & Security*.
  - **Accessibility** (`AXIsProcessTrusted`): background CUA (`AXUIElement`) fails closed until explicitly enabled; `AXSecureTextField` values are always redacted (`***REDACTED***`).
  - **Screen Lock**: `CGSessionCopyCurrentDictionary` (`CGSSessionScreenIsLocked`) fails closed immediately when locked or switched off console.

### 3. Linux x86-64 / arm64 (`native/platform/linux/` — Adapter Implemented, Native Linux CI Pending)
- **System Libraries**: `libssl-dev` (OpenSSL 3), `libx11-dev`, `libxrandr-dev` (wired in `native/package.blood` `ffi.linux`); optional `libatspi2.0-dev` (`-DHAEMO_LINUX_ATSPI`) for AT-SPI2 background CUA.
- **Wayland vs X11**:
  - **X11**: immediate standard-user `XRRGetMonitors` + `XGetImage` capture and EWMH window enumeration.
  - **Wayland**: fails closed unless an explicit `org.freedesktop.portal.ScreenCast` + PipeWire session token is granted by the desktop user (never bypasses compositor isolation).
  - **Screen Lock**: checks `systemd-logind` session state (`LOCKED=1` / `ACTIVE=0`) and fails closed when locked.

## Remaining Cross-Platform Work Before macOS/Linux GA
- Factor the Windows-only `WinDll` direct DLL calls in `native/src/win_sys.blood` behind a thin OS-conditional layer (`sys_posix.blood` for POSIX sockets/clock/process/clipboard) so `blood build` completes directly on macOS and Linux hosts without `WinDll` symbols.
- Add native `VideoToolbox` (macOS) and `VA-API` (Linux) GPU H.264 encode/decode implementations (pure-Blood HRM1 lossless delta already runs everywhere).
- Add native macOS `.app` bundle & Linux `.desktop` XDG self-install targets alongside Windows Start Menu `haemo install`.
