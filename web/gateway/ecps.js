// ECPS protocol client: a web user looks like any other client to the server.
// Layouts mirror prot.h (everything is packed, little endian) and
// fan/network/network_crypto.ixx.
import crypto from 'node:crypto'
import dgram from 'node:dgram'
import fs from 'node:fs'
import net from 'node:net'
import { EventEmitter } from 'node:events'
import { VoiceListener, VoiceSender } from './voice.js'

export const C2S = {
  KeepAlive: 0,
  KeyExchange: 1,
  Request_Login: 2,
  CreateChannel: 3,
  JoinChannel: 4,
  RequestChannelList: 6,
  RequestChannelSessionList: 7,
  // the host's mouse and keyboard, when it lets its viewers drive them (prot.h Channel_ScreenShare_View_ApplyToHost*)
  ViewMousePosition: 10,
  ViewMouseButton: 12,
  ViewKeyboard: 13,
  ViewToShare: 14,
  FileOffer: 16,
  FileResponse: 17,
  FileChunk: 18,
  FileAck: 19,
  FileCancel: 20,
  // sharing in a channel joined (not only the one made), and picking whose screen to watch, like the app
  SetUsername: 24,
  StreamState: 25,
  ViewWatch: 26,
  // newer servers only (the ones with channel passwords): sent only for a channel that has one, or by its host
  JoinChannelPassword: 31,
  SetChannelPassword: 32,
  // only after the server answered the chat probe: an older one closes the connection on it
  ChatSend: 33,
  // the channel a stream link leads to, without its password. The server and this gateway are released together
  JoinChannelLink: 35,
  // the bits are: 1 in the voice chat, 2 microphone muted, 4 tell me who is muted
  VoiceJoin: 30
}
// why a join failed, the server's JoinChannel_Error_Reason_t
const JOIN_ERROR = ['invalidType', 'invalidChannel', 'passwordRequired', 'wrongPassword', 'linkInactive']
const CHANNEL_PASSWORD_MAX = 64
export const S2C = {
  KeepAlive: 0,
  KeyExchange: 1,
  Response_Login: 2,
  CreateChannel_OK: 3,
  CreateChannel_Error: 4,
  JoinChannel_OK: 5,
  JoinChannel_Error: 6,
  KickedFromChannel: 7,
  ChannelList: 8,
  ChannelSessionList: 9,
  SetFlag: 10,
  ViewToShare: 16,
  FileOffer: 18,
  FileResponse: 19,
  FileChunk: 20,
  FileAck: 21,
  FileCancel: 22,
  NameResult: 26,
  Streamers: 27,
  ChatMessage: 32,
  ChatHistoryEnd: 33,
  Draw: 35,
  VoiceMembers: 31,
  VoiceMuted: 34,
  Link: 38
}
// body size of every S2C command, in protocol order
// (the file messages are Offer 178, Response 43, Chunk 4132, Ack 18, Cancel 10). The ones after them are read
// and skipped, a newer server sends them to every client: host MIDI 5, view MIDI 5, host cursor 7, the session's
// name 33 (also sent once after login), the channel's streamers 35, the log messages 7, 7 and 1041, and the voice
// chat's members 67, a chat message 1076, the chat history's end 2, who muted in the voice chat 67 and a piece of a
// drawing 149, a profile's link 15 and data 4316 and a stream link 103 (voice only goes to clients that asked for it, which this one doesn't, but a size it knows can't close
// the connection)
const S2C_SIZE = [0, 80, 8, 7, 1, 7, 1, 3, 2, 4, 3, 10, 10, 10, 12, 5, 4, 4, 178, 43, 4132, 18, 10,
  5, 5, 7, 33, 35, 7, 7, 1041, 67, 1076, 2, 67, 149, 15, 4316, 103]

// the ones after HostAudioData are asked of a newer server and ignored by an older one, so they are safe to send
const UDP_C2S = { KeepAlive: 0, HostStreamData: 1, HostAudioData: 3, VoiceData: 4, ChatProbe: 5, Rename: 6, Delete: 7, ChatChange: 8, Draw: 9, VoiceFeedback: 10 }
const UDP_S2C = { KeepAlive: 0, ViewStreamData: 1, ViewAudioData: 3, VoiceData: 4, VoiceFeedback: 5 }
// a voice report after the channel target: Target, Loss, Count and Missing[16] (prot.h Channel_Voice_Feedback)
const VOICE_FEEDBACK = 4 + 1 + 1 + 16 * 2

const TCP_HEADER = 6
const UDP_HEADER = 18
const TAG = 16
const CHUNK = 0x400
const STREAM_BODY = 3
const STREAM_HEAD = 5
const MAX_RECORD = 16384
const CHANNEL_INFO = 76
const SESSION_INFO = 53
const RESET_IDR = 2
const KEYFRAME_FLAG = 1
const CRYPTO_CONTEXT = 'ecps udp v1'
const MAX_OPUS = 1275
const NAME_MAX = 32
export const CHAT_TEXT_MAX = 1024
const DRAW_POINTS_MAX = 32
export const DRAW_END = 1
export const DRAW_CLEAR = 2
const DRAW_HELLO = 4
const NAME_RESULT = ['ok', 'taken', 'invalid', 'tooFast']

