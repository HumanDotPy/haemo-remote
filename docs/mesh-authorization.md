# All-to-All Mesh Authorization Architecture (Remote Veins + Haemo Remote + WinBlood)

This document specifies the **authorization, delegation, and OS-mechanism model** for an all-to-all owner-managed agent mesh spanning **Remote Veins** (mesh orchestration/placement), **Haemo Remote** (live remote interaction, desktop/CUA, media, device services), and **WinBlood** (Windows platform primitives).

> **Status**: Isolated design + Blood-first reference implementation and synthetic-grant tests on branch `haemo/mesh-auth-v1` ([native/src/mesh_auth.blood](file:///F:/HaemoRemote/native/src/mesh_auth.blood), [native/src/mesh_auth_tests.blood](file:///F:/HaemoRemote/native/src/mesh_auth_tests.blood)). Zero live host permissions, `trust.json` files, `protocol/v1.json`, `F:/RemoteVeins`, or Raider deployments are altered.

---

## 1. Two Strictly Separate Product Modes

A machine's local `OwnerPolicy` declares an explicit product mode. **The two modes never bleed into one another**:

| Property | Mode A: `attended_support` (TeamViewer / RustDesk) | Mode B: `owner_agent_mesh` (User-Owned Enrolled Mesh) |
| --- | --- | --- |
| Primary audience | Helping another person's machine, ad-hoc support | Owner's own fleet (`zerorequiem`, `raider`, workstations, lab boxes) |
| Session consent | Mandatory per-session human click; default view-only | Explicit local owner capability policy (`OwnerPolicy`) enrolled once per machine |
| Window / desktop access | Explicit per-window `"Share Win"` or attended consent | Named machine/service/resource/action scopes (e.g. `window:Codex`, `fs:C:/work`) |
| Mesh delegation tokens | **Unconditionally rejected (`mode_mismatch`)** | Accepted when verified against local `OwnerPolicy`, generation, TTL, and CNG signatures |
| Always-on OS guards | Visible STOP banner, secure-desktop fail-closed, `IsPassword` redaction, `WDA_EXCLUDEFROMCAPTURE` guard | Same OS guards **plus** local emergency kill switch, instant cascading revocation, secret-path hard blocks, and credential-free JSONL audit |

---

## 2. All-to-All Symmetric Capability Taxonomy

Any enrolled device can act as both caller and provider for any subset of the six symmetric service domains explicitly granted by its local owner:

| Service (`service`) | Allowed Actions (`actions`) | Resource Grammar (`resources`) | Trust / OS Boundary |
| --- | --- | --- | --- |
| `fs` | `list`, `stat`, `read`, `write`, `patch`, `digest`, `watch` | Canonical drive-rooted prefixes (`C:/work/haemo`) | Standard-user mTLS 1.3 FS service; canonical + reparse-point confinement; hard secret-file block (`.env`, `key.pem`, `trust.json`, `auth.json`, `service.json`, etc.) |
| `compute` | `build`, `test`, `check`, `run_profile`, `cancel` | Canonical workspace path or named profile (`profile:blood-build`) | Standard-user constrained build/test runner; bounded wall clock & memory; no arbitrary shell interpolation |
| `agent` | `delegate`, `status`, `observe`, `cancel` | Named harness (`harness:codex`, `harness:opencode`, `harness:dsh`) | Coordinated with Remote Veins `veins` / `veins-link`; no provider credential forwarding |
| `cua` | `discover`, `observe`, `act`, `verify`, `lease` | Named window/app (`window:Codex`, `window:Calculator`) | Resident Blood UIA + isolated `PrintWindow`; background-first; locked/secure desktop and protected windows always fail closed |
| `resource` | `sample`, `quota`, `health` | Named meter (`telemetry:capacity`, `telemetry:quota`) | Read-only hardware & allowance reporting (mirrors Remote Veins `capacity.json`) |
| `admin_jea` | `invoke`, `status` | Exact allowlisted maintenance verb ONLY (`jea:winget.upgrade`, `jea:service.restart.haemo`, `jea:firewall.tailnet_port`) | Explicitly owner-installed Windows JEA endpoint or scoped local Windows service; **arbitrary shell verbs (`powershell`, `cmd`, `bash`, `exec`, `regedit`, `schtasks`) unconditionally rejected** |

### Structural Safety Invariants
1. **No wildcard machines**: `CapabilityScope.machines` MUST list explicit machine aliases (e.g. `["raider"]`); `"*"` is rejected as invalid. A grant minted for `raider` can never authorize an action on `zerorequiem`.
2. **Boundary-safe resource confinement**: `C:/work/haemo` confines `C:/work/haemo/src/main.blood`, never `C:/work/haemo2/x`, never `..` traversal, never UNC `\\host\share`, never NTFS Alternate Data Streams (`file.txt:stream`), and never trailing-dot/space normalization tricks.
3. **Secret-path hard block**: Credential, key, and trust-store files are unconditionally blocked even under an otherwise valid `fs` root grant.

---

## 3. Non-Amplifying Attenuated Delegation Model

A lead agent (e.g. `lead-neon` or `lead-astra`) holds a **RootGrant** stored in the target machine's local `OwnerPolicy` (`raider`), bound to the lead's persisted Windows CNG ECDSA-P256 SPKI fingerprint (`subject_fp`).

When the lead spawns a subagent (e.g. `subagent-deepseek` via OpenCode Go) for a bounded task on Raider, the lead mints a signed **`DelegatedLink`** (attenuated capability token) — without needing to alter Raider's root policy and without exposing `zerorequiem`:

```mermaid
flowchart LR
    Owner["Raider Local OwnerPolicy (gen=7)"] -->|"RootGrant (raider: fs C:/work, compute, cua)"| Lead["Lead Agent (lead-neon, depth=2)"]
    Lead -->|"CNG ECDSA-P256 DelegatedLink (raider ONLY: fs C:/work/haemo, cua:Codex observe, depth=1, shorter TTL)"| Sub["Subagent (subagent-deepseek)"]
    Sub -->|"Optional Hop 2 (raider ONLY: fs C:/work/haemo/src read, depth=0)"| Leaf["Leaf Worker"]
    Sub -. "DENIED (scope_denied / machine_mismatch)" .-> ZRQ["ZeroRequiem (zero access)"]
```

Every target host verifies **all 8 invariants locally** inside [authorize_mesh_request](file:///F:/HaemoRemote/native/src/mesh_auth.blood) before executing a single byte:

1. **Mode & kill switch**: `policy.mode == "owner_agent_mesh"` and `policy.kill_switch == false`.
2. **Machine binding**: `req.machine == policy.machine_id`.
3. **OS hard boundaries**: `desktop_locked`, `protected_window`, `is_forbidden_secret_resource`, and `is_safe_jea_resource` fail closed unconditionally.
4. **Local RootGrant check**: `root_grant_id` exists in `policy.root_grants`, is not revoked, and `now_s < root.expires_unix_s`.
5. **Generation & cascading revocation**: Every hop's `root_generation == policy.policy_generation`, and no `grant_id` or `actor` anywhere in the chain appears in `revoked_grant_ids` / `revoked_actors`. Revoking a lead grant or bumping `policy_generation` immediately invalidates every delegated subagent token.
6. **Monotonic TTL, monotonic depth, and acyclicity**: `child.expires_unix_s <= parent.expires_unix_s`, `child.remaining_depth < parent.remaining_depth` (bounded `<= 4`), no duplicate `grant_id` or `subject_actor` cycles.
7. **Cryptographic CNG ECDSA-P256 chain binding**: Each hop's `issuer_pub_hex` hashes (`SHA-256`) to the parent's `subject_fp`, and `BCryptVerifySignature` verifies `sig_hex` over the canonical pipe-delimited payload (`delegated_link_canonical_payload`).
8. **Strict scope attenuation + presenter binding**: Every child `(machine, service, resource, action)` is proven a subset of parent scopes (`scope_is_attenuated_from`), and the authenticated mTLS/session caller `(presenter_actor, presenter_fp)` matches the leaf link's `(subject_actor, subject_fp)`.

---

## 4. Supported Windows OS Mechanisms (Zero UAC / Secure-Desktop Bypass)

### A. Authorized Filesystem Operations Beyond Ordinary UNC Shares
Ordinary Windows SMB/UNC shares (`\\raider\share`) are ill-suited for an agent mesh: they expose coarse share-wide ACLs, rely on Windows NTLM/Kerberos credential caching (high lateral-movement blast radius), lack per-subagent attenuated path/action/TTL scopes, cannot enforce atomic content-addressed verification, and are frequently blocked on strict tailnet/firewall policies.

**Recommended supported Blood-native mechanism**:
- Run a **standard-user mTLS 1.3 capability-scoped FS service** inside the enrolled endpoint (zero SMB server, zero Windows share exposure, zero elevation).
- On every `fs` request authorized by `authorize_mesh_request`:
  1. Open the target path with `CreateFileW` + `FILE_FLAG_OPEN_REPARSE_POINT` (or open parent directory handle by components) and verify `GetFinalPathNameByHandleW` resolves strictly inside the canonical owner-approved root directory (closing TOCTOU symlink/junction/mount-point escapes!).
  2. Enforce per-request byte caps, hard secret-file blocks, and streaming BCrypt SHA-256 verification.
  3. Perform writes via **atomic sibling temp file + `MoveFileExW(MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)`** (matching Remote Veins's durable replacement discipline).

### B. Legitimate Windows Administrative Maintenance (Without Bypassing UAC)
Routine maintenance on owner-managed Windows hosts (updating allowlisted packages via `winget`, restarting a specific allowlisted service, adjusting a specific Tailscale firewall rule, capturing ETW/WPR traces) should **never** rely on automating UAC prompts or running the agent desktop host as `Administrator`. Windows provides two clean, supported, auditable mechanisms:

| Mechanism | How It Works on Windows | Best Fit | Security Properties |
| --- | --- | --- | --- |
| **1. PowerShell JEA (Just Enough Administration)** | Owner installs a constrained WinRM/local endpoint with a Role Capability (`.psrc`) and Session Configuration (`.pssc`) using `RunAsVirtualAccount = $true`. | Standard Windows admin cmdlets (`Restart-Service`, `Get-NetFirewallRule`, Windows Update, WPR). | Native Windows OS feature; virtual ephemeral admin token; parameter-level `ValidateSet`/`ValidatePattern` allowlists; forced PowerShell transcript logging; no raw shell or arbitrary script blocks. |
| **2. Owner-Installed Scoped Service + Hardened Named Pipe** *(aligned with `zrq-jit`)* | Owner runs one explicit elevated installer to register a narrow Windows service (`NT SERVICE\HaemoMaint`) listening ONLY on a local named pipe (`\\.\pipe\haemo-maint`) with an explicit DACL granting connect rights only to the local owner's SID. | Blood-native maintenance verbs (`jea:winget.upgrade`, `jea:service.restart.haemo`, `jea:firewall.tailnet_port`, `jea:etw.capture`) with time-bounded JIT approval or explicit `admin_jea` root grants. | Zero network listener on the elevated service; standard-user Haemo endpoint authenticates the remote mTLS peer + `OwnerPolicy` + `admin_jea` scope first, then forwards only a typed, schema-validated verb over the local DACL-protected pipe; logs to Windows Event Log + restricted JSONL audit; supports automatic expiry & rollback. |

**Hard Rule**: Any administrative action outside the explicit owner-installed JEA / scoped-service allowlist **fails closed** (`unsafe_jea_verb` / `scope_denied`) and requires the local owner at the Windows UAC / secure desktop.

---

## 5. Coordination Contract with Remote Veins & WinBlood

Preserves `protocol/v1.json` and `F:/RemoteVeins` completely untouched:

| Layer | Owner | Responsibilities | Shared Coordination Fields |
| --- | --- | --- | --- |
| **Remote Veins** | Astra (`F:/RemoteVeins`) | Peer discovery hints, hardware/quota telemetry (`Offer`), durable queues/wakes/replay, advisory placement (`Registration`, `Grant`). | `node` ↔ `machine_id`, `generation` ↔ `policy_generation`, `expires` ↔ `expires_unix_s`, `actor` ↔ `subject_actor`. |
| **Haemo Remote** | Neon (`F:/HaemoRemote`) | Authoritative local `OwnerPolicy`, mTLS 1.3 transport, CNG ECDSA-P256 delegation verification (`mesh_auth.blood`), live CUA/media/FS/JEA execution, visible STOP banner & kill switch, audit. | `veins_advisory_matches_policy()` checks alignment, but **a Remote Veins task/lease NEVER grants desktop, FS, or admin authority without a valid local Haemo `OwnerPolicy` root grant**. |
| **WinBlood** | Platform layer | Reusable Windows API bindings (CNG/BCrypt, Schannel, DXGI/UIA, reparse-safe `CreateFileW`/`GetFinalPathNameByHandleW`, named-pipe DACL & JEA adapters). | Narrow OS primitives; all policy logic stays in pure Blood. |

---

## 6. One Clearly Scoped Owner Authorization Flow (For Future Rollout)

When William is ready to roll out `owner_agent_mesh` mode on an enrolled machine (e.g., Raider), the entire local enrollment is **one explicit, reversible, standard-user ceremony** (with an optional separate elevated click only if `admin_jea` is desired):

1. **Inspect & Sign Local `OwnerPolicy` (1 Explicit Local GUI/CLI Action on Target Machine)**:
   - On the target machine (e.g. Raider), William opens the local Haemo Policy Manager (or runs `haemo policy init --mode owner_agent_mesh`) and explicitly selects:
     - **Product Mode**: `owner_agent_mesh` (separate from `attended_support`)
     - **Trusted Lead Identity**: pinned CNG SPKI fingerprint of ZeroRequiem / Lead Agent (`88b441cd...`)
     - **Explicit Scopes & TTL**: e.g. `fs: C:/work` (`read,write,list,stat,patch,digest`), `compute: C:/work` (`build,test,check`), `cua: window:Codex` (`discover,observe,act,verify`), `max_depth: 2`, `expires: +7d` (leaving `zerorequiem` completely absent from Raider's grants, and leaving `admin_jea` unchecked unless explicitly opted in).
   - Haemo writes `%LOCALAPPDATA%\HaemoRemote\mesh_policy.json` (protected by the local user profile ACL), increments `policy_generation`, and prints/displays the active generation and summary.
2. **Optional Elevated Maintenance Opt-In (Separate Explicit UAC Step, Never Implicit)**:
   - Only if William checks specific `admin_jea` verbs (e.g. `jea:winget.upgrade`), a separate signed elevated installer registers either a Windows JEA `.pssc`/`.psrc` endpoint or the DACL-restricted local `HaemoMaint` service for **those exact verbs only**. Unchecked = zero elevated surface installed.
3. **Runtime Delegated Execution (Zero Repeated Window-Share Clicks Within Granted Scope)**:
   - Lead agent delegates narrow, short-lived, CNG-signed `DelegatedLink` subsets to subagents (e.g. `raider` + `C:/work/haemo` + `window:Codex` + `15 min` TTL).
   - Target machine verifies mode, kill switch, generation, revocation, CNG signatures, non-amplification, canonical confinement, and OS secure-desktop/password guards on every request, writing a credential-free audit record.
4. **Instant One-Click Revocation & Recovery**:
   - Local visible tray/banner **Kill Switch** immediately sets `kill_switch = true` (instant fail-closed for all mesh peers & subagents).
   - Revoking a single `grant_id`, revoking an `actor`, or bumping `policy_generation` immediately invalidates every delegated child token without touching `trust.json` or restarting the machine; previous policy snapshots remain archived for clean recovery.
