# Control interface v1 draft

The catalogue maps each method to its required host grant and closed JSON Schema for params. The Blood SDK validates method and params. Use one UTF-8 JSON object per line for local adapters, at most 64 KiB before parsing. MCP wraps method and params as tool name and arguments. Keep binary data off this channel. Reject malformed, duplicate-key, oversized or unknown input before dispatch. The fixture is for trusted local tests and does not implement transport limits or timers.

A route provider exposes discover(filter) → candidate device IDs and dial(device,deadline) → opaque duplex stream plus close(). Implement LAN and Tailscale address resolution first. Direct manual pairing must work without discovery. Any endpoint may initiate. An optional broker can forward ciphertext and deliver completion signals. It cannot issue grants. Bind actor, peer, session, granted scopes, target set and expiry at both authenticated endpoints. Session IDs and artifact IDs are handles, never authority. Version and capability negotiation precede dispatch. No common version means close.

Return exactly {id,result} or {id,error}. Common errors are invalid_request, incompatible, denied, closed, stale, unavailable, duplicate, expired, cancelled, indeterminate and unsupported. The CLI exits nonzero on validation error. Malformed simulator requests return invalid_request. Start a monotonic TTL on receipt, subtract elapsed time before forwarding, and check again at execution. Cancel by request ID on the authenticated control channel. Fence pending work on disconnect. Report indeterminate for uncertain side effects. Never retry input implicitly. Reject repeated IDs within a session including across reconnect. Rotate sessions before evicting deduplication state.

| Methods | Target result and behavior |
| --- | --- |
| session.open / close | {session} after local approval / {} after releases and teardown |
| monitor.list | {revision,monitors} with opaque IDs. Fetch fresh topology before streaming or sending input |
| stream.start | {stream} referencing a separate authenticated media channel |
| screen.capture / window.capture | {artifact,width,height,mime} for the granted target only |
| tree.read | {revision,elements} with stable element handles, role, redacted name and state |
| control.act | {} on success. Resolve window, revision, element and allowed pattern again at dispatch |
| pointer.send / key.send | {} after delivery. Monitor-local pixels or physical scan code. Reject out-of-range values and restricted combinations |
| clipboard.offer / file.offer | {offer} pending separate local acceptance. Direction relative to requester |

The demo supports open/close, monitor listing, a sample tree and simulated submit invocation. All other valid calls fail closed. Production discovery of window handles happens in the host-approved target picker. A future target descriptor must carry dimensions, transform and DPI. Expire handles on topology or ownership changes. Artifacts are scoped immutable blobs with digest, byte limit and expiry. Verify size and SHA-256 before exposing bytes. Never accept a remote filesystem path.

Within v1 keep request schemas stable. Negotiate extensions explicitly. Add fixtures and a new major for breaking changes. Test both a standalone route and an opaque routed stream against the same contract.