export const FRAME_KEY = 1
export const FRAME_VOICE = 0x08
export const FRAME_AUDIO = 0x80
export const AUDIO_HEADER = 2

function nonceFor(counter) {
  const nonce = Buffer.alloc(12)
  nonce.writeBigUInt64LE(BigInt(counter), 4)
  return nonce
}

export function seal(key, counter, aad, plain) {
  const c = crypto.createCipheriv('chacha20-poly1305', key, nonceFor(counter), { authTagLength: TAG })
  c.setAAD(aad, { plaintextLength: plain.length })
  const body = c.update(plain)
  c.final()
  return Buffer.concat([body, c.getAuthTag()])
}

export function open(key, counter, aad, sealed) {
  if (sealed.length < TAG) {
    return null
  }
  const body = sealed.subarray(0, sealed.length - TAG)
  try {
    const d = crypto.createDecipheriv('chacha20-poly1305', key, nonceFor(counter), { authTagLength: TAG })
    d.setAAD(aad, { plaintextLength: body.length })
    d.setAuthTag(sealed.subarray(sealed.length - TAG))
    const plain = d.update(body)
    d.final()
    return plain
  }
  catch {
    return null
  }
}

export function x25519PublicKey(raw) {
  return crypto.createPublicKey({ key: { kty: 'OKP', crv: 'X25519', x: raw.toString('base64url') }, format: 'jwk' })
}

export function newX25519() {
  const { privateKey, publicKey } = crypto.generateKeyPairSync('x25519')
  return { privateKey, publicRaw: Buffer.from(publicKey.export({ format: 'jwk' }).x, 'base64url') }
}

export function deriveKeys(privateKey, clientPublic, serverEphemeral, serverStatic) {
  const dh = Buffer.concat([
    crypto.diffieHellman({ privateKey, publicKey: x25519PublicKey(serverEphemeral) }),
    crypto.diffieHellman({ privateKey, publicKey: x25519PublicKey(serverStatic) })
  ])
  const salt = Buffer.concat([clientPublic, serverEphemeral, serverStatic])
  const keys = Buffer.from(crypto.hkdfSync('sha256', dh, salt, CRYPTO_CONTEXT, 144))
  return {
    c2s: keys.subarray(0, 32),
    s2c: keys.subarray(32, 64),
    confirm: keys.subarray(64, 80),
    tcpC2s: keys.subarray(80, 112),
    tcpS2c: keys.subarray(112, 144)
  }
}

export function parseStreamHeader(b) {
  const sequence = b[0] | (b[1] & 0xf0) << 4
  const current = (b[1] & 0x0f) | b[2] << 4
  if (current != 0) {
    return { sequence, current, size: STREAM_BODY }
  }
  return {
    sequence,
    current,
    possible: b[3] | (b[4] & 0xf0) << 4,
    flag: b[4] & 0x0f,
    size: STREAM_HEAD
  }
}

export function writeStreamHeader(sequence, current, possible, flag) {
  const b = Buffer.alloc(current == 0 ? STREAM_HEAD : STREAM_BODY)
  b[0] = sequence & 0xff
  b[1] = (sequence >> 4 & 0xf0) | (current & 0x0f)
  b[2] = current >> 4 & 0xff
  if (current == 0) {
    b[3] = possible & 0xff
    b[4] = (possible >> 4 & 0xf0) | (flag & 0x0f)
  }
  return b
}

export function writeAudioPacket(sequence, opus) {
  return Buffer.concat([u16(sequence & 0xffff), opus])
}

export function parseAudioPacket(b) {
  if (b.length <= AUDIO_HEADER) {
    return null
  }
  return { sequence: b.readUInt16LE(0), opus: b.subarray(AUDIO_HEADER) }
}

function isKeyframe(data) {
  const end = Math.min(data.length - 4, 64)
  for (let i = 0; i < end; ++i) {
    if (data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 0 && data[i + 3] == 1) {
      const type = data[i + 4] & 0x1f
      if (type == 5 || type == 7) {
        return true
      }
    }
  }
  return false
}

function u16(value) {
  const b = Buffer.alloc(2)
  b.writeUInt16LE(value)
  return b
}

// the fixed 64 byte password field: UTF-8, cut to 63 bytes so it always ends in a zero
function passwordField(password) {
  const field = Buffer.alloc(CHANNEL_PASSWORD_MAX)
  Buffer.from(String(password ?? ''), 'utf8').subarray(0, CHANNEL_PASSWORD_MAX - 1).copy(field)
  return field
}

// names and chat are UTF-8, like in the app
function cString(b) {
  const end = b.indexOf(0)
  return b.toString('utf8', 0, end < 0 ? b.length : end)
}

// UTF-8 into a fixed field, cut at a whole character so it always ends in a zero
function textField(text, size) {
  const field = Buffer.alloc(size)
  utf8Cut(String(text ?? ''), size - 1).copy(field)
  return field
}

function utf8Cut(text, max) {
  const bytes = Buffer.from(text, 'utf8')
  if (bytes.length <= max) {
    return bytes
  }
  let end = max
  // back to the start of a character
  while (end > 0 && (bytes[end] & 0xc0) == 0x80) {
    --end
  }
  return bytes.subarray(0, end)
}

