import { operations, request, simulator } from './sdk.mjs'
import { createInterface } from 'node:readline'
import pkg from './package.json' with {type:'json'}

const demo = simulator(['connect','view','inspect','semantic'])
const send = value => console.log(JSON.stringify(value))
const [mode,method,input] = process.argv.slice(2)
if (mode === 'validate') {
  try { send(request(method,JSON.parse(input))) }
  catch { send({error:'invalid_request'}); process.exitCode = 1 }
} else if (mode === 'catalog') send(operations)
else if (mode === 'mcp-demo') {
  let stage = 0
  for await (const line of createInterface({input:process.stdin})) {
    let msg
    try { msg = JSON.parse(line) }
    catch { send({jsonrpc:'2.0',id:null,error:{code:-32700,message:'Parse error'}}); continue }
    const reply = body => send({jsonrpc:'2.0',id:msg?.id ?? null,...body})
    const error = (code,message) => reply({error:{code,message}})
    if (msg?.jsonrpc !== '2.0' || typeof msg.method !== 'string') {
      error(-32600,'Invalid Request')
      continue
    }
    if (!Object.hasOwn(msg,'id')) {
      if (stage === 1 && msg.method === 'notifications/initialized') stage = 2
      continue
    }
    if (msg.method === 'initialize' && !stage) {
      stage = 1
      reply({result:{protocolVersion:'2025-06-18',capabilities:{tools:{}},
        serverInfo:{name:'haemo-simulator',version:pkg.version}}})
    } else if (msg.method === 'ping') reply({result:{}})
    else if (stage !== 2) error(-32600,'Initialize first')
    else if (msg.method === 'tools/list') reply({result:{tools:Object.entries(operations)
      .map(([name,op])=>({name,description:'Synthetic only. Scope '+op.scope,inputSchema:op.schema}))}})
    else if (msg.method === 'tools/call') {
      try {
        const result = demo.call(msg.params.name,msg.params.arguments)
        reply({result:{content:[{type:'text',text:JSON.stringify(result)}],isError:!!result.error}})
      } catch { error(-32602,'Invalid params') }
    } else error(-32601,'Method not found')
  }
} else { console.error('Use catalog, validate METHOD JSON or mcp-demo'); process.exitCode = 2 }
