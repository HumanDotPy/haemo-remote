# Haemo Remote

Standalone, agent-first remote desktop project under MIT. The first alpha is a **protocol kit and simulator**. It opens no network listeners, captures no screen, sends no input and requires no mesh. There is no desktop binary yet.

## Try the contract

Use Node 24.22.1. No package installation required.

```sh
node --test
node cli.mjs catalog
node cli.mjs validate session.open '{"version":"1","id":"req1","ttlMs":5000,"args":{"device":"demo"}}'
node cli.mjs mcp-demo
```

The last command is a stdio MCP fixture. Configure a client to launch Node with the absolute path to cli.mjs and the argument mcp-demo. Open device demo, then call tree.read on window sample using the returned session. Use a fresh id for every operation. Only synthetic data is available.

```js
import { simulator } from './sdk.mjs'
const host = simulator(['connect','view'])
const call = {version:'1', id:'a', ttlMs:5000, args:{device:'demo'}}
const {result:{session}} = host.call('session.open',call)
console.log(host.call('monitor.list',{...call,id:'b',session,args:{}}))
host.revoke()
```

## Implementation handoff

The desktop team owns both native endpoints, UI, media, consent, OS adapters and packaging. Start with a local pair on two standard-user desktops and an attended view-only session. Add gated input and streaming, then accessibility, transfer and recovery. The integration team can independently consume the [tool catalogue](protocol/v1.json) and replace the simulator through the [boundary](docs/interface.md). No private dependencies or repository access required.

- [Native experience and security acceptance](docs/desktop.md)
- [Benchmark plan](docs/performance.md)
- [Build, install and release](docs/release.md)
- [Provenance](PROVENANCE.md)