function sequenceAfter(a, b) {
  const diff = (a - b) & 0xfff
  return diff != 0 && diff < 0x800
}

class ReplayWindow {
  accept(n) {
    if (n + 1024 <= this.top) {
      return false
    }
    if (this.seen.has(n)) {
      return false
    }
    this.seen.add(n)
    if (n >= this.top) {
      this.top = n + 1
    }
    if (this.seen.size > 2048) {
      for (const old of this.seen) {
        if (old + 1024 <= this.top) {
          this.seen.delete(old)
        }
      }
    }
    return true
  }
  top = 0
  seen = new Set()
}

export class EcpsClient extends EventEmitter {
  constructor(host, port, knownHostsPath) {
    super()
    this.host = host
    this.port = port
    this.knownHostsPath = knownHostsPath
  }

  connect() {
    const { privateKey, publicKey } = crypto.generateKeyPairSync('x25519')
    this.privateKey = privateKey
    this.publicKey = Buffer.from(publicKey.export({ format: 'jwk' }).x, 'base64url')

    this.tcp = net.createConnection({ host: this.host, port: this.port, noDelay: true })
    this.tcp.on('connect', () => {
      this.writeCommand(C2S.KeyExchange, this.publicKey)
    })
    this.tcp.on('data', data => this.onTcpData(data))
    this.tcp.on('error', e => this.fail(e.message))
    this.tcp.on('close', () => this.fail('connection lost'))

    this.udp = dgram.createSocket('udp4')
    this.udp.on('error', () => {})
    this.udp.on('message', msg => this.onUdp(msg))
    this.udp.connect(this.port, this.host, () => {
      try {
        this.udp.setSendBufferSize(8 << 20)
        this.udp.setRecvBufferSize(8 << 20)
      }
      catch {}
      this.udpReady = true
      this.sendUdpKeepAlive()
    })
  }

  close() {
    this.closed = true
    clearInterval(this.keepAliveTimer)
    clearInterval(this.extrasTimer)
    clearInterval(this.voiceTimer)
    this.tcp?.destroy()
    if (this.udp) {
      try {
        this.udp.close()
      }
      catch {}
    }
    this.removeAllListeners()
  }

  fail(reason) {
    if (this.closed) {
      return
    }
    this.emit('closed', reason)
    this.close()
  }

  writeCommand(command, body = Buffer.alloc(0)) {
    if (this.closed) {
      return
    }
    const packet = Buffer.alloc(TCP_HEADER + body.length)
    packet.writeUInt32LE(this.commandId++, 0)
    packet.writeUInt16LE(command, 4)
    body.copy(packet, TCP_HEADER)
    if (!this.tcpKeys) {
      this.tcp.write(packet)
      return
    }
    for (let at = 0; at < packet.length; at += MAX_RECORD) {
      const plain = packet.subarray(at, at + MAX_RECORD)
      const length = Buffer.alloc(2)
      length.writeUInt16LE(plain.length)
      this.tcp.write(Buffer.concat([length, seal(this.tcpKeys.send, this.tcpSendCounter++, length, plain)]))
    }
  }

  onTcpData(data) {
    this.rx = this.rx.length ? Buffer.concat([this.rx, data]) : data
    if (!this.tcpKeys) {
      // the key exchange reply is the only plaintext message
      if (this.rx.length < TCP_HEADER + S2C_SIZE[S2C.KeyExchange]) {
        return
      }
      const command = this.rx.readUInt16LE(4)
      if (command != S2C.KeyExchange) {
        return this.fail('unexpected reply to key exchange')
      }
      const body = this.rx.subarray(TCP_HEADER, TCP_HEADER + S2C_SIZE[S2C.KeyExchange])
      this.rx = this.rx.subarray(TCP_HEADER + S2C_SIZE[S2C.KeyExchange])
      if (!this.onKeyExchange(body)) {
        return
      }
    }
    while (this.rx.length >= 2) {
      const n = this.rx.readUInt16LE(0)
      if (n == 0 || n > MAX_RECORD) {
        return this.fail('invalid record')
      }
      if (this.rx.length < 2 + n + TAG) {
        break
      }
      const plain = open(this.tcpKeys.recv, this.tcpRecvCounter++, this.rx.subarray(0, 2), this.rx.subarray(2, 2 + n + TAG))
      if (!plain) {
        return this.fail('record authentication failed')
      }
      this.rx = this.rx.subarray(2 + n + TAG)
      this.plain = this.plain.length ? Buffer.concat([this.plain, plain]) : plain
    }
    this.parseMessages()
  }

  onKeyExchange(body) {
    const serverEphemeral = Buffer.from(body.subarray(0, 32))
    const serverStatic = Buffer.from(body.subarray(32, 64))
    const keys = deriveKeys(this.privateKey, this.publicKey, serverEphemeral, serverStatic)
    if (!crypto.timingSafeEqual(keys.confirm, body.subarray(64, 80))) {
      this.fail('server key exchange failed')
      return false
    }
    if (!this.verifyServerKey(serverStatic)) {
      return false
    }
    this.tcpKeys = { send: keys.tcpC2s, recv: keys.tcpS2c }
    this.udpKeys = { send: keys.c2s, recv: keys.s2c }
    this.writeCommand(C2S.Request_Login, Buffer.alloc(1))
    return true
  }

