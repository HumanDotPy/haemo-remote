# Haemo Remote — UI, Aesthetic, Usability & Technical Handoff for Astra

**Status**: `v0.2.0-alpha.1` live baseline built in pure Blood `0.0.26` (`pkg/ui` + `pkg/ui/app` + `ui.tokens` + `ui.kit`), shipping as a single `SUBSYSTEM:WINDOWS` executable (`3.4 MiB`, zero console window, zero Electron/WebView).

**Source of Truth**:
- Desktop UI implementation & headless tests: [native/src/ui_app.blood](../native/src/ui_app.blood)
- Backend host, viewer, telemetry probe & CLI: [native/src/main.blood](../native/src/main.blood)
- Signed self-updater & rollback: [native/src/updater.blood](../native/src/updater.blood)
- Owner mesh auth & 6 real service surfaces: [native/src/mesh_auth.blood](../native/src/mesh_auth.blood), [native/src/mesh_services.blood](../native/src/mesh_services.blood)
- Cross-platform C ABI & macOS/Linux adapters: [native/platform/haemo_platform.h](../native/platform/haemo_platform.h), [docs/cross-platform.md](cross-platform.md)

---

## 1. Aesthetic Direction — *"Clinical Precision / Bioluminescent Mesh"*

Haemo Remote sits at the intersection of two demanding worlds: **human remote support** (where clarity and instant revocation prevent panic) and **autonomous agent mesh orchestration** (where dense live telemetry, delegation depth, and cryptographic trust must be scannable at a glance). The UI should feel like a **surgical-grade telemetry instrument**—calm, sharp, high-contrast, never cluttered or generic.

### Semantic Color Tokens (Implemented in `ui_app.blood`)

| Role | Obsidian Dark (Default) | Clinical Light | Meaning & Strict Usage Rule |
| --- | --- | --- | --- |
| Canvas | `#090C12` | `#F4F6FA` | Outer shell backdrop |
| Navigation Rail | `#0E131D` | `#E9EEF6` | Persistent 228 pt left rail |
| Surface Card | `#131926` | `#FFFFFF` | Primary workspace cards |
| Interactive Chip / Peer Card | `#1A2233` | `#F1F5F9` | Nested peer/grant/posture containers |
| Hairline Border | `#243045` | `#CBD5E1` | 1 pt crisp structural boundaries |
| **Arterial Crimson** | `#E11D48 → #881337` / `#FB7185` | `#E11D48` / `#BE123C` | Brand gradient, live host beacon, emergency Kill Switch & Revoke ONLY |
| **Bioluminescent Cyan** | `#38BDF8` | `#0284C7` | Encrypted mTLS 1.3 veins, live telemetry metrics, invite links, audit stream |
| **Verified Emerald** | `#10B981` (`BadgeTone.Ok`) | `#059669` | Verified online peers, active grants, installed state |
| **Caution Amber** | `#F59E0B` (`BadgeTone.Warn`) | `#D97706` | Offline/unreachable peers, attended-only mode, elevated `admin_jea` scope |

### Typography Hierarchy
- **Display / Visual Pairing Code**: `34 pt`, `ui.FACE_TABULAR_MONO`, `letter_spacing: 2.0` — giant fixed-width digits (`503-928`) so humans can verify MITM-free identity over voice/chat effortlessly.
- **Stage Heading (`H1`)**: `18 pt`, `ui.FACE_BOLD`.
- **Section / Card Title (`H2`)**: `13.5 pt`, `ui.FACE_SEMIBOLD`.
- **Body Copy**: `12.5 pt`, `ui.FACE_REGULAR`.
- **Technical Metadata / Telemetry / Audit**: `11.2 pt`, `ui.FACE_MONO`.

---

## 2. Information Architecture & Usability Requirements

