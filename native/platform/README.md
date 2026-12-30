# Haemo Remote — Platform Adapter Boundary

Haemo Remote keeps **all protocol validation, trust/consent policy, mesh authorization & delegation (`mesh_auth.blood`, `mesh_services.blood`), resident computer-use (CUA) orchestration/revisions/leases (`cua.blood`), signed self-update & rollback (`updater.blood`), HRM1 video codec, HRA1 4:1 audio codec, hybrid video switching, chunked streaming file transfer, address book, invite links, pairing codes, MCP server, and pure-Blood `pkg/ui` desktop UI (`ui_app.blood`) in pure Blood** (`native/src/*.blood`).

Only unavoidable OS SDK bindings (COM vtables, OS TLS/crypto C structs, OS display capture / accessibility APIs, and Win32 WNDPROC hooks) live under `native/platform/`, all conforming to the single canonical C ABI in [haemo_platform.h](file:///F:/HaemoRemote/native/platform/haemo_platform.h):

| Capability | Windows (`win32/` — Verified Live) | macOS (`macos/` — Adapter Implemented) | Linux (`linux/` — Adapter Implemented) |
| --- | --- | --- | --- |
| Reviewed mTLS 1.3 + ECDSA-P256 Identity | `win_schannel.c` (Schannel + CNG P-256; retire on `TODO(blood-tls-audit)`) | `mac_tls_crypto.c` (`Security.framework` P-256 + `CommonCrypto` SHA-256; OpenSSL 3 TLS 1.3 hook) | `linux_tls_crypto.c` (OpenSSL 3 `TLS1_3_VERSION` mTLS + `EVP_EC_gen("P-256")`) |
| Desktop / Window Capture | `win_com_bridge.c` + `win_gpu_h264.c` (DXGI 1.2 + D3D11 + PrintWindow) | `mac_capture_ax.c` (`CGDisplayCreateImage` + `CGWindowListCopyWindowInfo`, skips `kCGWindowSharingNone`) | `linux_capture_atspi.c` (X11/XRandR + Wayland XDG Portal fail-closed boundary) |
| Hardware Video Encode / Decode | `win_gpu_h264.c` (D3D11 VideoProcessor + MF HW H.264 + DXVA + SwapChain) | `posix_media_fallback.c` (pure-Blood HRM1 lossless delta; VideoToolbox slot) | `posix_media_fallback.c` (pure-Blood HRM1 lossless delta; VA-API slot) |
| Secure-Desktop / Lock-Screen Fail-Closed | `win_com_bridge.c` (`OpenInputDesktop("Default")` + `TokenElevation`) | `mac_capture_ax.c` (`CGSSessionScreenIsLocked` + `CGPreflightScreenCaptureAccess`) | `linux_capture_atspi.c` (`systemd-logind` `LOCKED=1` / `ACTIVE=0` check) |
| Resident Background Accessibility (CUA) | `win_com_bridge.c` (`IUIAutomation` + `IsPassword` redaction) | `mac_capture_ax.c` (`AXUIElement` + `AXSecureTextField` redaction, `AXPress`/`AXValue`) | `linux_capture_atspi.c` (`AT-SPI2` + `ATSPI_ROLE_PASSWORD_TEXT` redaction) |
| Desktop GUI | Pure Blood `pkg/ui` + `pkg/ui/app` (`ui_app.blood`, `SUBSYSTEM:WINDOWS`) | Pure Blood `pkg/ui` + `pkg/ui/app` (`ui_app.blood` via `pkg/ui/mac`) | Pure Blood `pkg/ui` + `pkg/ui/app` (`ui_app.blood` via `pkg/ui/linux`) |

All platform adapters enforce the same security invariants verified in `native/src/verify_tests.blood` and `native/src/mesh_auth_tests.blood`:
1. Never open public wildcard listeners (`0.0.0.0`) or bypass OS consent/TCC/Portal permissions.
2. Always preserve wire-compatible 65-byte uncompressed P-256 SPKI SHA-256 fingerprints and raw 64-byte `r||s` ECDSA-P256 signatures across Windows, macOS, and Linux peers.
3. Fail closed on locked/secure desktops and protected windows, and redact password fields in accessibility trees.
4. Keep remote control disabled by default on attended sessions and flush held inputs on disconnect/revoke.