  // same trust model as the desktop client's known_hosts
  verifyServerKey(key) {
    const host = `${this.host}:${this.port}`
    const hex = key.toString('hex')
    let lines = []
    try {
      lines = fs.readFileSync(this.knownHostsPath, 'utf8').split('\n')
    }
    catch {}
    for (const line of lines) {
      const [h, k] = line.trim().split(/\s+/)
      if (h == host) {
        if (k != hex) {
          this.fail(`server key for ${host} changed, delete its line in ${this.knownHostsPath}`)
          return false
        }
        return true
      }
    }
    fs.appendFileSync(this.knownHostsPath, `${host} ${hex}\n`)
    console.log('pinned server key for', host, hex)
    return true
  }

  parseMessages() {
    while (this.plain.length >= TCP_HEADER) {
      const command = this.plain.readUInt16LE(4)
      if (command >= S2C_SIZE.length) {
        return this.fail('invalid command')
      }
      const size = S2C_SIZE[command]
      if (this.plain.length < TCP_HEADER + size) {
        return
      }
      const body = this.plain.subarray(TCP_HEADER, TCP_HEADER + size)
      let extra = 0
      if (command == S2C.ChannelList) {
        extra = body.readUInt16LE(0) * CHANNEL_INFO
      }
      else if (command == S2C.ChannelSessionList) {
        extra = body.readUInt16LE(2) * SESSION_INFO
      }
      if (this.plain.length < TCP_HEADER + size + extra) {
        return
      }
      const rest = this.plain.subarray(TCP_HEADER + size, TCP_HEADER + size + extra)
      this.plain = this.plain.subarray(TCP_HEADER + size + extra)
      this.onMessage(command, body, rest)
    }
  }

  onMessage(command, body, rest) {
    switch (command) {
      case S2C.Response_Login: {
        this.sessionId = body.readUInt32LE(4)
        this.loggedIn = true
        this.sendUdpKeepAlive()
        this.keepAliveTimer = setInterval(() => {
          this.writeCommand(C2S.KeepAlive)
          this.sendUdpKeepAlive()
        }, 1000)
        this.requestChannels()
        this.emit('ready')
        break
      }
      case S2C.CreateChannel_OK:
      case S2C.JoinChannel_OK: {
        const joined = command == S2C.JoinChannel_OK
        this.channel = { id: body.readUInt16LE(1), sessionId: body.readUInt32LE(3) }
        this.emit(joined ? 'joined' : 'created', this.channel.id)
        this.requestUsers(this.channel.id)
        if (joined) {
          this.requestKeyframe()
        }
        this.askChannelExtras()
        // the server answers with the voice chat's members, so the list shows before joining it
        this.probeVoice()
        break
      }
      case S2C.NameResult: {
        this.name = cString(body.subarray(1, 1 + NAME_MAX))
        this.emit('name', { result: NAME_RESULT[body[0]] ?? 'invalid', name: this.name })
        break
      }
      case S2C.ChatMessage: {
        if (body.readUInt16LE(0) != this.channel?.id) {
          break
        }
        const length = Math.min(body.readUInt16LE(50), CHAT_TEXT_MAX)
        this.emit('chat', {
          from: body.readUInt32LE(2),
          name: cString(body.subarray(6, 6 + NAME_MAX)),
          id: body.readUInt32LE(38),
          time: Number(body.readBigInt64LE(42)),
          text: body.toString('utf8', 52, 52 + length)
        })
        break
      }
      case S2C.ChatHistoryEnd: {
        if (body.readUInt16LE(0) == this.channel?.id && !this.chatKnown) {
          this.chatKnown = true
          this.emit('chatReady')
        }
        break
      }
      case S2C.Draw: {
        if (body.readUInt16LE(0) != this.channel?.id) {
          break
        }
        const flags = body[19]
        if (flags & DRAW_HELLO) {
          if (!this.drawKnown) {
            this.drawKnown = true
            this.emit('drawReady')
          }
          break
        }
        const count = Math.min(body[20], DRAW_POINTS_MAX)
        const points = []
        for (let i = 0; i < count * 2; ++i) {
          points.push(body.readUInt16LE(21 + i * 2) / 65535)
        }
        this.emit('draw', {
          from: body.readUInt32LE(2),
          source: body.readUInt32LE(6),
          stroke: body.readUInt32LE(10),
          color: body.readUInt32LE(14),
          width: body[18],
          flags: flags & (DRAW_END | DRAW_CLEAR),
          points
        })
        break
      }
      case S2C.JoinChannel_Error:
      case S2C.CreateChannel_Error: {
        this.emit('channelError', JOIN_ERROR[body[0]] ?? 'unknown', this.joining)
        break
      }
      case S2C.KickedFromChannel: {
        this.emit('kicked', body.readUInt16LE(0))
        break
      }
      case S2C.ChannelList: {
        const channels = []
        for (let i = 0; i + CHANNEL_INFO <= rest.length; i += CHANNEL_INFO) {
          const c = rest.subarray(i, i + CHANNEL_INFO)
          channels.push({
            id: c.readUInt16LE(0),
            users: c.readUInt32LE(3),
            name: cString(c.subarray(7, 71)),
            locked: c[71] != 0,
            hostSessionId: c.readUInt32LE(72)
          })
        }
        this.emit('channels', channels)
        break
      }
      case S2C.ChannelSessionList: {
        const users = []
        for (let i = 0; i + SESSION_INFO <= rest.length; i += SESSION_INFO) {
          const s = rest.subarray(i, i + SESSION_INFO)
          users.push({ sessionId: s.readUInt32LE(0), name: cString(s.subarray(12, 44)), isHost: s[44] != 0 })
        }
        this.emit('users', { channel: body.readUInt16LE(0), users })
        break
      }
      case S2C.Streamers: {
        // only a server that knows who shares sends this, and only that one knows ViewWatch and StreamState
        this.multiStream = true
        const streamers = []
        for (let i = 0; i < Math.min(body[2], 8); ++i) {
          streamers.push(body.readUInt32LE(3 + i * 4))
        }
        this.emit('streamers', { channel: body.readUInt16LE(0), streamers })
        break
      }
      case S2C.VoiceMembers: {
        const members = []
        for (let i = 0; i < Math.min(body[2], 16); ++i) {
          members.push(body.readUInt32LE(3 + i * 4))
        }
        this.emit('voiceMembers', { channel: body.readUInt16LE(0), members })
        break
      }
      case S2C.VoiceMuted: {
        const muted = []
        for (let i = 0; i < Math.min(body[2], 16); ++i) {
          muted.push(body.readUInt32LE(3 + i * 4))
        }
        this.emit('voiceMuted', { channel: body.readUInt16LE(0), muted })
        break
      }
      case S2C.Link: {
        // came by a stream link: whose stream it is
        this.emit('link', { channel: body.readUInt16LE(0), session: body.readUInt32LE(3) })
        break
      }
      case S2C.ViewToShare: {
        if (body.readUInt16LE(2) & RESET_IDR) {
          this.emit('keyframeWanted')
        }
        break
      }
      case S2C.SetFlag: {
        // the host's flags for its viewers: whether it lets them drive its mouse and keyboard
        this.emit('flag', { channel: body.readUInt16LE(0), flag: body[2] })
        break
      }
      case S2C.FileOffer:
      case S2C.FileResponse:
      case S2C.FileChunk:
      case S2C.FileAck:
      case S2C.FileCancel: {
        // the body is a view into the receive buffer, copy it for whoever handles it later
        this.emit('file', command, Buffer.from(body))
        break
      }
    }
  }