### Spatial Layout (`1080 × 740` default, responsive down to `900 × 640`)
1. **Persistent Left Navigation Rail (`228 pt`)**:
   - Brand header (arterial crimson gradient) + version + `mTLS 1.3` posture.
   - **Local Node Posture Card**: device name, visual pairing code, live `HOSTING`/`STANDBY` and `MESH ON`/`KILLED`/`ATTENDED` badges, and a **one-click Start/Stop Host toggle** always one click away.
   - **4 Focused Workspaces**:
     1. `Fleet & Connect` — hero view: Quick Invite paste (`haemo://`), visual Peer Fleet Cards with live telemetry + 1-click **Open Viewer** / **Probe Live**, and Session Launcher.
     2. `Host & Invite` — dedicated sharing studio: giant 34 pt pairing code, copyable invite link, bind IP/port/name config, and security guarantees.
     3. `Agent Mesh` — owner policy command center: generation & mode banner, tactile **Emergency Kill Switch**, Grant Cards with per-service pill chips (`FS`, `RES`, `CMP`, `AGT`, `CUA`, `JEA`), and **Owner Enrollment Studio** with one-click safety presets (*Dev Sandbox 24h*, *Telemetry Only 7d*, *CUA Window Test 4h*).
     4. `Trust, Updates & Audit` — attended `trust.json` peers, Start Menu install/uninstall, signed self-update & verified rollback, and live audit stream.
   - **Rail Footer**: Emergency **Kill Switch** shortcut (visible whenever mesh is active!), Dark/Light theme toggle, and `INSTALLED` badge / `Install` button.
2. **Persistent Bottom Status Strip**: Every user action emits an immediate semantic badge (`OK` / `NOTICE` / `ERROR` / `INFO`) + plain-language feedback line—never silent failures.

### Non-Negotiable Usability & Safety Laws
1. **Zero Downloads / Zero CLI Friction**: Users open **Haemo Remote** from Start Menu (or macOS Applications / Linux `.desktop`), never see a black console window, never hand-copy 64-hex hashes (`haemo://name@ip:port/fp` invites handle everything), and apply signed updates in place.
2. **Unambiguous Separation of Product Modes**:
   - `attended_support` (human-to-human): always view-only by default on prompt, always enforces the visible red `STOP / REVOKE (Ctrl+Alt+Shift+End)` banner on desktop/CUA/file/input activity.
   - `owner_agent_mesh` (owner-managed fleet): explicit local approval, visible generation counter, instant one-click Kill Switch, per-service badges, and `admin_jea` strictly OFF by default with amber visual caution.
3. **Never Hide Authority**: Every grant displays who (`subject_actor` + SPKI prefix), what (`FS`/`RES`/`CMP`/`AGT`/`CUA`/`JEA`), how deep (`max_depth`), and lets the owner revoke in one click.
4. **Fail-Closed Everywhere**: Unsafe public bind IPs (`0.0.0.0`), bad fingerprints, protected windows (`WDA_EXCLUDEFROMCAPTURE`), locked desktops, password fields (`[REDACTED]`), expired/tampered update manifests, and outside-scope paths always fail closed with clear human-readable reasons.

---

## 3. Technical Foundation & Blood `pkg/ui` Notes for Astra

### Package & Build Setup (`native/package.blood`)
- **Compiler**: Blood `0.0.26`+ (`pkg/ui`, `pkg/ui/app`, `pkg/ui/tokens`).
- **Required FFI/Callback grants**:
  ```blood
  deps: [
      Dep { name: "ui", source: .Blood, allow_ffi: true, allow_callbacks: ["blood_ui_live_relayout_cb"] },
      Dep { name: "ui.app", source: .Blood, allow_ffi: true, allow_callbacks: ["blood_ui_live_relayout_cb"] },
      Dep { name: "ui.tokens", source: .Blood }
  ]
  ```
- **Windows GUI Subsystem**: `ld_flags: ["-Wl,/SUBSYSTEM:WINDOWS"]` + `windows: Windows { product, description, company }` eliminates the console flash on Start Menu launch while keeping redirected stdio pipes (`haemo mcp`, `haemo selftest`, `veins-tools.exe mesh-contract`) 100% functional.
- **Service Wiring Pattern**: Pass inline closures into `ui.app.Runner.next` so `ui_handle_msg` inherits `needs { std.sys.Env, std.sys.Fs, std.sys.Clock, std.sys.Process, WinDll, WinShim, std.Unsafe }` cleanly without violating `from {}` callback bounds. Provide `ui.WindowHost` at `main()` or inside `test` blocks.
- **Automated UI Regression Testing**: `ui.app.Runner.open_headless<ui.app.Main, UiMsg>()` runs real layout + state transition tests natively in `blood test --engine native` (see `headless_blood_desktop_ui_workflows` in `ui_app.blood`).

