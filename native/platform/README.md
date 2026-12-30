# Haemo Remote — Platform Adapter Boundary

Haemo Remote keeps **all protocol validation, trust/consent policy, session state, resident computer-use (CUA) orchestration/revisions/leases (`native/src/cua.blood`), HRM1 video codec, HRA1 4:1 audio codec, hybrid video switching, chunked streaming file transfer, address book, pairing codes, MCP server, and benchmarking in pure Blood** (`native/src/cua.blood`, `native/src/*.blood`).

Only unavoidable OS SDK bindings (COM vtables, TLS/crypto C structs, GUI message-pump callbacks) live under `native/platform/<os>/`:

| Capability | Windows (`win32/` — Implemented) | macOS (`macos/` — Planned) | Linux (`linux/` — Planned) |
| --- | --- | --- | --- |
| Reviewed mTLS 1.3 + Hardware-backed Identity | `win_schannel.c` (Schannel + CNG ECDSA-P256; retire on `TODO(blood-tls-audit)`) | `Network.framework` / `Security.framework` + Keychain | OpenSSL 3 / GnuTLS + `libsecret` / TPM2 |
| Zero-Copy Display Capture + Dirty Rects | `win_com_bridge.c` & `win_gpu_h264.c` (DXGI 1.2 + D3D11) | `ScreenCaptureKit` (`SCStream`) | `xdg-desktop-portal` ScreenCast + `PipeWire` DMA-BUF |
| Hardware Video Encode / Decode / Direct Present | `win_gpu_h264.c` (`ID3D11VideoProcessor` + MF HW H.264 + DXVA + `IDXGISwapChain`) | `VideoToolbox` (`VTCompressionSession` / `VTDecompressionSession`) + `Metal` | `VA-API` / `V4L2` + `Vulkan` / `EGL` |
| Isolated Window Capture + Protected-Window Guard | `PrintWindow` + `GetWindowDisplayAffinity` (`WDA_EXCLUDEFROMCAPTURE`) | `SCContentFilter` single-window capture + window sharing policy | Portal window token + compositor occlusion |
| Desktop Lock / Secure-Desktop Fail-Closed Check | `win_com_bridge.c` (`haemo_desktop_status`: `OpenInputDesktop("Default")` + `TokenElevation`) | `CGSessionCopyCurrentDictionary` (`CGSSessionScreenIsLocked`) | `org.freedesktop.ScreenSaver` / `logind` `LockedHint` |
| Resident Background UI Tree + Pattern Actions | `win_com_bridge.c` (`haemo_uia_open`/`read_tree_v2`/`act_v2`: resident `IUIAutomation` + 18-prop `IUIAutomationCacheRequest`, `IsPassword` redaction) | Accessibility API (`AXUIElement` + `AXSecureTextField` redaction, `AXPress`/`AXValue`) | `AT-SPI2` over D-Bus (`ROLE_PASSWORD_TEXT` redaction, `Action`/`Value`/`Selection`) |
| Standard-User System Audio Loopback & Render | `win_audio_wasapi.c` (WASAPI shared-mode loopback + render, 48 kHz s16le) | `ScreenCaptureKit` audio + `CoreAudio` (`AudioUnit`) | `PipeWire` monitor node + playback stream |
| GUI Banner, Window Picker, Launcher & Viewer | `win_hwnd_bridge.c` (Win32 `WNDPROC`, `Segoe UI`, Menu Bar, `GetOpenFileNameW`) | `AppKit` (`NSWindow`, `NSMenu`, `NSOpenPanel`) | Wayland/GTK4 or `pkg/ui` |

All platform adapters must preserve the exact security invariants enforced in `native/src/policy.blood` and verified by `native/src/verify_tests.blood`:
1. Never open public wildcard listeners (`0.0.0.0`) or bypass OS consent/permissions.
2. Always maintain a visible host stop/revoke affordance (fail-closed if dismissed).
3. Respect protected/secure windows and redact password fields in UI trees.
4. Keep remote control disabled by default on attended sessions and flush held inputs on disconnect/revoke.