  requestChannels() {
    this.writeCommand(C2S.RequestChannelList, Buffer.alloc(1))
  }

  // the channel's id and this session's id in it, the start of every channel message
  channelTarget() {
    const b = Buffer.alloc(6)
    b.writeUInt16LE(this.channel.id, 0)
    b.writeUInt32LE(this.channel.sessionId, 2)
    return b
  }

  // the chat and the drawings are asked for over udp, a lost ask goes again. A server without them never answers,
  // and then nothing of them is sent (an older one would close the connection on a chat message)
  askChannelExtras() {
    clearInterval(this.extrasTimer)
    this.chatKnown = false
    this.drawKnown = false
    let tries = 0
    const ask = () => {
      if (!this.channel || this.closed || ++tries > 5 || (this.chatKnown && this.drawKnown)) {
        clearInterval(this.extrasTimer)
        return
      }
      if (!this.chatKnown) {
        this.writeUdp(UDP_C2S.ChatProbe, this.channelTarget())
      }
      if (!this.drawKnown) {
        this.writeDraw(0, 0, 0, DRAW_HELLO, [], this.sessionId)
      }
    }
    ask()
    this.extrasTimer = setInterval(ask, 1000)
  }

  // what this session is called, empty goes back to the server's own name for it
  setName(name) {
    this.writeCommand(C2S.SetUsername, textField(name, NAME_MAX))
  }

  sendChat(text) {
    if (!this.channel || !this.chatKnown) {
      return false
    }
    const bytes = utf8Cut(String(text ?? ''), CHAT_TEXT_MAX)
    if (!bytes.toString('utf8').trim()) {
      return false
    }
    const b = Buffer.alloc(2 + CHAT_TEXT_MAX)
    b.writeUInt16LE(bytes.length, 0)
    bytes.copy(b, 2)
    this.writeCommand(C2S.ChatSend, Buffer.concat([this.channelTarget(), b]))
    return true
  }

  // edits a message of this session's, or deletes one (empty text; the host may delete anyone's). Over udp: sent a
  // few times, the server does it once
  changeChat(id, text) {
    if (!this.channel || !this.chatKnown) {
      return
    }
    const bytes = utf8Cut(String(text ?? ''), CHAT_TEXT_MAX)
    const b = Buffer.alloc(4 + 2 + CHAT_TEXT_MAX)
    b.writeUInt32LE(id >>> 0, 0)
    b.writeUInt16LE(bytes.length, 4)
    bytes.copy(b, 6)
    this.writeUdpRepeated(UDP_C2S.ChatChange, Buffer.concat([this.channelTarget(), b]))
  }

  // only the host: a new name for the channel (empty gives back the host's own), or deleting it
  renameChannel(name) {
    if (this.channel) {
      this.writeUdpRepeated(UDP_C2S.Rename, Buffer.concat([this.channelTarget(), textField(name, NAME_MAX)]))
    }
  }

