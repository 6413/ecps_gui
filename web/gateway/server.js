// Serves the web page and bridges each browser to its own ECPS session.
import crypto from 'node:crypto'
import fs from 'node:fs'
import http from 'node:http'
import path from 'node:path'
import { fileURLToPath } from 'node:url'
import { WebSocketServer } from 'ws'
import { EcpsClient, FRAME_AUDIO, FRAME_KEY, FRAME_VOICE } from './ecps.js'
import { FRAME_FILE, FileTransfers } from './transfer.js'
import { RecordingShare, canTranscode } from './recorder.js'
import { translate } from './translate.js'

// a recording from a browser without an H.264 encoder (Firefox): its video and its audio, turned into H.264 and
// Opus by ffmpeg here
const FRAME_RECORDED_VIDEO = 0x20
const FRAME_RECORDED_AUDIO = 0x10
// whether ffmpeg runs here, the page offers sharing to such browsers only then
const transcodeAvailable = canTranscode()

const here = path.dirname(fileURLToPath(import.meta.url))
const distDir = path.resolve(process.env.WEB_DIST ?? path.join(here, '..', 'dist'))
// the app's own gui built for the browser (web_gui): the main page when it is there, the plain page stays at /classic/.
// Released next to dist as gui, in the source tree it is web_gui/dist
const guiDir = path.resolve(process.env.WEB_GUI ?? [path.join(here, '..', 'gui'), path.join(here, '..', '..', 'web_gui', 'dist')]
  .find(dir => fs.existsSync(path.join(dir, 'index.wasm'))) ?? '')
const hasGui = fs.existsSync(path.join(guiDir, 'index.wasm'))
// where the server's key is pinned: next to the gateway, or where ECPS_KNOWN_HOSTS says (a service whose folder is
// replaced on every update)
const knownHostsPath = process.env.ECPS_KNOWN_HOSTS || path.join(here, 'known_hosts')

const ecpsHost = process.env.ECPS_HOST ?? '127.0.0.1'
const ecpsPort = Number(process.env.ECPS_PORT ?? 43254)
const webHost = process.env.WEB_HOST ?? '127.0.0.1'
const webPort = Number(process.env.WEB_PORT ?? 8080)
const password = process.env.WEB_PASSWORD ?? ''

const MAX_BUFFERED = 1 << 20
const MAX_FRAME = 4 << 20

const mimeTypes = {
  '.html': 'text/html; charset=utf-8',
  '.js': 'text/javascript',
  '.css': 'text/css',
  '.svg': 'image/svg+xml',
  '.ico': 'image/x-icon',
  '.wasm': 'application/wasm',
  '.data': 'application/octet-stream'
}

function serveStatic(req, res) {
  const url = new URL(req.url, 'http://localhost')
  let pathname = decodeURIComponent(url.pathname)
  let root = hasGui ? guiDir : distDir
  if (pathname == '/classic') {
    res.writeHead(301, { location: '/classic/' }).end()
    return
  }
  if (pathname.startsWith('/classic/')) {
    root = distDir
    pathname = pathname.slice('/classic'.length)
  }
  const name = pathname == '/' ? 'index.html' : pathname.slice(1)
  const file = path.resolve(root, name)
  if (file != root && !file.startsWith(root + path.sep)) {
    res.writeHead(403).end()
    return
  }
  fs.readFile(file, (err, data) => {
    if (err) {
      res.writeHead(404).end('not found')
      return
    }
    res.writeHead(200, { 'content-type': mimeTypes[path.extname(file)] ?? 'application/octet-stream' })
    res.end(data)
  })
}

function hash(text) {
  return crypto.createHash('sha256').update(text).digest()
}

function passwordMatches(text) {
  return crypto.timingSafeEqual(hash(text ?? ''), hash(password))
}

