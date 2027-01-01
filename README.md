# Haemo Remote

A standalone remote desktop project for people and agents. This repository's contract kit is a Blood SDK, CLI and synthetic MCP server. It never captures a desktop or injects input.

## Windows x64 desktop preview

Download **HaemoRemote-Setup-0.2.0-alpha.5-x64.exe** from [the GitHub prerelease](https://github.com/HumanDotPy/haemo-remote/releases/tag/v0.2.0-alpha.5). Check the file's SHA-256 against a trusted release receipt before opening it. This test build verifies an embedded publisher signature on the application and manifest. The outer setup executable has no Windows Authenticode signature. Follow your Windows security policy if it blocks the download or launch.

Open the installer, confirm the per-user location, then choose **Haemo Remote** in Start. Setup preserves existing settings and rejects a replay, downgrade, different channel or an executable with a missing install record. Use a fresh Windows profile for evaluation if an older manual install occupies the destination. Keep the host providing your active connection running. Use **Settings → Apps → Installed apps** to remove the preview. Saved settings remain by default.

To build the application from the repository root in PowerShell on Windows x64, install the exact Blood version below and the Windows native build tools.

```powershell
./scripts/Assert-Blood.ps1
cd native
blood pkg fetch
blood --frozen check
blood --frozen test
blood --frozen build -o ../haemo.exe
cd ..
./haemo.exe ui
```

Building the app needs no publisher key. The [installer build](deploy/Build-HaemoInstaller.ps1) additionally requires the publisher's existing CNG key. The preview does not enable an update feed or grant remote access.

## Connecting to an older host

Desktop Viewer and the computer-use window list use different permissions. A mesh grant for one test window does not describe which desktop sessions the host has separately approved. A Dev Runner can also use a separate trust store from the installed app.

For a host that already allows input, open the pinned Viewer and choose **Session → Toggle Click Compatibility**. The title shows **Control (click compatibility)**. In this mode, stationary left and right clicks use the v1 `pointer.send` request. The viewer discards movement and drag gestures so a move cannot consume the host's local-input quiet interval. Switch back for drags. A denied click is never replayed. From the CLI, add `--click-only` alongside `--view --input`. It grants no new permissions.

## Build the kit

Install [Blood 0.0.30](https://github.com/anomalyco/blood/releases/tag/v0.0.30) and a native compiler. From the repository root on Windows run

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