  deleteChannel() {
    if (this.channel) {
      this.writeUdpRepeated(UDP_C2S.Delete, this.channelTarget())
    }
  }

  writeUdpRepeated(command, body, copies = 3) {
    for (let i = 0; i < copies; ++i) {
      setTimeout(() => this.writeUdp(command, body), i * 150)
    }
  }

  // a piece of a line on Source's screen: points are x, y pairs 0..1. A Clear goes three times
  draw(source, stroke, color, width, flags, points) {
    if (!this.channel || !this.drawKnown) {
      return
    }
    const copies = flags & DRAW_CLEAR ? 3 : 1
    for (let i = 0; i < copies; ++i) {
      this.writeDraw(stroke, color, width, flags & (DRAW_END | DRAW_CLEAR), points, source)
    }
  }

  writeDraw(stroke, color, width, flags, points, source) {
    const count = Math.min(Math.floor(points.length / 2), DRAW_POINTS_MAX)
    const b = Buffer.alloc(4 + 4 + 4 + 1 + 1 + 1 + DRAW_POINTS_MAX * 4)
    b.writeUInt32LE(source >>> 0, 0)
    b.writeUInt32LE(stroke >>> 0, 4)
    b.writeUInt32LE(color >>> 0, 8)
    b[12] = Math.min(Math.max(width | 0, 1), 40)
    b[13] = flags
    b[14] = count
    for (let i = 0; i < count * 2; ++i) {
      const v = Number(points[i])
      b.writeUInt16LE(Math.round(Math.min(Math.max(Number.isFinite(v) ? v : 0, 0), 1) * 65535), 15 + i * 2)
    }
    this.writeUdp(UDP_C2S.Draw, Buffer.concat([this.channelTarget(), b]))
  }

  requestUsers(channel) {
    this.writeCommand(C2S.RequestChannelSessionList, u16(channel))
  }

  createChannel() {
    this.writeCommand(C2S.CreateChannel, Buffer.alloc(1))
  }

  // with a password only when one is given: a server without channel passwords doesn't know that command
  join(channel, password) {
    this.joining = channel
    if (password) {
      this.writeCommand(C2S.JoinChannelPassword, Buffer.concat([u16(channel), passwordField(password)]))
    }
    else {
      this.writeCommand(C2S.JoinChannel, u16(channel))
    }
  }

  joinLink(key) {
    this.joining = null
    this.writeCommand(C2S.JoinChannelLink, key)
  }

  // whose screen to receive, null for the channel's host. What came from the one before is dropped, the new one's
  // stream starts at a keyframe
  watch(source) {
    if (!this.channel || !this.multiStream) {
      return
    }
    const b = Buffer.alloc(11)
    b.writeUInt16LE(this.channel.id, 0)
    b.writeUInt32LE(this.channel.sessionId, 2)
    b[6] = source == null ? 0 : 1
    b.writeUInt32LE(source ?? 0, 7)
    this.writeCommand(C2S.ViewWatch, b)
    this.frames = new Map()
    this.lastDelivered = -1
    this.waitingForKeyframe = true
    this.lastKeyframeRequest = 0
    this.requestKeyframe()
  }

  // says this session started or stopped sharing, so it shows in everyone's list of who shares
  setStreaming(streaming) {
    if (!this.channel || !this.multiStream) {
      return
    }
    const b = Buffer.alloc(7)
    b.writeUInt16LE(this.channel.id, 0)
    b.writeUInt32LE(this.channel.sessionId, 2)
    b[6] = streaming ? 1 : 0
    this.writeCommand(C2S.StreamState, b)
    if (!streaming) {
      this.sendQueue.length = 0
    }
  }

  // only the channel's host may, an empty password removes it
  setPassword(channel, password) {
    this.writeCommand(C2S.SetChannelPassword, Buffer.concat([u16(channel), passwordField(password)]))
  }

  requestKeyframe() {
    const now = Date.now()
    if (!this.channel || now - this.lastKeyframeRequest < 300) {
      return
    }
    this.lastKeyframeRequest = now
    this.writeCommand(C2S.ViewToShare, Buffer.concat([u16(this.channel.id), u16(RESET_IDR)]))
  }

  writeUdp(command, body) {
    if (!this.udpReady || !this.udpKeys || !this.loggedIn || this.closed) {
      return
    }
    const nonce = this.udpSendNonce++
    const header = Buffer.alloc(UDP_HEADER)
    header.writeUInt32LE(this.sessionId, 0)
    header.writeBigUInt64LE(BigInt(nonce), 8)
    header.writeUInt16LE(command, 16)
    this.udp.send(Buffer.concat([header, seal(this.udpKeys.send, nonce, header, body)]))
  }

  sendUdpKeepAlive() {
    this.writeUdp(UDP_C2S.KeepAlive, Buffer.alloc(0))
  }

