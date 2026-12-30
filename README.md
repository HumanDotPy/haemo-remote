# Haemo Remote

A standalone remote desktop project for people and agents. This repository's contract kit is a Blood SDK, CLI and synthetic MCP server. It never captures a desktop or injects input.

## Build the kit

Install [Blood 0.0.26](https://github.com/anomalyco/blood/releases/tag/v0.0.26) and a native compiler. From the repository root on Windows run

```powershell
cd kit
blood load .
blood check
blood lint
blood build -o ../haemo-kit.exe
blood test
cd ..
./haemo-kit.exe catalog
./haemo-kit.exe validate session.open '{"version":"1","id":"req1","ttlMs":5000,"args":{"device":"demo"}}'
```

On Linux omit .exe. Keep protocol/v1.json and VERSION beside the executable in their original layout. Configure an MCP client with the absolute path to the executable and the single argument mcp-demo. The server speaks newline-delimited JSON-RPC on stdio. Open device demo, then use the session to read window sample. Each request needs a fresh ID.

## Blood SDK

The [SDK](kit/src/sdk.blood) takes the parsed catalogue and params as std.json.Value. Use haemokit.validate for request validation. Construct haemokit.Simulator.new with host-authorized scopes, call the simulator and revoke the session when finished. See [executable examples](kit/src/contract_tests.blood).

The desktop team owns native endpoints, UI, media, consent, OS adapters and packaging. The integration team can independently consume the [catalogue](protocol/v1.json) and [interface](docs/interface.md). No private dependencies are required.

- [Native acceptance criteria](docs/desktop.md)
- [Benchmark plan](docs/performance.md)
- [Release workflow](docs/release.md)
- [Provenance](PROVENANCE.md)
