export const FRAME_AUDIO = 0x80
export const FRAME_VOICE = 0x08

const SAMPLE_RATE = 48000
const CHANNELS = 2
const BITRATE = 128000
const FRAME_US = 20000
const AUDIO_HEADER = 2
const TARGET_LEAD_S = 0.08
const MIN_LEAD_S = 0.02
const MAX_LEAD_S = 0.3
const MAX_ENCODE_QUEUE = 10
const OPUS = { codec: 'opus', sampleRate: SAMPLE_RATE, numberOfChannels: CHANNELS }

export const canPlayAudio = () => typeof AudioDecoder != 'undefined' && typeof AudioContext != 'undefined'
export const canShareAudio = () => typeof AudioEncoder != 'undefined' && typeof MediaStreamTrackProcessor != 'undefined'
export const canVoice = () => canPlayAudio() && canShareAudio() && !!navigator.mediaDevices?.getUserMedia

export class AudioPlayer {
  constructor(volume, muted) {
    this.ctx = new AudioContext({ sampleRate: SAMPLE_RATE, latencyHint: 'interactive' })
    this.gain = this.ctx.createGain()
    this.gain.connect(this.ctx.destination)
    this.setVolume(volume, muted)
    this.openDecoder()
  }

  openDecoder() {
    this.decoder = new AudioDecoder({
      output: data => this.play(data),
      error: () => this.openDecoder()
    })
    this.decoder.configure(OPUS)
  }

  // offset: the frame's own bytes before the audio header (the voice frame has a session id there)
  push(packet, offset = 1) {
    const bytes = new Uint8Array(packet)
    if (this.muted || bytes.length <= offset + AUDIO_HEADER || this.decoder.state != 'configured') {
      return
    }
    this.timestamp += FRAME_US
    this.decoder.decode(new EncodedAudioChunk({ type: 'key', timestamp: this.timestamp, data: bytes.subarray(offset + AUDIO_HEADER) }))
  }

  play(data) {
    const buffer = this.ctx.createBuffer(CHANNELS, data.numberOfFrames, data.sampleRate)
    for (let c = 0; c < CHANNELS; ++c) {
      data.copyTo(buffer.getChannelData(c), { planeIndex: Math.min(c, data.numberOfChannels - 1), format: 'f32-planar' })
    }
    data.close()
    const now = this.ctx.currentTime
    if (this.playhead < now + MIN_LEAD_S || this.playhead > now + MAX_LEAD_S) {
      this.playhead = now + TARGET_LEAD_S
    }
    const source = this.ctx.createBufferSource()
    source.buffer = buffer
    source.connect(this.gain)
    source.start(this.playhead)
    this.playhead += buffer.duration
  }

  setVolume(volume, muted) {
    this.muted = muted
    this.gain.gain.value = muted ? 0 : volume
    if (!muted) {
      this.ctx.resume().catch(() => {})
    }
  }

  close() {
    if (this.decoder.state != 'closed') {
      this.decoder.close()
    }
    this.ctx.close().catch(() => {})
  }

  timestamp = 0
  playhead = 0
  muted = false
}

// The voice buffer, as the app's: it starts short and grows when packets come later than it covers, and shrinks
// again (at the next pause) when the line is calm
const VOICE_LEAD_S = 0.06
const VOICE_MIN_LEAD_S = 0.04
const VOICE_GROW_S = 0.02
const VOICE_CALM_MS = 5000
// a missing packet is waited for this long at most, or until the buffer is nearly empty
const VOICE_WAIT_MS = 300
// held packets of a speaker; a jump further than this is the speaker's app starting again
const VOICE_HELD = 64
// lost packets in a row filled in with a fade of the last sound, after that silence
const VOICE_MAX_CONCEALED = 3
const after16 = (a, b) => ((a - b) << 16 >> 16) > 0