  onUdp(msg) {
    if (msg.length < UDP_HEADER + TAG || !this.udpKeys || msg.readUInt32LE(0) != this.sessionId) {
      return
    }
    const header = msg.subarray(0, UDP_HEADER)
    const nonce = msg.readBigUInt64LE(8)
    const plain = open(this.udpKeys.recv, nonce, header, msg.subarray(UDP_HEADER))
    if (!plain || !this.udpReplay.accept(Number(nonce))) {
      return
    }
    const command = msg.readUInt16LE(16)
    if (plain.length < 2 || plain.readUInt16LE(0) != this.channel?.id) {
      return
    }
    if (command == UDP_S2C.ViewStreamData && plain.length >= 2 + STREAM_BODY) {
      this.onStreamPacket(plain.subarray(2))
    }
    else if (command == UDP_S2C.ViewAudioData && parseAudioPacket(plain.subarray(2))) {
      this.emit('audio', plain.subarray(2))
    }
    else if (command == UDP_S2C.VoiceData && plain.length >= 2 + 4 + 2 + 1) {
      // the session id, then the same audio header and Opus the stream's sound has. The copies a packet carries
      // bring back lost ones: each packet goes to the browser once, as plain Opus with its own sequence
      const session = plain.readUInt32LE(2)
      const sequence = plain.readUInt16LE(6)
      for (const p of this.voiceListener.onPacket(session, sequence, plain.subarray(8))) {
        const head = Buffer.alloc(6)
        head.writeUInt32LE(session, 0)
        head.writeUInt16LE(p.sequence, 4)
        this.emit('voice', Buffer.concat([head, p.opus]))
      }
    }
    else if (command == UDP_S2C.VoiceFeedback && plain.length >= 2 + VOICE_FEEDBACK) {
      // a listener's report on this browser's voice (Source, Loss, Count, Missing): what it missed goes again now,
      // and its loss sets how many copies each packet carries
      const count = Math.min(plain[7], 16)
      const missing = []
      for (let i = 0; i < count; ++i) {
        missing.push(plain.readUInt16LE(8 + i * 2))
      }
      for (const e of this.voiceSender.onReport(plain.readUInt32LE(2), plain[6], missing)) {
        this.writeVoice(e.sequence, e.opus)
      }
    }
  }

  onStreamPacket(packet) {
    const head = parseStreamHeader(packet)
    if (packet.length < head.size) {
      return
    }
    if (this.lastDelivered >= 0 && !sequenceAfter(head.sequence, this.lastDelivered)) {
      return
    }
    let frame = this.frames.get(head.sequence)
    if (!frame) {
      frame = { chunks: new Map(), possible: -1, flag: 0, size: 0 }
      this.frames.set(head.sequence, frame)
    }
    if (frame.chunks.has(head.current)) {
      return
    }
    if (head.current == 0) {
      frame.possible = head.possible
      frame.flag = head.flag
    }
    const data = packet.subarray(head.size)
    frame.chunks.set(head.current, data)
    frame.size += data.length
    if (frame.chunks.size == frame.possible) {
      this.completeFrame(head.sequence, frame)
    }
    else if (this.frames.size > 8) {
      // frames this far behind lost a packet for good
      this.dropOldestFrame()
    }
  }

  dropOldestFrame() {
    let oldest = -1
    for (const sequence of this.frames.keys()) {
      if (oldest < 0 || sequenceAfter(oldest, sequence)) {
        oldest = sequence
      }
    }
    this.frames.delete(oldest)
    this.lastDelivered = oldest
    this.waitingForKeyframe = true
    this.requestKeyframe()
  }

  completeFrame(sequence, frame) {
    for (const other of this.frames.keys()) {
      if (sequenceAfter(sequence, other)) {
        this.frames.delete(other)
        this.waitingForKeyframe = true
      }
    }
    this.frames.delete(sequence)
    this.lastDelivered = sequence

    const data = Buffer.alloc(frame.size)
    let at = 0
    for (let i = 0; i < frame.possible; ++i) {
      const chunk = frame.chunks.get(i)
      chunk.copy(data, at)
      at += chunk.length
    }
    const keyframe = (frame.flag & KEYFRAME_FLAG) != 0 || isKeyframe(data)
    if (this.waitingForKeyframe && !keyframe) {
      this.requestKeyframe()
      return
    }
    this.waitingForKeyframe = false
    this.emit('frame', data, keyframe)
  }

  // host side: a frame from the browser's encoder
  sendFrame(data, keyframe) {
    if (!this.channel) {
      return false
    }
    if (this.sendQueue.length > 4 && !keyframe) {
      return false
    }
    if (keyframe) {
      this.sendQueue.length = 0
    }
    this.sendQueue.push({ data, keyframe })
    if (!this.sending) {
      this.sending = true
      this.pumpFrames()
    }
    return true
  }

  sendAudio(opus) {
    if (!this.channel || !opus.length || opus.length > MAX_OPUS) {
      return
    }
    const target = Buffer.alloc(6)
    target.writeUInt16LE(this.channel.id, 0)
    target.writeUInt32LE(this.channel.sessionId, 2)
    this.writeUdp(UDP_C2S.HostAudioData, Buffer.concat([target, writeAudioPacket(this.audioSequence++, opus)]))
    this.audioSequence &= 0xffff
  }

