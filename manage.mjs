// Developer distribution only. The operator must authenticate the digest separately.
import {createHash} from 'node:crypto'
import {mkdirSync,mkdtempSync,readFileSync,writeFileSync,renameSync,existsSync} from 'node:fs'
import {homedir} from 'node:os'
import {join} from 'node:path'
import {spawnSync} from 'node:child_process'

const [mode,file,expected] = process.argv.slice(2)
const root = process.env.HAEMO_DEMO_HOME || join(homedir(),'.haemo-demo')
mkdirSync(root,{recursive:true,mode:0o700})
const pointer = join(root,'active.json')
const state = existsSync(pointer) ? JSON.parse(readFileSync(pointer)) : {}
const names = ['LICENSE','package.json','cli.mjs','sdk.mjs','protocol/v1.json']
const hash = data => createHash('sha256').update(data).digest('hex')
const read = dir => Object.fromEntries(names.map(n=>[n,readFileSync(join(dir,n),'utf8')]))
const verify = target => {
  if (!target || hash(JSON.stringify(read(target.dir))+'\n') !== target.digest)
    throw Error('Missing or modified distribution')
  return join(target.dir,'cli.mjs')
}
if (mode === 'run') {
  const child = spawnSync(process.execPath,[verify(state.current),...process.argv.slice(3)],{stdio:'inherit'})
  process.exitCode = child.status ?? 1
} else {
  let next
  if (mode === 'rollback') next = state.previous
  else if (mode === 'install' || mode === 'update') {
    if (!!state.current !== (mode === 'update')) throw Error('Wrong install state')
    const bytes = readFileSync(file)
    if (hash(bytes) !== expected) throw Error('Supply an independently verified SHA-256')
    const bundle = JSON.parse(bytes)
    const dir = mkdtempSync(join(root,'version-'))
    mkdirSync(join(dir,'protocol'))
    for (const name of names) writeFileSync(join(dir,name),bundle[name])
    next = {dir,digest:expected}
  } else throw Error('Use install FILE SHA256, update FILE SHA256, rollback or run ARGS')
  const check = spawnSync(process.execPath,[verify(next),'catalog'],{encoding:'utf8'})
  if (check.status !== 0 || !JSON.parse(check.stdout)['session.open']) throw Error('Smoke test failed')
  const temp = join(root,'next-'+process.pid)
  writeFileSync(temp,JSON.stringify({current:next,previous:state.current}),{flag:'wx'})
  renameSync(temp,pointer)
}
