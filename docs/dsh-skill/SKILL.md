---
name: haemo-cua
description: Use Haemo Remote's resident Blood-native computer-use MCP tools (haemo server) to observe and interact with local Windows apps or any explicitly enrolled remote machine (e.g. raider) over pinned mTLS 1.3. Runs inside regular chat and inherits the chat's active permission mode (including full-access) without DSH's separate CUA preset prompts.
---

# Haemo Blood-Native Computer Use (`haemo` MCP)

Use the `haemo` MCP server for live desktop observation and interaction on this Windows host and on any explicitly enrolled remote machine listed in `%LOCALAPPDATA%\HaemoRemote\peers.json`.

- **Division of ownership**: Remote Veins handles mesh scheduling, telemetry, and durable task orchestration. Haemo handles live local and remote desktop interaction (`cua.*` tools).
- **Permission inheritance**: Because `haemo` is attached directly to the regular chat via `dsh-mcp-client`, its tools automatically inherit your regular chat's active permission mode (`full-access` runs without separate CUA preset prompts; guarded chat prompts normally).

## Tools (`haemo` MCP server)

Call the tools exposed by the `haemo` MCP server (normalized by DSH as `mcp__haemo__cua_*`):

1. **`cua.discover`** — List monitors, permitted windows (`window`, `title`, `bounds`, `protected`, `minimized`, `revision`), desktop lock state, active foreground lease, and `enrolledMachines` from `peers.json`.
   - Omit `machine` (or pass `"local"`) to inspect this PC and see all enrolled remote machines.
   - Pass `"machine": "<alias>"` (e.g. `"raider"`) to discover permitted windows on an enrolled remote machine over pinned mTLS 1.3.
2. **`cua.observe`** — Read a window's resident UIA accessibility tree (with stable `revision`, unique `element` IDs using AutomationId or `r:<runtimeId>`, `role`, `name`, `value`, `bounds`, `patterns`, redacted passwords) and/or an isolated PNG screenshot (`includeScreenshot: true`).
   - Use `query` (substring filter) and `role` (e.g. `"button"`, `"edit"`, `"document"`) to keep observations compact on large real apps.
   - Use `diff: true` on repeated polls to skip unchanged trees.
3. **`cua.act`** — Execute a targeted action against an `element` in a `window`.
   - **Always prefer background actions first** (human cursor and foreground focus stay untouched):
     `invoke`, `toggle`, `select`, `set_value`, `type_text`, `expand`, `collapse`, `scroll_down`, `scroll_up`, `bg_click`.
   - Pass `verifyAfter: true` (with optional `verifyElement`, `expectTextContains`, `expectValue`, `expectToggle`) to verify the post-action state in one round trip.
   - Pass `revision` from `cua.observe` when you want stale-tree protection.
4. **`cua.verify`** — Poll a window's UIA tree (up to `timeoutMs`, max `5000`) until `expectTextContains`, `expectValue`, or `expectToggle` matches. Prefer this over blind sleeps.
5. **`cua.lease`** — Explicit, time-bounded (`100..30000 ms`) foreground fallback lease (`action: "acquire" | "status" | "release"`).
   - Required **only** when a control does not support background UIA patterns and you need `fg_click`, `fg_type`, or `fg_key` (named keys/chords such as `Enter`, `Tab`, `Escape`, `Backspace`, `ctrl+a`, `ctrl+c`, `ctrl+v`, `ctrl+z`, `ctrl+s`).
   - Always release the lease (`action: "release"`) as soon as the foreground step finishes.

## Recommended Workflow

1. Call `cua.discover` (no `machine` for local + enrolled machine list, or `machine: "<peer>"` for a remote peer).
2. Pick the target `window` handle (`w:<hwnd>`, `shared`, or `sample`) and call `cua.observe` with `query`/`role` (and `includeScreenshot: true` only when visual inspection is needed).
3. Perform background `cua.act` calls with `verifyAfter: true` (or follow with `cua.verify`).
4. Only if background patterns are unsupported (`unsupported`), acquire a short `cua.lease` (`leaseMs: 5000`), run `fg_click` / `fg_type` / `fg_key`, verify, and release the lease.

## Security Boundaries (Always Enforced by Haemo)

- **Explicit enrollment only**: Remote `machine` aliases must exist in `%LOCALAPPDATA%\HaemoRemote\peers.json` with a pinned 64-hex SPKI SHA-256 fingerprint, and the remote host enforces its own `trust.json`, scopes, and visible STOP/Revoke banner. Unknown or revoked machines fail closed.
- **Secure desktop & protected windows**: Locked/UAC desktops (`locked`) and `WDA_EXCLUDEFROMCAPTURE` windows (`denied`) always fail closed.
- **Password redaction**: Password fields always report `[REDACTED]` and reject `set_value` / `type_text` / `fg_type`.
- **Restricted shortcuts**: `Ctrl+Alt+Del`, `Win+L`, `Alt+F4`, and `Alt+Tab` are unconditionally blocked.
- **No arbitrary shell execution**: Haemo exposes only typed desktop observation and control primitives.