  // in or out of the channel's voice chat. A mute is joined with bit 2, so the server tells who is muted; bit 4 asks
  // it to tell this session who is
  voiceJoin(joined, muted) {
    if (!this.channel) {
      return
    }
    const b = Buffer.alloc(7)
    b.writeUInt16LE(this.channel.id, 0)
    b.writeUInt32LE(this.channel.sessionId, 2)
    b[6] = (joined ? 1 : 0) | (joined && muted ? 2 : 0) | (joined ? 4 : 0)
    this.writeCommand(C2S.VoiceJoin, b)
    // while in it, each speaker is told how its voice arrives here (see writeVoiceReports)
    clearInterval(this.voiceTimer)
    this.voiceListener.clear()
    this.voiceTimer = joined ? setInterval(() => this.writeVoiceReports(), 50) : null
  }

  writeVoiceReports() {
    if (!this.channel) {
      return
    }
    for (const r of this.voiceListener.reports()) {
      const b = Buffer.alloc(VOICE_FEEDBACK)
      b.writeUInt32LE(r.speaker >>> 0, 0)
      b[4] = r.loss
      b[5] = Math.min(r.missing.length, 16)
      for (let i = 0; i < b[5]; ++i) {
        b.writeUInt16LE(r.missing[i], 6 + i * 2)
      }
      this.writeUdp(UDP_C2S.VoiceFeedback, Buffer.concat([this.channelTarget(), b]))
    }
  }

  // no audio at all: the server answers with Channel_Voice_Members, so the list is there before anyone joins
  probeVoice() {
    if (this.channel) {
      this.writeUdp(UDP_C2S.VoiceData, this.channelTarget())
    }
  }

  // the browser's microphone, an Opus packet. It carries copies of the ones before it, as the app's do
  sendVoice(opus) {
    if (!this.channel || !opus.length || opus.length > MAX_OPUS) {
      return
    }
    const sequence = this.voiceSequence
    this.voiceSequence = (this.voiceSequence + 1) & 0xffff
    this.writeVoice(sequence, this.voiceSender.pack(sequence, Buffer.from(opus)))
  }

  // the host's pointer to a place on its screen (pixels of the stream), a button (0 left, 1 right, 2 middle, 3 and 4
  // the wheel up and down) or a key (a scancode, 0xE0xx for the extended ones). The host acts on them only while it
  // allows it, the server passes them on
  hostPointer(x, y) {
    if (!this.channel) {
      return
    }
    const b = Buffer.alloc(8)
    b.writeInt32LE(x | 0, 0)
    b.writeInt32LE(y | 0, 4)
    this.writeCommand(C2S.ViewMousePosition, Buffer.concat([this.channelTarget(), b]))
  }

  hostButton(button, down, x, y) {
    if (!this.channel) {
      return
    }
    const b = Buffer.alloc(10)
    b[0] = button & 0xff
    b[1] = down ? 1 : 0
    b.writeInt32LE(x | 0, 2)
    b.writeInt32LE(y | 0, 6)
    this.writeCommand(C2S.ViewMouseButton, Buffer.concat([this.channelTarget(), b]))
  }

  hostKey(scancode, down) {
    if (!this.channel) {
      return
    }
    const b = Buffer.alloc(3)
    b.writeUInt16LE(scancode & 0xffff, 0)
    b[2] = down ? 1 : 0
    this.writeCommand(C2S.ViewKeyboard, Buffer.concat([this.channelTarget(), b]))
  }

  writeVoice(sequence, body) {
    if (this.channel) {
      this.writeUdp(UDP_C2S.VoiceData, Buffer.concat([this.channelTarget(), writeAudioPacket(sequence, body)]))
    }
  }

  async pumpFrames() {
    const target = Buffer.alloc(6)
    target.writeUInt16LE(this.channel.id, 0)
    target.writeUInt32LE(this.channel.sessionId, 2)
    while (this.sendQueue.length && !this.closed) {
      const { data, keyframe } = this.sendQueue.shift()
      const possible = Math.ceil(data.length / CHUNK)
      if (possible > 0xfff) {
        continue
      }
      for (let i = 0; i < possible; ++i) {
        const chunk = data.subarray(i * CHUNK, (i + 1) * CHUNK)
        const header = writeStreamHeader(this.frameIndex, i, possible, keyframe ? KEYFRAME_FLAG : 0)
        this.writeUdp(UDP_C2S.HostStreamData, Buffer.concat([target, header, chunk]))
        if (i % 32 == 31) {
          await new Promise(resolve => setImmediate(resolve))
        }
      }
      this.frameIndex = (this.frameIndex + 1) & 0xfff
    }
    this.sending = false
  }

  rx = Buffer.alloc(0)
  plain = Buffer.alloc(0)
  commandId = 0
  tcpSendCounter = 0
  tcpRecvCounter = 0
  udpSendNonce = 0
  udpReplay = new ReplayWindow()
  frames = new Map()
  lastDelivered = -1
  waitingForKeyframe = true
  lastKeyframeRequest = 0
  sendQueue = []
  sending = false
  frameIndex = 0
  audioSequence = 0
  voiceSequence = 0
  voiceSender = new VoiceSender()
  voiceListener = new VoiceListener()
  voiceTimer = null
  // the server has said who shares (S2C.Streamers): it knows the commands to pick a screen and to announce sharing.
  // An older one closes the connection on them
  multiStream = false
  // the server answered the chat probe / the drawing Hello in this channel
  chatKnown = false
  drawKnown = false
  extrasTimer = null
  name = ''
}
