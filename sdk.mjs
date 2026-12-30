import operations from './protocol/v1.json' with {type:'json'}
export {operations}

// Closed subset of JSON Schema used by this catalogue.
function valid(s, v) {
  if (s.type === 'integer')
    return Number.isSafeInteger(v) && v >= s.minimum && v <= s.maximum
  if (s.type === 'string')
    return typeof v === 'string' && (s.enum ? s.enum.includes(v) : new RegExp(s.pattern).test(v))
  return s.type === 'object' && v !== null && typeof v === 'object' &&
    !Array.isArray(v) && Object.keys(v).length === s.required.length &&
    s.required.every(k => Object.hasOwn(v,k) && valid(s.properties[k],v[k]))
}

export function request(method, params) {
  if (typeof method !== 'string' || !Object.hasOwn(operations,method) ||
      !valid(operations[method].schema,params)) throw new TypeError('invalid_request')
  return {method, params: structuredClone(params)}
}

// Synthetic only. Scopes are supplied by the test host.
export function simulator(grants = []) {
  const scopes = new Set(grants)
  const seen = new Set()
  let active = false
  let revoked = false
  let serial = 0
  return {
    revoke() { revoked = true; active = false },
    call(method, params) {
      const {params:p} = request(method,params)
      const fail = error => ({id:p.id,error})
      const ok = result => ({id:p.id,result})
      if (revoked || !scopes.has(operations[method].scope)) return fail('denied')
      if (seen.has(p.id)) return fail('duplicate')
      seen.add(p.id)
      if (method === 'session.open') {
        if (active || p.args.device !== 'demo') return fail('unavailable')
        active = true
        return ok({session:'demo-'+ ++serial})
      }
      if (!active || p.session !== 'demo-'+serial) return fail('closed')
      if (method === 'session.close') { active = false; return ok({}) }
      if (method === 'monitor.list') return ok({revision:1,monitors:['main']})
      if (method === 'tree.read' && p.args.window === 'sample')
        return ok({revision:1,elements:[{element:'submit',role:'button',name:'Submit'}]})
      if (p.args.revision !== undefined && p.args.revision !== 1) return fail('stale')
      if (method === 'control.act' && p.args.window === 'sample' &&
          p.args.element === 'submit' && p.args.action === 'invoke') return ok({simulated:true})
      return fail('unsupported')
    }
  }
}
