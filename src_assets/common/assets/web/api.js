async function parse(response) {
  if (response.status === 401) {
    // The session ended, e.g. because the PC was restarted
    location.reload()
  }
  const body = await response.json()
  if (!response.ok) throw new Error(body.error || `HTTP ${response.status}`)
  return body
}

export const getJson = url => fetch(url, { credentials: 'include' }).then(parse)

export const postJson = (url, body) => fetch(url, {
  credentials: 'include',
  headers: { 'Content-Type': 'application/json' },
  method: 'POST',
  body: JSON.stringify(body)
}).then(parse)

const icons = { wifi: 'fa-wifi', usb: 'fa-plug', ethernet: 'fa-network-wired' }
export const networkIcon = network => icons[network.type] ?? 'fa-globe'
