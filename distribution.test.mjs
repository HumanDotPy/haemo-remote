import {test} from 'node:test'
import assert from 'node:assert/strict'
import {spawnSync} from 'node:child_process'
import {mkdtempSync,readFileSync,writeFileSync,rmSync} from 'node:fs'
import {tmpdir} from 'node:os'
import {join} from 'node:path'
import {createHash} from 'node:crypto'
import pkg from './package.json' with {type:'json'}

test('repeatable bundle, reject corruption, switch and recover',t=>{
  const root = mkdtempSync(join(tmpdir(),'haemo-test-'))
  t.after(()=>rmSync(root,{recursive:true,force:true}))
  const run = (...args)=>spawnSync(process.execPath,args,{
    env:{...process.env,HAEMO_DEMO_HOME:root},encoding:'utf8'})
  const build = ()=>{
    const r = run('build.mjs')
    assert.equal(r.status,0,r.stderr)
    return r.stdout.trim()
  }
  const digest = build()
  assert.equal(build(),digest)
  const file = 'dist/haemo-contract-'+pkg.version+'.json'
  const active = ()=>JSON.parse(readFileSync(join(root,'active.json'))).current.digest
  const manage = (...args)=>run('manage.mjs',...args).status
  assert.equal(manage('install',file,digest),0)
  assert.notEqual(manage('update',file,'0'.repeat(64)),0)
  assert.equal(active(),digest)
  const next = JSON.parse(readFileSync(file))
  next['sdk.mjs'] += '\n'
  const bytes = JSON.stringify(next)+'\n'
  const second = createHash('sha256').update(bytes).digest('hex')
  const path = join(root,'second.json')
  writeFileSync(path,bytes)
  assert.equal(manage('update',path,second),0)
  assert.equal(active(),second)
  assert.equal(manage('rollback'),0)
  assert.equal(active(),digest)
  assert.equal(manage('run','catalog'),0)
})
