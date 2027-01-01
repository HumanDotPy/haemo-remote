# 0.2.0-alpha.6 — Blood 0.0.30 preview

- Pin all five packages and the native UI dependency graph to Blood 0.0.30.
- Bound local and remote MCP input to 64 KiB per request. Discard oversized lines through the next newline and preserve queued requests.
- Keep the standalone desktop installer independent of enrollment and the optional Windows-managed preview.

# 0.2.0-alpha.5 — Viewer compatibility and trust lifetime

- Add Session → Toggle Click Compatibility for older hosts and handle virtual keys without scan codes.
- Check expiring trust before granting access and after a blocking receive. Confine mesh window authority to the current request.

# 0.2.0-alpha.4 — Windows desktop preview

- Per-user setup with independent payload verification and replay checks.
- Attended session cancellation on window loss, pinned transport and typed v1 dispatch.
- Exact Blood manifest checks for the native application, installer and contract kit.

# 0.1.0-alpha.2

- Native Blood protocol engine, SDK, CLI, simulator, MCP server, tests and developer installer.
- Stable v1 request catalogue.
