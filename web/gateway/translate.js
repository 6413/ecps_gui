// Chat translation for the browser, as the app does it (client/gui_chat.cpp chat_translation_fetch). The browser can't
// ask these services itself (they don't allow other sites), so the gateway does. Only the messages the user asks for,
// or the people they chose to always translate, are sent.

export const BACKENDS = ['google', 'lingva', 'mymemory', 'dummy']
const TIMEOUT_MS = 15000
// a few free services don't like a burst: requests leave about 400 ms apart, two at a time at most
const SLOT_MS = 400
const IN_FLIGHT = 2
let nextSlot = 0
let inFlight = 0
const waiting = []
let dummyCalls = 0

function unescapeHtml(text) {
  return text.replace(/&(#x?[0-9a-f]+|amp|lt|gt|quot|apos|#39);/gi, (all, code) => {
    const named = { amp: '&', lt: '<', gt: '>', quot: '"', apos: "'" }[code.toLowerCase()]
    if (named) {
      return named
    }
    const n = code[1] == 'x' || code[1] == 'X' ? parseInt(code.slice(2), 16) : parseInt(code.slice(1), 10)
    return Number.isFinite(n) ? String.fromCodePoint(n) : all
  })
}

async function slot() {
  if (inFlight >= IN_FLIGHT) {
    await new Promise(resolve => waiting.push(resolve))
  }
  inFlight++
  const now = Date.now()
  const when = Math.max(now, nextSlot)
  nextSlot = when + SLOT_MS
  if (when > now) {
    await new Promise(resolve => setTimeout(resolve, when - now))
  }
}

function release() {
  inFlight--
  waiting.shift()?.()
}

async function getJson(url, service) {
  const response = await fetch(url, { headers: { 'User-Agent': 'ECPS chat translation' }, signal: AbortSignal.timeout(TIMEOUT_MS) })
  const body = await response.text()
  return { status: response.status, body, json: () => {
    try {
      return JSON.parse(body)
    }
    catch {
      throw new Error(service + ' sent an answer this version cannot read')
    }
  } }
}

// a long line goes in pieces at word ends, as the app does for MyMemory (it takes up to 500 bytes)
function splitLine(line, max) {
  const pieces = []
  let rest = line
  while (Buffer.byteLength(rest) > max) {
    let cut = rest.lastIndexOf(' ', max)
    if (cut <= 0) {
      cut = max
    }
    pieces.push(rest.slice(0, cut))
    rest = rest.slice(cut).trimStart()
  }
  if (rest) {
    pieces.push(rest)
  }
  return pieces
}

async function google(text, source, target) {
  const r = await getJson('https://clients5.google.com/translate_a/t?client=dict-chrome-ex&sl=' + encodeURIComponent(source) +
    '&tl=' + encodeURIComponent(target) + '&q=' + encodeURIComponent(text), 'Google Translate')
  if (r.status != 200) {
    throw new Error('Google Translate returned HTTP ' + r.status)
  }
  if (!r.body || r.body[0] == '<') {
    throw new Error('Google Translate refused the request. Try Lingva or MyMemory.')
  }
  const root = r.json()
  let out = '', detected = ''
  if (Array.isArray(root) && Array.isArray(root[0]) && root[0].length) {
    const first = root[0]
    if (Array.isArray(first[0])) {
      // some answers are split into sentences: [[["one", ...], ["two", ...]]]
      for (const part of first) {
        if (Array.isArray(part) && typeof part[0] == 'string') {
          out += part[0]
          if (typeof part[1] == 'string' && !detected) {
            detected = part[1]
          }
        }
      }
    }
    else if (typeof first[0] == 'string') {
      out = first[0]
      detected = typeof first[1] == 'string' ? first[1] : ''
    }
  }
  if (!out) {
    throw new Error('Google Translate returned no text')
  }
  return { text: unescapeHtml(out), detected }
}

async function myMemory(text, source, target) {
  let detected = ''
  const piece = async part => {
    const pair = (source == 'auto' ? 'autodetect' : source) + '|' + target
    const r = await getJson('https://api.mymemory.translated.net/get?q=' + encodeURIComponent(part) + '&langpair=' + encodeURIComponent(pair), 'MyMemory')
    if (r.status != 200) {
      throw new Error('MyMemory returned HTTP ' + r.status)
    }
    const root = r.json()
    const status = Number(root.responseStatus ?? 200)
    const translated = typeof root.responseData?.translatedText == 'string' ? root.responseData.translatedText : ''
    if (status != 200) {
      throw new Error((typeof root.responseDetails == 'string' && root.responseDetails) || translated || 'MyMemory refused the request')
    }
    if (translated.startsWith('MYMEMORY WARNING')) {
      throw new Error(translated)
    }
    if (!translated) {
      throw new Error('MyMemory returned no text')
    }
    if (!detected && typeof root.responseData?.detectedLanguage == 'string') {
      detected = root.responseData.detectedLanguage
    }
    return unescapeHtml(translated)
  }
  const lines = []
  for (const line of text.split('\n')) {
    const parts = []
    for (const part of line ? splitLine(line, 450) : []) {
      parts.push(await piece(part))
    }
    lines.push(parts.join(' '))
  }
  return { text: lines.join('\n'), detected }
}

async function lingva(text, source, target, address) {
  let base = String(address ?? '').trim()
  if (!base) {
    throw new Error('No Lingva address is set')
  }
  if (!base.includes('://')) {
    base = 'https://' + base
  }
  base = base.replace(/\/+$/, '')
  const r = await getJson(base + '/api/v1/' + encodeURIComponent(source) + '/' + encodeURIComponent(target) + '/' + encodeURIComponent(text), 'Lingva')
  if (r.status != 200) {
    throw new Error('Lingva returned HTTP ' + r.status + ' (the public server may be down)')
  }
  const root = r.json()
  if (typeof root.translation == 'string' && root.translation) {
    return { text: unescapeHtml(root.translation), detected: '' }
  }
  throw new Error(typeof root.error == 'string' ? root.error : 'Lingva returned no text')
}

// { text, detected } or { error }
export async function translate({ text, backend, source, target, lingva: address }) {
  text = String(text ?? '')
  source = /^[a-z-]{2,8}$/i.test(source ?? '') ? source : 'auto'
  target = /^[a-z-]{2,8}$/i.test(target ?? '') ? target : 'en'
  if (!text) {
    return { text: '', detected: '' }
  }
  if (backend == 'dummy') {
    // for trying the feature without a network: every sixth one pretends the service is rate limited
    if (dummyCalls++ % 6 == 5) {
      return { error: 'Dummy backend: rate limited. Try again in a moment.' }
    }
    return { text: '[' + target + '] ' + text, detected: source == 'auto' ? 'en' : source }
  }
  await slot()
  try {
    if (backend == 'lingva') {
      return await lingva(text, source, target, address)
    }
    if (backend == 'mymemory') {
      return await myMemory(text, source, target)
    }
    return await google(text, source, target)
  }
  catch (e) {
    return { error: e?.name == 'TimeoutError' ? 'The translation service did not answer' : (e?.message || String(e)) }
  }
  finally {
    release()
  }
}
