# Blood-Native Resident Computer-Use Subsystem (`cua.*`)

Haemo Remote embeds a **Blood-native, resident computer-use (CUA) subsystem** directly inside the `haemo` executable (`1.46 MiB` single binary, zero child processes). It provides the same high-level desktop automation contract locally (`haemo mcp`) and remotely over pinned Schannel mTLS 1.3 (`haemo mcp --remote <host> <port> --pin <fp>`), without requiring DeepSeek Harness, Node.js, .NET, or Swift runtimes, and without exposing arbitrary script or shell execution.

---

## 1. Architecture Comparison vs. DeepSeek Harness CUA

Design and ergonomics were informed by MIT-licensed [DeepSeek Harness `packages/computer-use`](https://github.com/deepseek-ai/deepseek-harness/tree/master/packages/computer-use) (`cua`, `cua-windows`, `cua-macos`, `cua-mcp`). Haemo takes a structurally different approach tailored for low-latency, audited, local + remote Blood-native agents:

| Dimension | DeepSeek Harness CUA (`0.4.0-rc.2`) | Haemo Blood-Native CUA (`haemo/cua-mcp-v1`) |
| --- | --- | --- |
| Runtime footprint | 10-process tree: Node/Electron Host + PTC REPL + `.NET 10` `dsh-cua-windows` IPC helper | **1 resident Blood binary** (`1.46 MiB`), zero helper subprocesses |
| Execution model | Agent writes arbitrary TypeScript executed inside `cua_run_code` REPL | **Typed declarative JSON-RPC tools** (`cua.discover`, `cua.observe`, `cua.act`, `cua.verify`, `cua.lease`); **zero arbitrary code/shell execution** |
| Local vs. Remote | Local host only | **Identical MCP & Blood API contract** locally and over pinned mTLS 1.3 (`KIND_CUA_REQ=16` / `KIND_CUA_RESP=17`) |
| UIA observation | `.NET` UIA helper over child-process IPC | Resident `IUIAutomation` + pre-built 18-property `IUIAutomationCacheRequest` (`FindAllBuildCache`) held on `HostEngine` |
| Window capture | `Windows.Graphics.Capture` (D3D11 device + frame pool per capture) | Isolated `PrintWindow(PW_RENDERFULLCONTENT)` + `WDA_EXCLUDEFROMCAPTURE` guard + pure-Blood `std.compress.deflate` PNG |
| Foreground input | App-level foreground/background mix | **Background-first UIA always**; foreground fallback strictly gated on an explicit time-bounded `cua.lease` (`input` scope + non-protected + human `inputGap`) |
| Security boundary | Local consent prompt / env flag | Explicit session scopes (`view`, `input`), revocation, protected/locked/UAC fail-closed, `IsPassword` redaction, restricted audit log |

---

## 2. Shared Local & Remote API Contract

All orchestration, policy validation, stable revision hashing, diff skipping, Base64 PNG projection, lease enforcement, and bounded post-action verification live in pure Blood ([native/src/cua.blood](file:///F:/HaemoRemote/native/src/cua.blood) and [native/src/mcp.blood](file:///F:/HaemoRemote/native/src/mcp.blood)).

All 12 preserved `protocol/v1.json` tools remain untouched alongside the 5 additive resident CUA tools (`17` tools total; `3,700 B` full `tools/list`, `2,312 B` CUA-only):

| Tool | Scope | Purpose |
| --- | --- | --- |
| `cua.discover` | `view` | Enumerate permitted device, desktop lock/elevation status, and consented windows/surfaces (respecting `allow_window_title` and active window scope). |
| `cua.observe` | `view` | Read cached UIA accessibility tree (`element`, `role`, `name`, `value`, `bounds`, `enabled`, `focused`, `redacted`, `toggleState`, `expandState`, `selected`, `patterns`) with content-hashed stable `revision` (`rev-<hex>`), optional `diff:true` unchanged-skip, and/or isolated window PNG (`includeScreenshot:true`, projected as native MCP `image/png` content block + `imageSha256`). |
| `cua.act` | `input` | Execute background-first semantic action (`invoke`, `toggle`, `select`, `set_value`, `expand`, `collapse`, `scroll_down`, `scroll_up`, `bg_click`) without moving the human cursor or stealing focus. Optional `verify` checks post-action element/text state immediately. `fg_click` requires an active `cua.lease` for the target window. |
| `cua.verify` | `view` | Bounded polling (`timeoutMs` clamped `0..5000 ms`, `pollMs` clamped `20..500 ms`) until an element exists, text appears, or a `previousRevision` changes. |
| `cua.lease` | `input` | Request, query, or revoke an explicit time-bounded (`100..30000 ms`) foreground fallback lease for a specific non-protected window, enforcing human idle `inputGap` (`quietMs`, default `1500 ms`, fail-closed if user recently touched mouse/keyboard). |

### Fail-Closed Security Invariants

1. **Protected & Secure Desktops**: `haemo_desktop_status()` checks `OpenInputDesktop` against `"Default"` and reports token elevation; locked/UAC/Winlogon desktops return `desktop_locked_or_secure` (`-21`) and fail closed.
2. **Protected Windows**: Windows with `WDA_EXCLUDEFROMCAPTURE` / `WDA_MONITOR` display affinity fail closed (`protected_window`, `-20`) on both `cua.observe` and `cua.lease`.
3. **Password Redaction**: Controls matching `UIA_IsPasswordPropertyId` or Win32 `ES_PASSWORD` redact both `name` and `value` as `[REDACTED]` and reject `set_value` (`password_control_blocked`, `-22`).
4. **No Silent Foreground Stealing**: `fg_click` is rejected with `foreground_lease_required` unless an explicit, non-expired `cua.lease` matches the window and human idle gap; leases clear automatically on session revoke/cleanup.
5. **No Arbitrary Execution**: Neither the local nor remote MCP server exposes shell, PowerShell, or arbitrary script execution.

---

## 3. Matched Benchmark Results (Windows, Consented Synthetic Target)

Measured back-to-back on the same Windows host against the consented synthetic Win32 test window (`Haemo Synthetic Target`, `406×293` / `420×300`, controls: `Submit` button, `EnableSync` checkbox, `NoteInput` edit, `StatusLabel`, and `TopSecretPassword123!` `ES_PASSWORD` edit) through each server's **actual stdio MCP entry point** (`N = 15` timed iterations per operation):

- **Haemo Local**: `haemo.exe mcp --demo-target --allow-input`
- **Haemo Remote**: `haemo.exe mcp --remote 127.0.0.1 <port> --pin <sha256>` over Schannel mTLS 1.3 loopback against a live `haemo.exe host`
- **DSH CUA Reference**: installed `dsh 0.4.0-rc.2 --profile cua-mcp` in an isolated temp `DSH_HOME` with `DSH_CUA_CONSENT=allow` targeting only `Haemo Synthetic Target`

| Metric | Haemo Local MCP | Haemo Remote MCP (mTLS 1.3) | Installed DSH CUA (`0.4.0-rc.2`) | Haemo Local vs. DSH |
| --- | ---: | ---: | ---: | ---: |
| Correctness (actions, state verify, pwd redacted, cursor/focus untouched) | **PASS** | **PASS** | **PASS** | Matched |
| Cold startup (`initialize`) | **94.93 ms** *(incl. 60 ms demo window)* | **73.75 ms** *(incl. mTLS 1.3 handshake)* | 2,319.49 ms | **24.4× faster** (Remote: **31.5×**) |
| Private RAM (Working Set) | **5.50 MiB** *(WS 22.61 MiB)* | **3.98 MiB** client *(WS 12.95 MiB)* | 606.20 MiB tree *(WS 1,052.84 MiB; `.NET` helper alone 151.35 MiB)* | **110× less RAM** (**27.5×** vs. helper alone) |
| Agent-facing MCP schema | **3,700 B** *(17 tools; 2,312 B CUA-only)* | **3,700 B** *(identical)* | 24,095 B *(5,703 B `tools/list` + 18,392 B `cua_get_api_reference`)* | **6.5× smaller** (**10.4×** CUA-only) |
| Window PNG frame bytes (`image/png`) | **5,033 B** | **5,234 B** | 5,508 B | **~9% smaller** |
| `discover` p50 / p95 | **0.15 / 0.17 ms** | **0.26 / 0.30 ms** | 44.22 / 50.73 ms | **295× faster** |
| `observe` UIA tree p50 / p95 | **21.28 / 22.63 ms** | **23.33 / 25.15 ms** | 58.59 / 63.68 ms | **2.75× faster** |
| `observe` window screenshot PNG p50 / p95 | **5.54 / 11.02 ms** | **5.76 / 8.93 ms** | 316.69 / 328.04 ms | **57.2× faster** |
| `act` background `invoke` p50 / p95 | **6.64 / 6.90 ms** | **5.78 / 6.00 ms** | 17.32 / 19.47 ms | **2.6× faster** |
| `act` background `set_value` p50 / p95 | **13.43 / 14.56 ms** | **13.93 / 15.24 ms** | 16.79 / 18.94 ms | **1.25× faster** |
| `haemo.exe` binary size | **1.46 MiB** (`1,527,808 B`) | **1.46 MiB** (same binary) | Multi-runtime Electron + Node + `.NET 10` | Single static-linked executable |

### Latency Attribution
- **Irreducible Windows UIA cross-process COM IPC**: ~`18–21 ms` for `FindAllBuildCache(TreeScope_Descendants)` across a Win32 control hierarchy; resident `IUIAutomationCacheRequest` eliminated per-property round trips (cutting tree read from `34.4 ms` down to `21.3 ms`).
- **Haemo Remote mTLS 1.3 overhead**: `+0.11 ms` on `discover`, `+2.05 ms` on full tree observation, `+0.22 ms` on PNG screenshot — proving the local and remote paths share near-identical interactive responsiveness.
- **DSH WGC screenshot cost (`316.7 ms`)**: DSH's `.NET` helper spins up a D3D11/WGC frame capture session per call, whereas Haemo's `PrintWindow` + pure-Blood PNG completes in `5.54 ms`.

---

## 4. Cross-Platform Adapter Boundary (Windows / macOS / Linux)

All CUA state, revision hashing, diff skipping, lease enforcement, audit, and MCP serialization live in platform-neutral Blood ([native/src/cua.blood](file:///F:/HaemoRemote/native/src/cua.blood)). Only five narrow C/ObjC/D-Bus primitives belong in `native/platform/<os>/`:

| Primitive | Windows (`win32/win_com_bridge.c` — Implemented) | macOS (`macos/` — Planned) | Linux (`linux/` — Planned) |
| --- | --- | --- | --- |
| `desktop_status()` | `OpenInputDesktop("Default")` + `GetTokenInformation(TokenElevation)` | `CGSessionCopyCurrentDictionary` (`CGSSessionScreenIsLocked`) | `logind` `LockedHint` / `org.freedesktop.ScreenSaver` |
| `uia_open()` / `uia_close()` | Resident `IUIAutomation` + `IUIAutomationCacheRequest` | `AXIsProcessTrusted` + per-PID `AXUIElementCreateApplication` cache | Persistent `AT-SPI2` D-Bus registry connection |
| `uia_read_tree_v2(hwnd, ...)` | `FindAllBuildCache` + `WDA_EXCLUDEFROMCAPTURE` + `IsPassword` redaction | `AXUIElementCopyMultipleAttributeValues` + `AXSecureTextField` redaction | `AT-SPI2` `GetItems` cache + `ROLE_PASSWORD_TEXT` redaction |
| `uia_act_v2(hwnd, elem, act, val)` | `FindFirst(AutomationId)` + Invoke/Toggle/Selection/Value/ExpandCollapse/Scroll | `AXUIElementPerformAction` (`AXPress`, `AXRaise`) / `AXUIElementSetAttributeValue(kAXValueAttribute)` | `AT-SPI2` `Action.DoAction`, `Value`, `Selection`, `EditableText` |
| `capture_window(hwnd)` | `PrintWindow(PW_RENDERFULLCONTENT)` + affinity check | `ScreenCaptureKit` `SCContentFilter(desktopIndependentWindow:)` | `xdg-desktop-portal` window token + `PipeWire` single-frame pull |

---

## 5. Multi-Machine Enrolled Routing, DSH Skill & Remote Veins Coordination (`protocol/v1.json` Preserved)

- **Division of ownership**: Remote Veins owns mesh scheduling, hardware/quota telemetry, and durable task orchestration (`veins` / `veins-tools` / `veins-link`). Haemo owns live local and remote desktop interaction (`cua.*` tools over pinned mTLS 1.3).
- **Multi-machine routing**: Launching `haemo mcp --peers <peers.json> [--local-all-windows] [--allow-input]` exposes local windows alongside all explicitly enrolled machines in `%LOCALAPPDATA%\HaemoRemote\peers.json` (`enrolledMachines` in `cua.discover`). Passing `"machine": "<alias>"` to any `cua.*` tool lazily dials and caches a pinned Schannel mTLS 1.3 connection (`KIND_CUA_REQ=16` / `KIND_CUA_RESP=17`), strictly failing closed on unpinned/unlisted machines (`untrusted_machine`) and evicting immediately on remote revocation.
- **Real Windows app support**: Resident `IUIAutomationCacheRequest` caches `RuntimeId` (`r:<id0>.<id1>...`) for unambiguous single-IPC addressing of unnamed/duplicate controls, extracts WinUI3/RichEdit document text via `IUIAutomationTextPattern`, filters empty layout chrome, supports `query`/`role` filtering in `cua.observe`, and provides background `type_text` plus explicit lease-gated `fg_click`/`fg_type`/`fg_key` (with restricted system shortcuts unconditionally blocked).
- **DSH Skill & `full-access` inheritance**: See [docs/dsh-skill/SKILL.md](file:///F:/HaemoRemote/docs/dsh-skill/SKILL.md). Registering `haemo mcp` via `@deepseek-ai/dsh-mcp-client` in `cordis.patch.yml` plus installing the skill under `~/.dsh/skills/haemo-cua/SKILL.md` runs Haemo's tools directly inside the regular chat session so they inherit the regular chat's permission mode (including `full-access`), unlike DSH's separate CUA preset.
- **Remote Veins contract**: Verified directly against `F:/RemoteVeins/veins-tools.exe cua-contract <haemo.exe>` (`protocol/v1.json` and `F:/RemoteVeins` untouched).
  1. **Additive Control Channel Kinds**: `KIND_CUA_REQ = 16` and `KIND_CUA_RESP = 17` on `CHAN_CONTROL` (UTF-8 JSON envelopes).
  2. **Additive Capability Flag**: Proposed `"cua_v1"` for future session negotiation; never forwarded through the Veins task gateway.
  3. **Scope Compatibility**: Reuses existing `view`/`inspect`/`window`/`semantic`/`input` scopes without expanding authority.