// The voice chat's speakers: one AudioContext and one gain for everyone, a decoder per speaker, so they are mixed
// together and one volume control reaches all of them. The level of the newest packets drives the speaking mark.
// Each speaker's packets are played in order: a missing one is waited for while the buffer still has sound (the
// gateway may still bring it from a copy or a resend), then given up and filled in with a fade instead of a cut.
export class VoiceMixer {
  constructor(volume, deafened) {
    this.ctx = new AudioContext({ sampleRate: SAMPLE_RATE, latencyHint: 'interactive' })
    this.master = this.ctx.createGain()
    this.master.connect(this.ctx.destination)
    this.setMaster(volume, deafened)
    this.ctx.resume().catch(() => {})
    // gaps are given up on with time too (the speaker may stop right after a loss)
    this.timer = setInterval(() => {
      for (const [session, s] of this.speakers) {
        this.drain(session, s)
      }
    }, 20)
  }

  open(session) {
    let s = this.speakers.get(session)
    if (!s) {
      s = {
        volume: 1, playhead: 0, level: 0, levelAt: 0, gain: this.ctx.createGain(),
        held: new Map(), expected: null, newest: 0, waitingSince: 0, concealRun: 0, order: [], lastPcm: null,
        lead: VOICE_LEAD_S, grownAt: performance.now(), arrivedAt: 0, givenUp: [], afterGap: false
      }
      s.gain.connect(this.master)
      this.speakers.set(session, s)
    }
    if (!s.decoder || s.decoder.state == 'closed') {
      s.order = []
      s.decoder = new AudioDecoder({
        output: data => this.decoded(session, data),
        error: () => this.reset(session)
      })
      s.decoder.configure(OPUS)
    }
    return s
  }

  reset(session) {
    const s = this.speakers.get(session)
    if (!s) {
      return
    }
    if (s.decoder && s.decoder.state != 'closed') {
      s.decoder.close()
    }
    s.decoder = null
    s.order = []
  }

  // packet starts with the 2-byte audio header (the packet's sequence), the session's id came before it
  push(session, packet) {
    const s = this.open(session)
    const bytes = new Uint8Array(packet)
    if (s.decoder.state != 'configured' || bytes.length <= AUDIO_HEADER) {
      return
    }
    const sequence = bytes[0] | (bytes[1] << 8)
    const now = performance.now()
    const gap = s.expected == null ? 0 : (sequence - s.expected) << 16 >> 16
    if (s.expected != null && gap < 0 && gap > -VOICE_HELD) {
      // already played or given up on. A given up one coming now means the buffer is shorter than the way takes
      if (s.givenUp.includes(sequence)) {
        s.givenUp = s.givenUp.filter(q => q != sequence)
        this.grow(s)
      }
      return
    }
    if (s.expected == null || gap < 0 || gap >= VOICE_HELD) {
      // the first packet, or the speaker's app started again: from this one on
      s.held.clear()
      s.expected = sequence
      s.newest = (sequence - 1) & 0xffff
      s.waitingSince = 0
      s.concealRun = 0
    }
    else if (gap == 0 && now - s.arrivedAt < VOICE_WAIT_MS && this.buffered(s) <= 0) {
      // the next one in order in the middle of talking, but the buffer already ran dry: keep more of this voice
      this.grow(s)
    }
    s.arrivedAt = now
    s.held.set(sequence, bytes.subarray(AUDIO_HEADER))
    if (after16(sequence, s.newest)) {
      s.newest = sequence
    }
    this.drain(session, s)
  }

  grow(s) {
    s.lead = Math.min(s.lead + VOICE_GROW_S, MAX_LEAD_S)
    s.grownAt = performance.now()
  }

  // what is already scheduled to play, and what is still being decoded
  buffered(s) {
    return Math.max(0, s.playhead - this.ctx.currentTime) + s.order.length * FRAME_US / 1e6
  }