function bridge(ws) {
  let ecps = null
  let transfers = null
  let authed = false
  let streamBlocked = false
  // came by a stream link (its key): no page password, and only the link's own channel. The server opens nothing
  // else for the key, here the rest of the page's commands is closed too
  let link = null

  const send = message => {
    if (ws.readyState == ws.OPEN) {
      ws.send(JSON.stringify(message))
    }
  }

  let lastChannels = []
  const start = () => {
    ecps = new EcpsClient(ecpsHost, ecpsPort, knownHostsPath)
    transfers = new FileTransfers(ecps, send, (handle, data) => {
      if (ws.readyState == ws.OPEN) {
        const head = Buffer.alloc(5)
        head[0] = FRAME_FILE
        head.writeUInt32LE(handle, 1)
        ws.send(Buffer.concat([head, data]), { binary: true })
      }
    })
    ecps.on('file', (command, body) => transfers.onFile(command, body))
    ecps.on('ready', async () => {
      send({ t: 'ready', sessionId: ecps.sessionId, recorder: await transcodeAvailable })
      if (link) {
        ecps.joinLink(link)
      }
    })
    // the other channels are not for one who came by a link
    ecps.on('channels', channels => {
      lastChannels = channels
      send({ t: 'channels', channels: link ? channels.filter(c => c.id == ecps.channel?.id) : channels })
    })
    ecps.on('link', info => {
      send({ t: 'channels', channels: lastChannels.filter(c => c.id == info.channel) })
      send({ t: 'link', ...info })
    })
    ecps.on('users', list => send({ t: 'users', ...list }))
    ecps.on('streamers', list => send({ t: 'streamers', ...list }))
    for (const t of ['joined', 'created', 'kicked']) {
      ecps.on(t, channel => send({ t, channel }))
    }
    ecps.on('channelError', (reason, channel) => send({ t: 'channelError', reason, channel }))
    ecps.on('name', info => send({ t: 'name', ...info }))
    ecps.on('chat', message => send({ t: 'chat', ...message }))
    ecps.on('chatReady', () => send({ t: 'chatReady' }))
    ecps.on('drawReady', () => send({ t: 'drawReady' }))
    ecps.on('draw', piece => send({ t: 'draw', ...piece }))
    ecps.on('voiceMembers', info => send({ t: 'voiceMembers', ...info }))
    ecps.on('voiceMuted', info => send({ t: 'voiceMuted', ...info }))
    ecps.on('flag', info => send({ t: 'hostFlag', ...info }))
    ecps.on('keyframeWanted', () => send({ t: 'keyframe' }))
    ecps.on('closed', reason => {
      send({ t: 'closed', reason })
      ws.close()
    })
    ecps.on('audio', packet => {
      if (ws.readyState == ws.OPEN && ws.bufferedAmount <= MAX_BUFFERED) {
        ws.send(Buffer.concat([Buffer.from([FRAME_AUDIO]), packet]), { binary: true })
      }
    })
    ecps.on('voice', packet => {
      if (ws.readyState == ws.OPEN && ws.bufferedAmount <= MAX_BUFFERED) {
        ws.send(Buffer.concat([Buffer.from([FRAME_VOICE]), packet]), { binary: true })
      }
    })
    ecps.on('frame', (data, keyframe) => {
      if (ws.readyState != ws.OPEN) {
        return
      }
      // a slow phone gets fewer frames, not more delay
      if (ws.bufferedAmount > MAX_BUFFERED || (streamBlocked && !keyframe)) {
        streamBlocked = true
        ecps.requestKeyframe()
        return
      }
      streamBlocked = false
      ws.send(Buffer.concat([Buffer.from([keyframe ? FRAME_KEY : 0]), data]), { binary: true })
    })
    ecps.connect()
  }

  const notByLink = new Set(['join', 'share', 'setPassword', 'users', 'rename', 'deleteChannel', 'hostPointer', 'hostButton', 'hostKey'])
  const onControl = message => {
    if ((link && notByLink.has(message.t)) || (!authed && message.t != 'hello')) {
      return
    }
    switch (message.t) {
      case 'hello': {
        if (authed) {
          break
        }
        if (typeof message.link == 'string') {
          if (!/^[0-9a-f]{32}$/.test(message.link)) {
            send({ t: 'channelError', reason: 'linkInactive' })
            ws.close()
            break
          }
          link = Buffer.from(message.link, 'hex')
        }
        else if (password && !passwordMatches(String(message.password ?? ''))) {
          send({ t: 'denied' })
          ws.close()
          break
        }
        authed = true
        start()
        break
      }
      case 'join': {
        if (Number.isInteger(message.channel)) {
          ecps.join(message.channel & 0xffff, typeof message.password == 'string' ? message.password : '')
        }
        break
      }
      case 'setPassword': {
        if (Number.isInteger(message.channel) && typeof message.password == 'string') {
          ecps.setPassword(message.channel & 0xffff, message.password)
        }
        break
      }
      case 'users': {
        if (Number.isInteger(message.channel)) {
          ecps.requestUsers(message.channel & 0xffff)
        }
        break
      }
      case 'share': {
        ecps.createChannel()
        break
      }
      // sharing in the channel this session is in, next to watching
      case 'shareHere': {
        ecps.setStreaming(true)
        break
      }
      case 'stopShare': {
        stopRecording()
        ecps.setStreaming(false)
        break
      }
      // a recording starts: everything before it was another one
      case 'recordStart': {
        stopRecording()
        // a frame that can't be queued is not sent, and neither are the ones after it until a keyframe: they build on
        // it, sending them would show blocks until then
        let waitForKey = false
        const share = recording = new RecordingShare(
          (frame, keyframe) => {
            share.frames++
            if (waitForKey && !keyframe) {
              share.skipped++
              return
            }
            waitForKey = !ecps.sendFrame(frame, keyframe)
            if (waitForKey) {
              share.skipped++
            }
            const line = share.report()
            if (line) {
              console.log(line)
              send({ t: 'recordInfo', text: line })
            }
          },
          packet => ecps.sendAudio(packet),
          text => send({ t: 'error', message: text })
        )
        break
      }
      case 'watch': {
        ecps.watch(Number.isInteger(message.source) ? message.source >>> 0 : null)
        break
      }
      case 'voiceJoin': {
        ecps.voiceJoin(message.joined === true, message.muted === true)
        break
      }
      // driving the watched host's mouse and keyboard, while it allows that
      case 'hostPointer': {
        ecps.hostPointer(Number(message.x), Number(message.y))
        break
      }
      case 'hostButton': {
        ecps.hostButton(Number(message.button), message.down === true, Number(message.x), Number(message.y))
        break
      }
      case 'hostKey': {
        ecps.hostKey(Number(message.scancode), message.down === true)
        break
      }
      case 'translate': {
        // a chat message to translate; the answer carries the same id back
        if (typeof message.text == 'string' && message.text.length <= 8000) {
          const id = message.id
          translate(message).then(result => send({ t: 'translation', id, ...result }))
        }
        break
      }
      case 'keyframe': {
        ecps.requestKeyframe()
        break
      }
      case 'name': {
        if (typeof message.name == 'string') {
          ecps.setName(message.name)
        }
        break
      }
      case 'chat': {
        if (typeof message.text == 'string') {
          ecps.sendChat(message.text)
        }
        break
      }
      case 'chatChange': {
        if (Number.isInteger(message.id) && typeof message.text == 'string') {
          ecps.changeChat(message.id, message.text)
        }
        break
      }
      case 'rename': {
        if (typeof message.name == 'string') {
          ecps.renameChannel(message.name)
        }
        break
      }
      case 'deleteChannel': {
        ecps.deleteChannel()
        break
      }
      case 'draw': {
        if (Number.isInteger(message.source) && Array.isArray(message.points) && message.points.length <= 64) {
          ecps.draw(message.source >>> 0, message.stroke >>> 0, message.color >>> 0, message.width | 0, message.flags & 3,
            message.points)
        }
        break
      }
      case 'fileSend': {
        transfers?.offer(message.handle, message.peer, message.name, message.size)
        break
      }
      case 'fileAccept': {
        transfers?.accept(message.handle)
        break
      }
      case 'fileDecline': {
        transfers?.decline(message.handle)
        break
      }
      case 'fileCancel': {
        transfers?.cancel(message.handle)
        break
      }
      case 'fileConsumed': {
        transfers?.consumed(message.handle, message.count)
        break
      }
    }
  }

  // tell the other side of any running transfer before the session goes away
  let recording = null
  const stopRecording = () => {
    recording?.close()
    recording = null
  }

  const closeSession = () => {
    stopRecording()
    transfers?.abortAll()
    setTimeout(() => ecps?.close(), 100)
  }

  ws.on('message', (data, isBinary) => {
    if (isBinary) {
      if (authed && data.length > 1 && data[0] & FRAME_VOICE) {
        ecps.sendVoice(data.subarray(1))
      }
      else if (authed && data.length > 1 && data[0] & FRAME_AUDIO) {
        ecps.sendAudio(data.subarray(1))
      }
      else if (authed && data.length > 5 && data[0] & FRAME_FILE) {
        transfers.onData(data.readUInt32LE(1), data.subarray(5))
      }
      else if (authed && data.length > 1 && data[0] & FRAME_RECORDED_VIDEO) {
        recording?.writeVideo(data.subarray(1))
      }
      else if (authed && data.length > 1 && data[0] & FRAME_RECORDED_AUDIO) {
        recording?.writeAudio(data.subarray(1))
      }
      else if (authed && data.length > 1 && data.length <= MAX_FRAME) {
        if (!ecps.sendFrame(data.subarray(1), (data[0] & FRAME_KEY) != 0)) {
          send({ t: 'keyframe' })
        }
      }
      return
    }
    try {
      onControl(JSON.parse(data.toString()))
    }
    catch {}
  })
  ws.on('close', closeSession)
  ws.on('error', closeSession)
}

const server = http.createServer(serveStatic)
const wss = new WebSocketServer({ server, path: '/ws', maxPayload: MAX_FRAME })
wss.on('connection', bridge)
server.listen(webPort, webHost, () => {
  console.log(`web page on http://${webHost}:${webPort}, ecps server ${ecpsHost}:${ecpsPort}`)
  if (!password) {
    console.log('no WEB_PASSWORD set, anyone with the link can watch and share')
  }
})
