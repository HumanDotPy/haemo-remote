import {test} from 'node:test'
import assert from 'node:assert/strict'
import {spawnSync} from 'node:child_process'
import {request,simulator,operations} from './sdk.mjs'

const open = {version:'1',id:'a',ttlMs:1000,args:{device:'demo'}}
const action = {...open,id:'b',session:'demo-1',args:{
  window:'sample',revision:1,element:'submit',action:'invoke',mode:'background'}}
test('closed schemas reject forged grants, unbounded TTL and foreground fallback',()=>{
  for (const extra of [{admin:true},{ttlMs:0},{ttlMs:30001},{version:'2'}])
    assert.throws(()=>request('session.open',{...open,...extra}))
  assert.throws(()=>request('control.act',{...action,args:{...action.args,mode:'foreground'}}))
  assert.throws(()=>request('__proto__',open))
})
test('replay, scope, revision and revocation',()=>{
  const s = simulator(['connect','semantic'])
  assert.equal(s.call('session.open',open).result.session,action.session)
  assert.equal(s.call('control.act',action).result.simulated,true)
  assert.equal(s.call('control.act',action).error,'duplicate')
  assert.equal(s.call('control.act',{...action,id:'c',args:{...action.args,revision:2}}).error,'stale')
  assert.equal(s.call('monitor.list',{...action,id:'d',args:{}}).error,'denied')
  s.revoke()
  assert.equal(s.call('control.act',{...action,id:'e'}).error,'denied')
})
test('stdio MCP handshake and session',()=>{
  const input = [{id:1,method:'initialize'},{method:'notifications/initialized'},
    {id:2,method:'tools/list'},{id:3,method:'tools/call',params:{name:'session.open',arguments:open}}]
    .map(m=>JSON.stringify({jsonrpc:'2.0',...m})).join('\n')+'\n'
  const child = spawnSync(process.execPath,['cli.mjs','mcp-demo'],{input,encoding:'utf8'})
  assert.equal(child.status,0)
  const [,list,res] = child.stdout.trim().split('\n').map(x=>JSON.parse(x))
  assert.equal(list.result.tools.length,Object.keys(operations).length)
  assert.equal(JSON.parse(res.result.content[0].text).result.session,'demo-1')
})