  drain(session, s) {
    if (s.expected == null || !s.decoder || s.decoder.state != 'configured') {
      return
    }
    const now = performance.now()
    while (((s.newest - s.expected) << 16 >> 16) >= 0) {
      const opus = s.held.get(s.expected)
      if (opus) {
        s.held.delete(s.expected)
        s.expected = (s.expected + 1) & 0xffff
        s.waitingSince = 0
        s.order.push('d')
        s.timestamp = (s.timestamp ?? 0) + FRAME_US
        s.decoder.decode(new EncodedAudioChunk({ type: 'key', timestamp: s.timestamp, data: opus }))
        continue
      }
      if (!s.waitingSince) {
        s.waitingSince = now
      }
      const outOfTime = this.buffered(s) < 2 * FRAME_US / 1e6 || now - s.waitingSince > VOICE_WAIT_MS ||
        ((s.newest - s.expected) << 16 >> 16) >= VOICE_HELD / 2
      if (!outOfTime) {
        break
      }
      s.givenUp.push(s.expected)
      if (s.givenUp.length > 16) {
        s.givenUp.shift()
      }
      s.expected = (s.expected + 1) & 0xffff
      s.order.push('c')
    }
    this.flushConcealed(s)
  }

  // the filled in gaps that come before anything still being decoded
  flushConcealed(s) {
    while (s.order[0] == 'c') {
      s.order.shift()
      this.conceal(s)
    }
  }

  // a lost packet: the last sound again, fading out, a few in a row at most. Then silence
  conceal(s) {
    s.concealRun++
    s.afterGap = true
    if (!s.lastPcm || s.concealRun > VOICE_MAX_CONCEALED) {
      if (s.playhead > this.ctx.currentTime) {
        s.playhead += FRAME_US / 1e6
      }
      return
    }
    const frames = s.lastPcm[0].length
    const buffer = this.ctx.createBuffer(CHANNELS, frames, SAMPLE_RATE)
    const from = 0.6 / s.concealRun
    for (let c = 0; c < CHANNELS; ++c) {
      const out = buffer.getChannelData(c)
      const last = s.lastPcm[c]
      for (let i = 0; i < frames; ++i) {
        out[i] = last[i] * from * (1 - i / frames)
      }
    }
    this.schedule(s, buffer)
  }

  decoded(session, data) {
    const s = this.speakers.get(session)
    if (!s) {
      data.close()
      return
    }
    this.flushConcealed(s)
    s.order.shift()
    s.concealRun = 0
    const buffer = this.ctx.createBuffer(CHANNELS, data.numberOfFrames, data.sampleRate)
    let peak = 0
    for (let c = 0; c < CHANNELS; ++c) {
      const channel = buffer.getChannelData(c)
      data.copyTo(channel, { planeIndex: Math.min(c, data.numberOfChannels - 1), format: 'f32-planar' })
      for (let i = 0; i < channel.length; i += 4) {
        peak = Math.max(peak, Math.abs(channel[i]))
      }
    }
    data.close()
    s.lastPcm = [Float32Array.from(buffer.getChannelData(0)), Float32Array.from(buffer.getChannelData(1))]
    // after a gap the sound comes back in a few milliseconds, not with a click
    if (s.afterGap) {
      s.afterGap = false
      const ramp = Math.min(240, buffer.length)
      for (let c = 0; c < CHANNELS; ++c) {
        const channel = buffer.getChannelData(c)
        for (let i = 0; i < ramp; ++i) {
          channel[i] *= i / ramp
        }
      }
    }
    s.level = Math.max(s.level * 0.55, Math.min(peak * 3, 1))
    s.levelAt = performance.now()
    this.schedule(s, buffer)
    this.flushConcealed(s)
  }

