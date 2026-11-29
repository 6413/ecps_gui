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

// The voice chat's speakers: one AudioContext and one gain for everyone, a decoder per speaker, so they are mixed
// together and one volume control reaches all of them. The level of the newest packets drives the speaking mark.
export class VoiceMixer {
  constructor(volume, deafened) {
    this.ctx = new AudioContext({ sampleRate: SAMPLE_RATE, latencyHint: 'interactive' })
    this.master = this.ctx.createGain()
    this.master.connect(this.ctx.destination)
    this.setMaster(volume, deafened)
    this.ctx.resume().catch(() => {})
  }

  open(session) {
    let s = this.speakers.get(session)
    if (!s) {
      s = { volume: 1, playhead: 0, level: 0, levelAt: 0, gain: this.ctx.createGain() }
      s.gain.connect(this.master)
      this.speakers.set(session, s)
    }
    if (!s.decoder || s.decoder.state == 'closed') {
      s.decoder = new AudioDecoder({
        output: data => this.play(session, data),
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
  }

  // packet starts with the 2-byte audio header, the session's id came before it
  push(session, packet) {
    const s = this.open(session)
    const bytes = new Uint8Array(packet)
    if (s.decoder.state != 'configured' || bytes.length <= AUDIO_HEADER) {
      return
    }
    s.timestamp = (s.timestamp ?? 0) + FRAME_US
    s.decoder.decode(new EncodedAudioChunk({ type: 'key', timestamp: s.timestamp, data: bytes.subarray(AUDIO_HEADER) }))
  }

  play(session, data) {
    const s = this.speakers.get(session)
    if (!s) {
      data.close()
      return
    }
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
    s.level = Math.max(s.level * 0.55, Math.min(peak * 3, 1))
    s.levelAt = performance.now()
    const now = this.ctx.currentTime
    if (s.playhead < now + MIN_LEAD_S || s.playhead > now + MAX_LEAD_S) {
      s.playhead = now + TARGET_LEAD_S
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
    const config = { ...OPUS, bitrate: BITRATE, opus: { frameDuration: FRAME_US } }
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