import {mkdirSync,readFileSync,writeFileSync} from 'node:fs'
import {createHash} from 'node:crypto'
import pkg from './package.json' with {type:'json'}

const files = ['LICENSE','package.json','cli.mjs','sdk.mjs','protocol/v1.json']
const payload = JSON.stringify(Object.fromEntries(files.map(f=>[f,readFileSync(f,'utf8')])))+'\n'
const digest = createHash('sha256').update(payload).digest('hex')
const name = 'haemo-contract-'+pkg.version+'.json'
mkdirSync('dist',{recursive:true})
writeFileSync('dist/'+name,payload)
writeFileSync('dist/SHA256SUMS',digest+'  '+name+'\n')
console.log(digest)
