// The voice chat's repair, as the app does it (client/voice_packet.h, client/voice_chat.cpp). A speaker hides copies
// of its last packets in each Opus packet's padding, so a listener fills in a lost packet from the next one. Each
// listener tells each speaker once a second how much it lost, and which packets to send again right away. The
// speaker sends more copies when someone loses more. Packets with copies are still plain Opus, so older apps and
// decoders play them as they are.

const MAGIC0 = 0xec
const MAGIC1 = 0x5a
// what a packet may grow to with its copies (well under one UDP datagram)
const MAX_SIZE = 1100
const SENT_COUNT = 64
const SEEN_COUNT = 64
// the most a report asks for again, as the protocol's Missing[16]
const MISSING_MAX = 16
// a listener's report counts for this long (it left, or runs a version without reports)
const REPORT_MS = 5000

// opus with the copies ({ back, data }) in its padding. Copies that don't fit are left out, the oldest first; a
// packet that isn't a single frame goes as it is
export function packVoice(opus, copies) {
  if (opus.length < 1 || (opus[0] & 3) != 0 || !copies.length) {
    return opus
  }
  const frame = opus.length - 1
  // the padding's own size: 3 bytes of head, then 3 + size per copy
  let padding = 3
  let used = 0
  for (; used < copies.length; ++used) {
    const add = 3 + copies[used].data.length
    // 2 bytes of code 3 header, up to 5 bytes saying the padding's size
    if (1 + 1 + 5 + frame + padding + add > MAX_SIZE || copies[used].data.length > 0xffff) {
      break
    }
    padding += add
  }
  if (!used) {
    return opus
  }
  const out = [opus[0] | 3, 0x40 | 1]
  for (let left = padding; ; ) {
    if (left > 254) {
      out.push(255)
      left -= 254
      continue
    }
    out.push(left)
    break
  }
  const head = Buffer.from(out)
  const tail = [Buffer.from([MAGIC0, MAGIC1, used])]
  for (let i = 0; i < used; ++i) {
    const c = copies[i]
    tail.push(Buffer.from([c.back, c.data.length & 0xff, c.data.length >> 8]), c.data)
  }
  return Buffer.concat([head, opus.subarray(1), ...tail])
}

// the packet's own frame as plain Opus, and the copies it carries (none from an older app)
export function unpackVoice(data) {
  const plain = { opus: data, copies: [] }
  if (data.length < 3 || (data[0] & 3) != 3 || !(data[1] & 0x40) || (data[1] & 0x3f) != 1) {
    return plain
  }
  let at = 2
  let padding = 0
  for (;;) {
    if (at >= data.length) {
      return plain
    }
    const v = data[at++]
    if (v == 255) {
      padding += 254
      continue
    }
    padding += v
    break
  }
  if (padding < 3 || padding > data.length - at) {
    return plain
  }
  const end = data.length
  let p = end - padding
  // the frame without the padding: a single frame packet (code 0) again
  const opus = Buffer.concat([Buffer.from([data[0] & ~3]), data.subarray(at, p)])
  if (data[p] != MAGIC0 || data[p + 1] != MAGIC1) {
    return { opus, copies: [] }
  }
  const count = data[p + 2]
  p += 3
  const copies = []
  for (let i = 0; i < count; ++i) {
    if (end - p < 3) {
      break
    }
    const back = data[p]
    const size = data[p + 1] | (data[p + 2] << 8)
    p += 3
    if (end - p < size || back == 0 || size == 0) {
      break
    }
    copies.push({ back, data: Buffer.from(data.subarray(p, p + size)) })
    p += size
  }
  return { opus, copies }
}

const after = (a, b) => ((a - b) & 0xffff) != 0 && ((a - b) & 0xffff) < 0x8000