### Backend Services Ready to Consume Right Now
| Capability | Entry Point / API | Notes |
| --- | --- | --- |
| 16-way Concurrent Host | `run_host_server` (`scope(max_concurrency = 16)` + `Mutex<MeshRuntime>`) | Simultaneous Viewer + MCP CUA + `mesh-call` RPCs without blocking |
| Live Fleet Telemetry Probe | `probe_peer_mesh_telemetry(ip, port, pin, local, machine)` | Returns CPU cores/free, RAM, disk, policy gen, and mTLS RTT ms |
| Raider / Peer Audit Tail | `mesh-call ... --service resource --action health` | Returns sanitized `auditTotal` + `recentCuaAudit` tail |
| Per-Subagent CNG Delegation | `haemo mcp --delegation-file <PATH>` / `HAEMO_DELEGATION_FILE` | Routes remote CUA over `CHAN_MESH` with attenuated `depth=1` chain |
| Signed Self-Update & Rollback | `update_check_staged`, `update_apply_staged`, `update_rollback_installed` | ECDSA-P256 + SPKI pin + smoke check + `.old.<tick>` zero-downtime swap |
| Remote Veins Contract | `haemo mesh-contract` (`veins-tools.exe mesh-contract`) | Stable `haemo/cua-mcp-v1` + `haemo/mesh-v1` surface |

---

## 4. Ambitious Next-Phase UI Roadmap (Ideas for Astra)

The first three sections describe the current Windows UI. The last two are proposals.

1. **Fleet telemetry and live history (implemented on Windows)**
   - **Probe Live** requests one sample. **Probe Fleet Telemetry** queues all saved peers. **Live refresh** starts an immediate sweep and repeats every five seconds while Fleet or Mesh topology is open. Pause or leave both workspaces to discard queued work and ignore outstanding replies. Refresh starts off each time the app opens.
   - At most four Blood workers consume jobs through a bounded channel. The runner checks for completed tasks every 100 ms during work. A ticket per peer prevents duplicate probes and rejects late results after edits, deletion or pause.
   - Cards plot free CPU slots, available RAM and full probe elapsed time over the 60 seconds ending at the latest sample. CPU and RAM use total capacity as the scale. Probe duration includes connection setup and uses the visible peak as its scale. No line bridges a gap over ten seconds. History stays in memory. VRAM requires an additional telemetry source.
   - Probes use the lowercase computer name as actor, the saved peer name as the machine alias and the default owner grant. The host must authorize resource sampling. Each result must match the pinned connection, response channel, operation, contract and request ID. A successful sample grants no viewer or input rights.


2. **Mesh topology (Windows)**
   - Select a node or its edge to inspect the latest pinned sample. Gray indicates an unsampled or failed link. Cyan indicates a successful sample. The diagram covers direct links from this machine. It does not infer peer-to-peer connectivity.
   - The inspector shows host-wide active lease counts and total reserved CPU slots, RAM and disk. It cannot release another actor's lease.
   - The UI requests optional session data with `includeSessions` on `resource.sample`. The host only returns this projection for a directly authorized root caller. Direct desktop sessions must match the caller fingerprint. Mesh connections must match the root grant and policy generation. The response excludes the querying socket and expired paths. Each connection shows its latest authorized service and actor path. No keys, input, session tokens or window contents are included.
   - A missing session list means unavailable. An empty list means zero visible sessions. The owner must install an updated host for session reporting. Route information is advisory and cannot authorize actions.

3. **Embedded window preview and Agent Sight (Windows, first pass)**
   - Choose **Window preview**, enter the granted window title and choose **Capture window**. The host resolves the approved title substring using its existing CUA policy. Each capture makes one pinned, read-only `cua.observe` request. The five-second timer only refreshes capacity.
   - The image and accessibility geometry come from one observation. The overlay skips redacted and out-of-frame controls. The preview accepts Haemo RGB8 PNGs up to 256 KiB inline and 4,194,304 decoded pixels. Leaving the view drops the texture and invalidates pending replies.
   - **Open viewer** still launches the streaming viewer. Embedded GPU streaming, tabs, monitor switching and live agent action highlighting remain future work.
4. **Keyboard-First Command Palette (`Ctrl+K`) & Host System Tray**
   - Global `Ctrl+K` modal palette for instant jump: `Connect to raider`, `Probe fleet`, `Copy invite`, `Engage kill switch`, `Check signed update`, `Toggle theme`.
   - Optional minimize-to-tray when hosting so the host stays unobtrusive while keeping a clear live tray indicator + instant revoke menu item.
5. **Cross-Platform Parity (`pkg/ui/mac` & `pkg/ui/linux`)**
   - Factor Windows-only `WinDll` helpers (`win_sys.blood`) behind a small OS-conditional `sys_posix.blood` module so the exact same `ui_app.blood` compiles and runs natively on macOS (`Metal`/AppKit) and Linux (`Wayland`/`X11`) alongside the adapters in `native/platform/{macos,linux}/`.