  schedule(s, buffer) {
    const now = this.ctx.currentTime
    if (s.playhead < now + MIN_LEAD_S || s.playhead > now + MAX_LEAD_S) {
      // a calm line for a while: start the next stretch of talk with less delay
      if (performance.now() - s.grownAt > VOICE_CALM_MS && s.lead > VOICE_MIN_LEAD_S) {
        s.lead = Math.max(VOICE_MIN_LEAD_S, s.lead - VOICE_GROW_S / 2)
        s.grownAt = performance.now()
      }
      s.playhead = now + s.lead
    }
    const source = this.ctx.createBufferSource()
    source.buffer = buffer
    source.connect(s.gain)
    source.start(s.playhead)
    s.playhead += buffer.duration
  }

  setMaster(volume, deafened) {
    this.deafened = deafened
    this.master.gain.value = deafened ? 0 : volume
    if (!deafened) {
      this.ctx.resume().catch(() => {})
    }
  }

  setVolume(session, volume) {
    this.open(session).gain.gain.value = volume
  }

  remove(session) {
    const s = this.speakers.get(session)
    if (!s) {
      return
    }
    this.reset(session)
    s.gain.disconnect()
    this.speakers.delete(session)
  }

  // how loud each speaker was just now, for the speaking mark
  levels() {
    const now = performance.now()
    const out = {}
    for (const [session, s] of this.speakers) {
      const age = (now - s.levelAt) / 1000
      const value = s.level * Math.exp(-age * 2.5)
      if (value > 0.01) {
        out[session] = Math.min(1, value)
      }
    }
    return out
  }

  close() {
    clearInterval(this.timer)
    for (const session of [...this.speakers.keys()]) {
      this.remove(session)
    }
    this.ctx.close().catch(() => {})
  }

  speakers = new Map()
}

export class AudioSharer {
  constructor(track, send, onError, frame = FRAME_AUDIO) {
    this.track = track
    this.send = send
    this.onError = onError
    this.frame = frame
  }

  async start() {
    let config = { ...OPUS, bitrate: BITRATE, opus: { frameDuration: FRAME_US } }
    // the voice carries Opus's own repair data (FEC) as the app's does, so an app listening rebuilds a lost packet
    // from the next one. A browser that can't is left at plain Opus
    const repaired = { ...config, opus: { ...config.opus, useinbandfec: true, packetlossperc: 10 } }
    if (this.frame == FRAME_VOICE && (await AudioEncoder.isConfigSupported(repaired).catch(() => null))?.supported) {
      config = repaired
    }
    if (!(await AudioEncoder.isConfigSupported(config).catch(() => null))?.supported) {
      this.onError("this browser can't encode opus audio")
      return false
    }
    this.ctx = new AudioContext({ sampleRate: SAMPLE_RATE })
    const destination = this.ctx.createMediaStreamDestination()
    destination.channelCount = CHANNELS
    this.ctx.createMediaStreamSource(new MediaStream([this.track])).connect(destination)
    this.encoder = new AudioEncoder({
      output: chunk => {
        if (this.muted) {
          return
        }
        const packet = new Uint8Array(chunk.byteLength + 1)
        packet[0] = this.frame
        chunk.copyTo(packet.subarray(1))
        this.send(packet)
      },
      error: e => this.onError(e.message)
    })
    this.encoder.configure(config)
    this.reader = new MediaStreamTrackProcessor({ track: destination.stream.getAudioTracks()[0] }).readable.getReader()
    this.pump()
    return true
  }

  async pump() {
    while (!this.stopped) {
      const { value, done } = await this.reader.read()
      if (done) {
        break
      }
      if (!this.muted && this.encoder.state == 'configured' && this.encoder.encodeQueueSize < MAX_ENCODE_QUEUE) {
        this.encoder.encode(value)
      }
      value.close()
    }
  }

  stop() {
    this.stopped = true
    this.reader?.cancel().catch(() => {})
    if (this.encoder && this.encoder.state != 'closed') {
      this.encoder.close()
    }
    this.ctx?.close().catch(() => {})
  }

  stopped = false
  muted = false
}