// The browser's own voice going out: copies of earlier packets in each one, and what listeners lost sent again
export class VoiceSender {
  // the next packet, with as many copies as the listener losing the most needs
  pack(sequence, opus) {
    const now = Date.now()
    let worst = 0
    let reported = false
    for (const [listener, r] of this.reports) {
      if (now - r.at > REPORT_MS) {
        this.reports.delete(listener)
        continue
      }
      worst = Math.max(worst, r.loss)
      reported = true
    }
    const wanted = !reported || worst < 2 ? 1 : worst < 8 ? 2 : 3
    const copies = []
    for (let back = 1; back <= wanted; ++back) {
      const e = this.sent[((sequence - back) & 0xffff) % SENT_COUNT]
      if (!e || e.sequence != ((sequence - back) & 0xffff)) {
        break
      }
      copies.push({ back, data: e.opus })
    }
    this.sent[sequence % SENT_COUNT] = { sequence, opus: Buffer.from(opus) }
    return packVoice(opus, copies)
  }

  // a listener's report: its loss sets the copies, and what it missed goes again as it first went (no copies, it
  // has the packets around it)
  onReport(listener, loss, missing) {
    this.reports.set(listener, { loss: Math.min(loss, 100), at: Date.now() })
    const again = []
    for (const q of missing) {
      const e = this.sent[q % SENT_COUNT]
      if (e && e.sequence == q && !again.some(a => a.sequence == q)) {
        again.push(e)
      }
    }
    return again
  }

  sent = new Array(SENT_COUNT)
  reports = new Map()
}

// The voices coming in for this browser: the copies fill in what was lost, each packet is passed on once, and
// what is still missing is counted and asked for again
export class VoiceListener {
  // the packets to pass on ({ sequence, opus }), the packet itself and any lost one its copies bring
  onPacket(session, sequence, payload) {
    let s = this.speakers.get(session)
    const gap = (sequence - (s?.newest ?? 0)) << 16 >> 16
    if (!s || gap <= -SEEN_COUNT || gap >= SEEN_COUNT) {
      // the first packet, or the speaker's app started again: from this one on
      s = { newest: (sequence - 1) & 0xffff, seen: new Array(SEEN_COUNT), got: 0, missed: 0, toAsk: [], reportAt: Date.now() }
      this.speakers.set(session, s)
    }
    const out = []
    const take = (q, opus) => {
      if (s.seen[q % SEEN_COUNT] === q) {
        return
      }
      s.seen[q % SEEN_COUNT] = q
      out.push({ sequence: q, opus })
    }
    const { opus, copies } = unpackVoice(payload)
    take(sequence, opus)
    for (const c of copies) {
      take((sequence - c.back) & 0xffff, c.data)
    }
    // the ones between the newest before and this one still missing: lost, asked for again
    s.got += 1
    if (after(sequence, s.newest)) {
      for (let q = (s.newest + 1) & 0xffff; q != sequence; q = (q + 1) & 0xffff) {
        if (s.seen[q % SEEN_COUNT] === q) {
          continue
        }
        s.missed += 1
        if (s.toAsk.length < MISSING_MAX) {
          s.toAsk.push(q)
        }
      }
      s.newest = sequence
    }
    // a copy or a resend may have brought one that was going to be asked for
    s.toAsk = s.toAsk.filter(q => s.seen[q % SEEN_COUNT] !== q)
    return out
  }

  // what to tell each speaker now: right away when something is to be asked for again, else once a second
  reports() {
    const now = Date.now()
    const out = []
    for (const [session, s] of this.speakers) {
      const second = now - s.reportAt >= 1000
      if (!s.toAsk.length && !(second && s.got + s.missed > 0)) {
        continue
      }
      const total = s.got + s.missed
      out.push({ speaker: session, loss: total ? Math.min(Math.floor(s.missed * 100 / total), 100) : 0, missing: s.toAsk })
      s.toAsk = []
      if (second) {
        s.reportAt = now
        s.got = s.missed = 0
      }
    }
    return out
  }

  clear() {
    this.speakers.clear()
  }

  speakers = new Map()
}
