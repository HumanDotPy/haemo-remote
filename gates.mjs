import {readFileSync} from 'node:fs'
import assert from 'node:assert/strict'
import pkg from './package.json' with {type:'json'}
import {operations} from './sdk.mjs'
assert.equal(pkg.license,'MIT')
assert.equal(Object.keys(pkg.dependencies ?? {}).length,0,'review dependencies before changing this gate')
assert.match(readFileSync('LICENSE','utf8'),/^MIT License/)
assert.match(pkg.version,/^\d+\.\d+\.\d+(-[a-z]+\.\d+)?$/)
assert.equal(Object.keys(operations).length,12)
if (process.env.GITHUB_REF_TYPE === 'tag') {
  assert.equal(process.env.GITHUB_REF_NAME,'v'+pkg.version)
  assert.match(pkg.version,/-alpha\./,'Desktop releases blocked until release review')
}
