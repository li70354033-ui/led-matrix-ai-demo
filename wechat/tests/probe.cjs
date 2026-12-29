'use strict'

// Test only the HTTP path. Never access the Mini Program config or any secret.
async function probe(endpoint, send = fetch) {
  if (typeof endpoint !== 'string' || !/^https:\/\/[a-z0-9.-]+(?:\/[a-z0-9._~/-]*)?$/i.test(endpoint)) {
    throw Error('请使用云函数的 HTTPS 完整地址，不要附带参数或凭证。')
  }
  let url
  try { url = new URL(endpoint) } catch { throw Error('请核对云函数地址。') }
  for (const withHeader of [false, true]) {
    const headers = { 'Content-Type': 'application/json' }
    if (withHeader) headers.Authorization = 'Bearer d1-20b1-probe'
    let response, body
    try {
      response = await send(url, {
        method: 'POST', headers, body: JSON.stringify({ action: 'probe' }),
        redirect: 'error', signal: AbortSignal.timeout(10000)
      })
      body = await response.json()
    } catch {
      throw Error('连接失败或响应不是 JSON，请检查云函数地址、网络和 URL 化设置。')
    }
    const ok = withHeader
      ? response.status === 200 && body?.ok === true && body.probe === 'd1-20b1-r2'
      : response.status === 401 && body?.ok === false && body.error === 'probe_header'
    if (!ok) {
      const label = withHeader ? '带测试头' : '不带测试头'
      throw Error(label + '的请求返回异常，HTTP ' + response.status + '。请检查 R2 部署、状态码和授权头转发。')
    }
  }
}

if (require.main === module) {
  probe(process.argv[2]).then(() => {
    console.log('R2 测试地址通过，401 和 200 响应符合预期。未核验微信身份或访问数据库。')
  }, err => {
    console.error(err.message)
    process.exitCode = 1
  })
}
module.exports = probe
