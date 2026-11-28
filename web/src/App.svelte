<script>
  import { onDestroy } from 'svelte'
  import { Viewer, Sharer, RecordingSharer, canView, canShare, canShareCamera, canRecordScreen, canRecordCamera, canRecordAudio } from './media.js'
  import { MseViewer, canUseMse } from './mse.js'
  import { AudioPlayer, AudioSharer, FRAME_AUDIO, canPlayAudio, canShareAudio } from './audio.js'
  import { Transfers, FRAME_FILE, canStreamToDisk, formatBytes, isFinished, memoryLimit } from './transfers.js'

  // the gateway says on connect whether it can turn a recording into H.264 (ffmpeg), for browsers without an encoder
  let recorderAvailable = $state(false)
  // this browser encodes H.264 itself, else it records and the gateway converts
  const encodesItself = typeof VideoEncoder != 'undefined'
  const shareSupported = $derived(canShare() || (!encodesItself && recorderAvailable && canRecordScreen()))
  const cameraSupported = $derived(canShareCamera() || (!encodesItself && recorderAvailable && canRecordCamera()))
  // ?mse forces the fallback player on browsers that have WebCodecs
  const useMse = canUseMse() && (!canView() || new URLSearchParams(location.search).has('mse'))
  const viewSupported = canView() || useMse
  const audioPlaySupported = canPlayAudio()
  // audio goes with the encoder path (WebCodecs audio) or in the recording
  const audioShareSupported = $derived(encodesItself ? canShareAudio() : recorderAvailable && canRecordAudio())

  function loadSetting(key, fallback) {
    try {
      const value = localStorage.getItem(key)
      return value == null ? fallback : value == 'true'
    }
    catch {
      return fallback
    }
  }

  function saveSetting(key, value) {
    try {
      localStorage.setItem(key, String(value))
    }
    catch {}
  }

  function loadText(key) {
    try {
      return localStorage.getItem(key) ?? ''
    }
    catch {
      return ''
    }
  }

  let status = $state('connecting')
  let password = $state('')
  let needsPassword = $state(false)
  let channels = $state([])
  let usersByChannel = $state({})
  let sessionId = $state(null)
  let current = $state(null)
  let error = $state('')
  let canvas = $state()
  let video = $state()
  let stage = $state()
  let view = $state()
  let zoom = $state(1)
  let panX = $state(0)
  let panY = $state(0)
  let shareAudio = $state(loadSetting('ecps.shareAudio', true))
  let audioMuted = $state(loadSetting('ecps.audioMuted', false))
  let transfers = $state([])
  let dragging = $state(false)
  let dropPending = $state(null)
  let fileInput = $state()
  let sendTarget = null

  let ws = null
  let viewer = null
  let sharer = null
  let audio = null
  let audioSharer = null
  let pendingStream = null
  // what this browser sends, shown small in a corner while sharing
  let ownStream = $state(null)
  let ownPreview = $state()
  let sharingCamera = $state(false)
  // "1280x720 30 fps, 2.1 Mbit/s recorded" under the preview, once a second while recording
  let ownStats = $state('')
  // the gateway's line about a recording it converts: what came in, what went out, frames skipped
  let gatewayStats = $state('')
  let statsTimer = null
  // { channel, password } to join once the next session is ready
  let pendingJoin = null
  // the channel asking for its password: { channel, text, message }
  let lockPrompt = $state(null)
  let newChannelPassword = $state('')
  // sharing and watching are apart, like in the app: in a channel you can share and watch someone else at once
  let sharing = $state(false)
  // who shares in the channel (session ids, from the server), and whose screen this one shows
  let streamers = $state([])
  let watched = $state(null)
  let passwordNote = $state('')
  // the name this session has on the server, and the one typed in (kept in this browser, sent on every connect)
  let myName = $state('')
  let nameInput = $state(loadText('ecps.name'))
  let nameNote = $state('')
  // the host's channel: its new name
  let channelNameInput = $state('')
  // the channel's chat, by id. Only once the server answered (an older one has no chat)
  let chatReady = $state(false)
  let chatMessages = $state([])
  let chatInput = $state('')
  let chatList = $state()
  let chatEditing = $state(null)
  let chatReply = $state(null)
  // drawing on the stream: the server answered the Hello, the pen is on, its colour
  let drawReady = $state(false)
  let penOn = $state(false)
  let penColor = $state(0)
  let overlay = $state()
  let reconnectTimer = null
  let retryMs = 500
  let destroyed = false
  let pinchDistance = 0
  const pointers = new Map()

  const MAX_ZOOM = 8
  const ZOOM_STEP = 1.5
  const WHEEL_SPEED = 0.002

  const users = $derived(current ? usersByChannel[current.channel] ?? [] : [])
  // empty ones too: a channel stays on the server after everyone left, like in the app
  const visibleChannels = $derived(channels)
  const currentLocked = $derived(channels.find(c => c.id == current?.channel)?.locked ?? false)
  // the host by the server's list: the one who made it, or its maker come back to a channel that stayed
  const isHost = $derived(current != null && channels.find(c => c.id == current.channel)?.hostSessionId == sessionId)

  $effect(() => {
    if (ownPreview && ownStream) {
      ownPreview.srcObject = ownStream
      ownPreview.play?.().catch(() => {})
    }
  })

  function send(message) {
    if (ws?.readyState == WebSocket.OPEN) {
      ws.send(JSON.stringify(message))
    }
  }

  const files = new Transfers({
    sendControl: send,
    // the gateway hands out credits, so at most a few hundred KB are ever queued here
    sendBinary: data => {
      if (ws?.readyState == WebSocket.OPEN) {
        ws.send(data)
      }
    },
    onChange: list => { transfers = list },
    onError: text => { error = text }
  })

  function connect() {
    clearTimeout(reconnectTimer)
    ws?.close()
    files.reset()
    status = 'connecting'
    const scheme = location.protocol == 'https:' ? 'wss:' : 'ws:'
    const socket = new WebSocket(`${scheme}//${location.host}/ws`)
    socket.binaryType = 'arraybuffer'
    ws = socket
    socket.onopen = () => send({ t: 'hello', password })
    socket.onmessage = e => {
      if (typeof e.data == 'string') {
        onControl(JSON.parse(e.data))
      }
      else if (new Uint8Array(e.data, 0, 1)[0] & FRAME_AUDIO) {
        audio?.push(e.data)
      }
      else if (new Uint8Array(e.data, 0, 1)[0] & FRAME_FILE) {
        files.onBinary(e.data)
      }
      else {
        viewer?.push(e.data)
      }
    }
    socket.onclose = () => {
      if (ws != socket || destroyed) {
        return
      }
      files.reset()
      stopMedia()
      current = null
      if (needsPassword) {
        return
      }
      status = 'offline'
      reconnectTimer = setTimeout(connect, retryMs)
      retryMs = Math.min(retryMs * 2, 8000)
    }
  }

  function onControl(message) {
    if (files.handle(message)) {
      return
    }
    switch (message.t) {
      case 'ready': {
        status = 'online'
        needsPassword = false
        retryMs = 500
        sessionId = message.sessionId
        recorderAvailable = !!message.recorder
        if (nameInput.trim()) {
          send({ t: 'name', name: nameInput.trim() })
        }
        if (pendingStream) {
          send({ t: 'share' })
        }
        else if (pendingJoin != null) {
          send({ t: 'join', channel: pendingJoin.channel, password: pendingJoin.password })
          pendingJoin = null
        }
        break
      }
      case 'denied': {
        needsPassword = true
        status = 'offline'
        break
      }
      case 'channels': {
        channels = message.channels
        break
      }
      case 'users': {
        usersByChannel[message.channel] = message.users
        break
      }
      case 'joined': {
        current = { channel: message.channel, role: 'viewer' }
        streamers = []
        watched = null
        resetChannelExtras()
        // the host's screen first (all an older server sends). A newer one says right after who shares, and the
        // screen is picked again from that
        {
          const host = channels.find(c => c.id == message.channel)?.hostSessionId
          if (host != null && host != 0xffffffff && host != sessionId) {
            watchSource(host)
          }
        }
        break
      }
      case 'created': {
        current = { channel: message.channel, role: 'host' }
        streamers = []
        watched = null
        resetChannelExtras()
        startSharing()
        break
      }
      case 'streamers': {
        if (message.channel == current?.channel) {
          streamers = message.streamers
          pickWatched()
        }
        break
      }
      case 'kicked': {
        stopMedia()
        current = null
        error = 'the host stopped sharing'
        break
      }
      case 'keyframe': {
        sharer?.requestKeyframe()
        break
      }
      case 'error': {
        error = message.message
        break
      }
      case 'recordInfo': {
        gatewayStats = message.text
        break
      }
      case 'name': {
        myName = message.name
        nameNote = {
          ok: '',
          taken: 'That name is taken',
          invalid: 'That name can not be used',
          tooFast: 'Wait a moment before changing the name again'
        }[message.result] ?? ''
        break
      }
      case 'chatReady': {
        chatReady = true
        break
      }
      case 'chat': {
        onChatMessage(message)
        break
      }
      case 'drawReady': {
        drawReady = true
        break
      }
      case 'draw': {
        onDrawPiece(message)
        break
      }
      case 'channelError': {
        if (message.reason == 'passwordRequired' || message.reason == 'wrongPassword') {
          lockPrompt = {
            channel: message.channel,
            text: '',
            message: message.reason == 'wrongPassword' ? 'Wrong password' : 'This channel has a password'
          }
        }
        else {
          error = 'could not enter that channel'
        }
        break
      }
      case 'closed': {
        error = message.reason
        break
      }
    }
  }

  // ---- name, chat, channel name ----

  function submitName(event) {
    event.preventDefault()
    const name = nameInput.trim()
    saveSetting('ecps.name', name)
    nameNote = ''
    send({ t: 'name', name })
  }

  function renameChannel(event) {
    event.preventDefault()
    if (isHost) {
      send({ t: 'rename', name: channelNameInput.trim() })
      channelNameInput = ''
    }
  }

  function deleteChannel() {
    if (isHost && confirm('Delete this channel? Everyone in it is sent out of it.')) {
      send({ t: 'deleteChannel' })
    }
  }

  function resetChannelExtras() {
    chatReady = false
    chatMessages = []
    chatInput = ''
    chatEditing = null
    chatReply = null
    drawReady = false
    penOn = false
    penLine = null
    strokes.clear()
  }

  // a message the client has gets its text replaced, an empty one is a delete. The list stays in id order
  function onChatMessage(message) {
    const at = chatMessages.findIndex(m => m.id == message.id)
    const nearBottom = !chatList || chatList.scrollHeight - chatList.scrollTop - chatList.clientHeight < 40
    if (!message.text) {
      if (at >= 0) {
        chatMessages = chatMessages.filter(m => m.id != message.id)
      }
      return
    }
    if (at >= 0) {
      chatMessages[at] = message
    }
    else {
      chatMessages = [...chatMessages, message].sort((a, b) => a.id - b.id)
    }
    if (nearBottom) {
      queueMicrotask(() => requestAnimationFrame(() => {
        if (chatList) {
          chatList.scrollTop = chatList.scrollHeight
        }
      }))
    }
  }

  // "[reply #12 name] quote" on the first line, "[pin #12] quote", "[unpin #12]": the same tags the app writes
  function chatTag(text) {
    const line = text.split('\n', 1)[0]
    let m = /^\[reply #(\d+) ([^\]]*)\] ?(.*)$/.exec(line)
    if (m && text.includes('\n')) {
      return { kind: 'reply', id: Number(m[1]), name: m[2], quote: m[3], body: text.slice(line.length + 1) }
    }
    m = /^\[pin #(\d+)\] ?(.*)$/.exec(line)
    if (m) {
      return { kind: 'pin', id: Number(m[1]), quote: m[2], body: '' }
    }
    m = /^\[unpin #(\d+)\]/.exec(line)
    if (m) {
      return { kind: 'unpin', id: Number(m[1]), body: '' }
    }
    return { kind: 'none', body: text }
  }

  // the first words of a message, on one line
  function snippet(text) {
    const one = text.replace(/\s+/g, ' ').trim()
    return one.length > 60 ? one.slice(0, 57) + '...' : one
  }

  // text and links in it, the links open in a new tab
  function chatParts(text) {
    const parts = []
    const re = /\b(https?:\/\/[^\s<>"]+[^\s<>".,;:!?)\]'])/g
    let last = 0
    for (let m; (m = re.exec(text));) {
      if (m.index > last) {
        parts.push({ text: text.slice(last, m.index) })
      }
      parts.push({ text: m[1], url: m[1] })
      last = m.index + m[1].length
    }
    if (last < text.length) {
      parts.push({ text: text.slice(last) })
    }
    return parts
  }

  function chatTime(seconds) {
    const d = new Date(seconds * 1000)
    const today = new Date().toDateString() == d.toDateString()
    const time = d.toLocaleTimeString([], { hour: '2-digit', minute: '2-digit' })
    return today ? time : `${d.toLocaleDateString()} ${time}`
  }

  function chatBytes(text) {
    return new TextEncoder().encode(text).length
  }

  function submitChat(event) {
    event?.preventDefault()
    const text = chatInput.trim()
    if (!text || !chatReady) {
      return
    }
    if (chatEditing) {
      // a reply keeps its first line, only what was written under it changes
      send({ t: 'chatChange', id: chatEditing.id, text: chatEditing.prefix + text })
      chatEditing = null
    }
    else if (chatReply) {
      send({ t: 'chat', text: `[reply #${chatReply.id} ${chatReply.name}] ${chatReply.quote}\n${text}` })
      chatReply = null
    }
    else {
      send({ t: 'chat', text })
    }
    chatInput = ''
  }

  function onChatKey(event) {
    if (event.key == 'Enter' && !event.shiftKey) {
      submitChat(event)
    }
    else if (event.key == 'Escape') {
      chatEditing = null
      chatReply = null
    }
  }

  function editChat(message) {
    const tag = chatTag(message.text)
    const prefix = tag.kind == 'reply' ? message.text.slice(0, message.text.indexOf('\n') + 1) : ''
    chatReply = null
    chatEditing = { id: message.id, prefix }
    chatInput = tag.body
  }

  function replyChat(message) {
    chatEditing = null
    chatReply = { id: message.id, name: message.name, quote: snippet(chatTag(message.text).body) }
  }

  function deleteChat(message) {
    if (confirm('Delete this message?')) {
      send({ t: 'chatChange', id: message.id, text: '' })
    }
  }

  // ---- drawing on the stream ----
  // The lines go to everyone watching that screen and to the one sharing it, and fade a few seconds after they were
  // drawn, like in the app. Points run 0..1 across the picture

  // RGBA, red in the lowest byte: red, yellow, green, blue, white, black
  const PEN_COLORS = [0xff4040ff, 0xff30d8ff, 0xff50d040, 0xffff9040, 0xffffffff, 0xff000000]
  const PEN_WIDTH = 5 // pixels on a screen 1080 high
  const DRAW_KEEP_MS = 6000
  const DRAW_FADE_MS = 1500
  const DRAW_END = 1
  const DRAW_CLEAR = 2
  const DRAW_POINTS_MAX = 32
  // `from:source:stroke` -> { from, source, color, width, parts: [[x, y, ...]], last }
  const strokes = new Map()
  let penLine = null
  let penNextId = 1
  let drawFrame = 0

  const canDraw = $derived(drawReady && watched != null && watched != sessionId)

  $effect(() => {
    if (!canDraw) {
      penOn = false
    }
  })

  function cssColor(color, alpha = 1) {
    const a = ((color >>> 24) & 0xff) / 255 * alpha
    return `rgba(${color & 0xff}, ${(color >>> 8) & 0xff}, ${(color >>> 16) & 0xff}, ${a})`
  }

  function addPiece(from, source, stroke, color, width, flags, points) {
    if (flags & DRAW_CLEAR) {
      for (const [key, s] of strokes) {
        if (s.source == source) {
          strokes.delete(key)
        }
      }
      scheduleDraw()
      return
    }
    if (points.length < 2) {
      return
    }
    const key = `${from}:${source}:${stroke}`
    const s = strokes.get(key)
    if (s) {
      s.parts.push(points)
      s.last = performance.now()
    }
    else {
      strokes.set(key, { from, source, color, width: Math.min(Math.max(width, 1), 40), parts: [points], last: performance.now() })
      if (strokes.size > 300) {
        strokes.delete(strokes.keys().next().value)
      }
    }
    scheduleDraw()
  }

  function onDrawPiece(piece) {
    addPiece(piece.from, piece.source, piece.stroke, piece.color, piece.width, piece.flags, piece.points)
  }

  // the picture's element: its box inside the view, before the zoom
  function mediaElement() {
    return useMse ? video : canvas
  }

  function scheduleDraw() {
    if (!drawFrame) {
      drawFrame = requestAnimationFrame(drawStrokes)
    }
  }

  function drawStrokes() {
    drawFrame = 0
    const media = mediaElement()
    if (!overlay || !media) {
      return
    }
    const w = media.offsetWidth
    const h = media.offsetHeight
    overlay.style.left = `${media.offsetLeft}px`
    overlay.style.top = `${media.offsetTop}px`
    overlay.style.width = `${w}px`
    overlay.style.height = `${h}px`
    const ratio = (window.devicePixelRatio || 1) * Math.max(zoom, 1)
    const pw = Math.max(1, Math.round(w * ratio))
    const ph = Math.max(1, Math.round(h * ratio))
    if (overlay.width != pw || overlay.height != ph) {
      overlay.width = pw
      overlay.height = ph
    }
    const ctx = overlay.getContext('2d')
    ctx.clearRect(0, 0, pw, ph)
    const now = performance.now()
    const scale = ph / 1080
    const put = (points, color, width, alpha) => {
      if (alpha <= 0 || points.length < 2) {
        return
      }
      ctx.strokeStyle = ctx.fillStyle = cssColor(color, alpha)
      ctx.lineWidth = Math.max(1.5, width * scale)
      ctx.lineCap = 'round'
      ctx.lineJoin = 'round'
      ctx.beginPath()
      ctx.moveTo(points[0] * pw, points[1] * ph)
      for (let i = 2; i + 1 < points.length; i += 2) {
        ctx.lineTo(points[i] * pw, points[i + 1] * ph)
      }
      if (points.length == 2) {
        ctx.lineTo(points[0] * pw + 0.01, points[1] * ph)
      }
      ctx.stroke()
    }
    let alive = false
    for (const [key, s] of strokes) {
      const age = now - s.last - DRAW_KEEP_MS
      if (age > DRAW_FADE_MS) {
        strokes.delete(key)
        continue
      }
      if (s.source != watched) {
        continue
      }
      alive = true
      const alpha = age <= 0 ? 1 : 1 - age / DRAW_FADE_MS
      for (const part of s.parts) {
        put(part, s.color, s.width, alpha)
      }
    }
    if (penLine) {
      alive = true
      put(penLine.pending, penLine.color, PEN_WIDTH, 1)
    }
    // again while something is shown: it fades, and the picture can move or change size
    if (alive) {
      scheduleDraw()
    }
  }

  // where the pointer is on the picture, 0..1 each way (the zoom included)
  function pictureAt(e) {
    const r = mediaElement()?.getBoundingClientRect()
    if (!r || !r.width || !r.height) {
      return null
    }
    return [(e.clientX - r.left) / r.width, (e.clientY - r.top) / r.height]
  }

  function penSend(end) {
    const line = penLine
    if (!line || line.pending.length < (line.sentAny ? 4 : 2)) {
      if (end && line?.sentAny) {
        send({ t: 'draw', source: line.source, stroke: line.id, color: line.color, width: PEN_WIDTH, flags: DRAW_END,
          points: line.pending.slice(-2) })
      }
      return
    }
    const points = line.pending.slice(0, DRAW_POINTS_MAX * 2)
    addPiece(sessionId, line.source, line.id, line.color, PEN_WIDTH, 0, points)
    send({ t: 'draw', source: line.source, stroke: line.id, color: line.color, width: PEN_WIDTH, flags: end ? DRAW_END : 0, points })
    // the next piece starts where this one ended, so they join up
    line.pending = points.slice(-2)
    line.sentAny = true
    line.sentAt = performance.now()
  }

  function penDown(e) {
    const at = pictureAt(e)
    if (!at || at[0] < 0 || at[0] > 1 || at[1] < 0 || at[1] > 1) {
      return
    }
    penLine = {
      id: penNextId++,
      source: watched,
      color: PEN_COLORS[penColor],
      pending: at,
      sentAny: false,
      sentAt: performance.now()
    }
    scheduleDraw()
  }

  function penMove(e) {
    if (!penLine) {
      return
    }
    const at = pictureAt(e)
    if (!at) {
      return
    }
    const x = Math.min(Math.max(at[0], 0), 1)
    const y = Math.min(Math.max(at[1], 0), 1)
    const r = mediaElement().getBoundingClientRect()
    const n = penLine.pending.length
    const dx = (x - penLine.pending[n - 2]) * r.width
    const dy = (y - penLine.pending[n - 1]) * r.height
    if (dx * dx + dy * dy >= 4) {
      penLine.pending.push(x, y)
    }
    if (penLine.pending.length >= DRAW_POINTS_MAX * 2 ||
      (penLine.pending.length >= 4 && performance.now() - penLine.sentAt > 40)) {
      penSend(false)
    }
    scheduleDraw()
  }

  function penUp() {
    if (penLine) {
      penSend(true)
      penLine = null
      scheduleDraw()
    }
  }

  function penClear() {
    if (watched == null) {
      return
    }
    penLine = null
    addPiece(sessionId, watched, 0, 0, 0, DRAW_CLEAR, [])
    send({ t: 'draw', source: watched, stroke: 0, color: 0, width: 1, flags: DRAW_CLEAR, points: [] })
  }

  // the screen shown: the one picked while it still shares, else the first one sharing that isn't this session
  function pickWatched() {
    const others = streamers.filter(id => id != sessionId)
    if (watched != null && others.includes(watched)) {
      return
    }
    watchSource(others[0] ?? null)
  }

  function watchSource(source) {
    if (source == watched && (source == null || viewer)) {
      return
    }
    watched = source
    if (source == null) {
      stopViewer()
      return
    }
    send({ t: 'watch', source })
    startViewer()
  }

  function stopViewer() {
    viewer?.close()
    viewer = null
    audio?.close()
    audio = null
    resetZoom()
  }

  function startViewer() {
    stopViewer()
    const requestKeyframe = () => send({ t: 'keyframe' })
    const onError = text => { error = text }
    viewer = useMse ? new MseViewer(video, requestKeyframe, onError) : new Viewer(canvas, requestKeyframe, onError)
    if (audioPlaySupported) {
      audio = new AudioPlayer(1, audioMuted)
    }
  }

  async function startSharing() {
    const stream = pendingStream
    pendingStream = null
    if (!stream) {
      return
    }
    const sendBinary = packet => {
      if (ws?.readyState == WebSocket.OPEN) {
        ws.send(packet)
      }
    }
    const onError = text => { error = text }
    sharer = encodesItself
      ? new Sharer(stream, sendBinary, stopSharing, onError)
      : new RecordingSharer(stream, sendBinary, send, shareAudio && audioShareSupported, stopSharing, onError)
    if (!await sharer.start()) {
      stopSharing()
      return
    }
    sharing = true
    ownStream = stream
    send({ t: 'shareHere' })
    clearInterval(statsTimer)
    statsTimer = setInterval(() => {
      const s = sharer?.stats?.()
      if (!s) {
        ownStats = ''
        return
      }
      ownStats = `${s.width ?? '?'}x${s.height ?? '?'} ${Math.round(s.fps ?? 0)} fps, ` +
        `${(s.kbps / 1000).toFixed(1)} Mbit/s recorded${s.type ? ` (${s.type.replace(/^video\//, '')})` : ''}`
      console.log('ecps share:', ownStats)
    }, 1000)
    // the recording carries its audio itself
    const track = stream.getAudioTracks()[0]
    if (encodesItself && track && audioShareSupported) {
      audioSharer = new AudioSharer(
        track,
        packet => {
          if (ws?.readyState == WebSocket.OPEN) {
            ws.send(packet)
          }
        },
        text => { error = text }
      )
      if (!await audioSharer.start()) {
        audioSharer = null
      }
    }
  }

  // stops sending, the channel and the screen watched stay
  function stopSharing() {
    sharer?.stop()
    sharer = null
    audioSharer?.stop()
    audioSharer = null
    if (sharing) {
      send({ t: 'stopShare' })
    }
    sharing = false
    ownStream = null
    clearInterval(statsTimer)
    ownStats = ''
    gatewayStats = ''
  }

  function stopMedia() {
    stopViewer()
    stopSharing()
    streamers = []
    watched = null
    resetChannelExtras()
  }

  // the server can't leave a channel yet, a new session does the same thing
  function freshSession() {
    stopMedia()
    current = null
    connect()
  }

  // a locked channel asks for its password first, its host gets in without
  function join(channel, password = '') {
    error = ''
    const info = channels.find(c => c.id == channel)
    if (info?.locked && !password && info.hostSessionId != sessionId) {
      lockPrompt = { channel, text: '', message: '' }
      return
    }
    lockPrompt = null
    if (current) {
      pendingJoin = { channel, password }
      freshSession()
    }
    else {
      send({ t: 'join', channel, password })
    }
  }

  function submitChannelPassword(event) {
    event.preventDefault()
    if (lockPrompt?.text) {
      join(lockPrompt.channel, lockPrompt.text)
    }
  }

  // the host's channel: set a password, or remove it with an empty one
  function setChannelPassword(event, remove = false) {
    event?.preventDefault()
    if (!isHost) {
      return
    }
    send({ t: 'setPassword', channel: current.channel, password: remove ? '' : newChannelPassword })
    passwordNote = remove ? 'Password removed' : newChannelPassword ? 'Password set' : ''
    newChannelPassword = ''
  }

  // everyone in it but the host. A channel stays after its host leaves, then all in it are watching
  function watching(channel) {
    const hostHere = channel.hostSessionId != 0xffffffff
    return Math.max(channel.users - (hostHere ? 1 : 0), 0)
  }

  function leave() {
    error = ''
    freshSession()
  }

  // why the browser gave no camera or screen, in words
  function mediaError(e, camera) {
    const what = camera ? 'camera' : 'screen'
    switch (e?.name) {
      case 'NotAllowedError':
      case 'SecurityError':
        return `The ${what} was not allowed. Allow it for this site in the browser's settings and try again.`
      case 'NotFoundError':
        return `No ${what} was found.`
      case 'NotReadableError':
        return `The ${what} is in use by another app.`
      case 'AbortError':
        return ''
      default:
        return `Could not open the ${what}: ${e?.message ?? e}`
    }
  }

  async function openCamera() {
    const audio = shareAudio && audioShareSupported
    try {
      return await navigator.mediaDevices.getUserMedia({
        video: { width: { ideal: 1920 }, height: { ideal: 1080 }, frameRate: { ideal: 30 } },
        audio
      })
    }
    catch (e) {
      // a camera that can't do what was asked for gets asked for anything it can do
      if (e?.name != 'OverconstrainedError' && e?.name != 'TypeError') {
        throw e
      }
      return await navigator.mediaDevices.getUserMedia({ video: true, audio })
    }
  }

  async function share(camera) {
    error = ''
    try {
      pendingStream = camera
        ? await openCamera()
        : await navigator.mediaDevices.getDisplayMedia({
          video: { frameRate: 60 },
          audio: shareAudio && audioShareSupported,
          systemAudio: 'include'
        })
    }
    catch (e) {
      error = mediaError(e, camera)
      return
    }
    sharingCamera = camera
    // in a channel: share into it and keep watching. Else a channel of its own is made for it
    if (current) {
      startSharing()
    }
    else {
      send({ t: 'share' })
    }
  }

  function toggleShareAudio() {
    saveSetting('ecps.shareAudio', shareAudio)
  }

  function toggleMute() {
    audioMuted = !audioMuted
    saveSetting('ecps.audioMuted', audioMuted)
    audio?.setVolume(1, audioMuted)
  }

  function fullscreen() {
    if (document.fullscreenElement) {
      document.exitFullscreen()
    }
    else {
      stage.requestFullscreen?.()
    }
  }

  function clampPan() {
    const { width, height } = view.getBoundingClientRect()
    const limitX = width * (zoom - 1) / 2
    const limitY = height * (zoom - 1) / 2
    panX = Math.min(Math.max(panX, -limitX), limitX)
    panY = Math.min(Math.max(panY, -limitY), limitY)
  }

  // x and y are relative to the center of the view, that point stays under the cursor
  function zoomAt(next, x = 0, y = 0) {
    next = Math.min(Math.max(next, 1), MAX_ZOOM)
    const ratio = next / zoom
    panX = x - (x - panX) * ratio
    panY = y - (y - panY) * ratio
    zoom = next
    clampPan()
  }

  function resetZoom() {
    zoom = 1
    panX = 0
    panY = 0
  }

  function fromCenter(x, y) {
    const r = view.getBoundingClientRect()
    return [x - r.left - r.width / 2, y - r.top - r.height / 2]
  }

  function onWheel(e) {
    e.preventDefault()
    zoomAt(zoom * Math.exp(-e.deltaY * WHEEL_SPEED), ...fromCenter(e.clientX, e.clientY))
  }

  function onPointerDown(e) {
    view.setPointerCapture(e.pointerId)
    if (penOn && e.button == 0 && !e.ctrlKey) {
      penDown(e)
      return
    }
    pointers.set(e.pointerId, [e.clientX, e.clientY])
    pinchDistance = 0
  }

  function onPointerMove(e) {
    if (penLine) {
      penMove(e)
      return
    }
    const last = pointers.get(e.pointerId)
    if (!last) {
      return
    }
    pointers.set(e.pointerId, [e.clientX, e.clientY])
    if (pointers.size == 1) {
      panX += e.clientX - last[0]
      panY += e.clientY - last[1]
      clampPan()
    }
    else if (pointers.size == 2) {
      const [a, b] = [...pointers.values()]
      const distance = Math.hypot(a[0] - b[0], a[1] - b[1])
      if (pinchDistance) {
        zoomAt(zoom * distance / pinchDistance, ...fromCenter((a[0] + b[0]) / 2, (a[1] + b[1]) / 2))
      }
      pinchDistance = distance
    }
  }

  function onPointerUp(e) {
    penUp()
    pointers.delete(e.pointerId)
    pinchDistance = 0
  }

  function onDoubleClick(e) {
    if (penOn) {
      return
    }
    if (zoom > 1) {
      resetZoom()
    }
    else {
      zoomAt(2, ...fromCenter(e.clientX, e.clientY))
    }
  }

  // not an onwheel attribute: preventDefault needs a non-passive listener
  $effect(() => {
    if (!view) {
      return
    }
    view.addEventListener('wheel', onWheel, { passive: false })
    return () => view.removeEventListener('wheel', onWheel)
  })

  // ---- file transfer ----

  const others = $derived(users.filter(user => user.sessionId != sessionId))

  function userName(peer) {
    for (const list of Object.values(usersByChannel)) {
      const user = list.find(u => u.sessionId == peer)
      if (user) {
        return user.name
      }
    }
    return `User ${peer}`
  }

  function percent(item) {
    return item.size ? `${Math.min(100, Math.floor(item.transferred * 100 / item.size))}%` : ''
  }

  function pickFile(peer) {
    sendTarget = peer
    fileInput.value = ''
    fileInput.click()
  }

  function onFilesPicked() {
    for (const file of fileInput.files) {
      files.sendFile(file, sendTarget)
    }
  }

  function sendTo(list, peer) {
    for (const file of list) {
      files.sendFile(file, peer)
    }
  }

  function hasFiles(e) {
    return e.dataTransfer?.types?.includes('Files')
  }

  function onDragOver(e) {
    if (hasFiles(e)) {
      e.preventDefault()
      dragging = true
    }
  }

  function onDragLeave(e) {
    if (!e.relatedTarget) {
      dragging = false
    }
  }

  function onDrop(e) {
    if (!hasFiles(e)) {
      return
    }
    e.preventDefault()
    dragging = false
    // folders can't be sent, only the files that were dropped
    const dropped = []
    for (const item of e.dataTransfer.items) {
      const entry = item.webkitGetAsEntry?.()
      if (item.kind == 'file' && (!entry || entry.isFile)) {
        const file = item.getAsFile()
        if (file) {
          dropped.push(file)
        }
      }
    }
    if (!dropped.length) {
      return
    }
    error = ''
    if (!current) {
      error = 'Join or start a channel first, then drop the files to send them'
    }
    else if (others.length == 0) {
      error = 'There is nobody else in this channel to send to'
    }
    else if (others.length == 1) {
      sendTo(dropped, others[0].sessionId)
    }
    else {
      dropPending = dropped
    }
  }

  function dropSend(peer) {
    sendTo(dropPending, peer)
    dropPending = null
  }

  function submitPassword(e) {
    e.preventDefault()
    // the browser's password bar above the keyboard goes once the field has no focus
    document.activeElement?.blur?.()
    needsPassword = false
    connect()
  }

  connect()

  onDestroy(() => {
    destroyed = true
    clearTimeout(reconnectTimer)
    stopMedia()
    ws?.close()
  })
</script>

<input type="file" multiple class="hidden" bind:this={fileInput} onchange={onFilesPicked}>

<div class="app" class:dragging ondragover={onDragOver} ondragleave={onDragLeave} ondrop={onDrop} role="presentation">
  <aside class="side">
    <header>
      <h1>ECPS</h1>
      <span class="status {status}">{status}</span>
    </header>

    {#if !needsPassword}
      <form class="name-form" onsubmit={submitName}>
        <label for="name" class="muted">Your name{myName ? `: ${myName}` : ''}</label>
        <div class="inline">
          <input id="name" maxlength="31" autocomplete="nickname" placeholder={myName || 'Name'} bind:value={nameInput}>
          <button class="small" type="submit" disabled={status != 'online'}>Set</button>
        </div>
        {#if nameNote}<span class="error hint">{nameNote}</span>{/if}
      </form>
    {/if}

    {#if needsPassword}
      <form onsubmit={submitPassword}>
        <label for="password">Password</label>
        <input id="password" type="password" autocomplete="current-password" bind:value={password}>
        <button class="primary" type="submit">Enter</button>
      </form>
    {:else}
      <section>
        <h2>Channels</h2>
        {#if visibleChannels.length == 0}
          <p class="muted">No channels yet.</p>
        {/if}
        <ul>
          {#each visibleChannels as channel (channel.id)}
            <li class:active={current?.channel == channel.id}>
              <button class="row" disabled={status != 'online' || !viewSupported} onclick={() => join(channel.id)}>
                <span>
                  {#if channel.locked}<span class="lock" title="Has a password" aria-label="Has a password">&#128274;</span>{/if}
                  {channel.name}{channel.hostSessionId == sessionId ? ' (you)' : ''}
                </span>
                <span class="muted">{watching(channel)} watching</span>
              </button>
              {#if lockPrompt?.channel == channel.id}
                <form class="lock-form" onsubmit={submitChannelPassword}>
                  {#if lockPrompt.message}<span class="muted">{lockPrompt.message}</span>{/if}
                  <!-- svelte-ignore a11y_autofocus -->
                  <input type="password" placeholder="Channel password" autocomplete="off" autofocus
                    aria-label="Channel password" bind:value={lockPrompt.text}>
                  <div class="file-actions">
                    <button class="primary small" type="submit" disabled={!lockPrompt.text}>Join</button>
                    <button class="small" type="button" onclick={() => { lockPrompt = null }}>Cancel</button>
                  </div>
                </form>
              {/if}
            </li>
          {/each}
        </ul>
      </section>

      {#if isHost}
        <section>
          <h2>Channel name</h2>
          <form onsubmit={renameChannel}>
            <div class="inline">
              <input maxlength="31" aria-label="New channel name" placeholder="Empty gives back your name"
                bind:value={channelNameInput}>
              <button class="small" type="submit">Rename</button>
            </div>
          </form>
          <button class="small danger" onclick={deleteChannel}>Delete channel</button>
        </section>
        <section>
          <h2>Channel password</h2>
          <form onsubmit={e => setChannelPassword(e)}>
            <input type="password" autocomplete="new-password" aria-label="New channel password"
              placeholder={currentLocked ? 'New password' : 'No password, anyone can join'} bind:value={newChannelPassword}>
            <div class="file-actions">
              <button class="primary small" type="submit" disabled={!newChannelPassword}>Set</button>
              {#if currentLocked}
                <button class="small" type="button" onclick={e => setChannelPassword(e, true)}>Remove</button>
              {/if}
            </div>
          </form>
          {#if passwordNote}<p class="muted hint">{passwordNote}</p>{/if}
        </section>
      {/if}

      {#if current && streamers.some(id => id != sessionId)}
        <section>
          <h2>Watching</h2>
          <ul>
            {#each streamers.filter(id => id != sessionId) as id (id)}
              <li class:active={watched == id}>
                <button class="row" disabled={!viewSupported} onclick={() => watchSource(id)}>
                  <span>{userName(id)}</span>
                  <span class="muted">{watched == id ? 'showing' : 'sharing'}</span>
                </button>
              </li>
            {/each}
          </ul>
        </section>
      {/if}

      {#if current}
        <section>
          <h2>Users</h2>
          <ul>
            {#each users as user (user.sessionId)}
              <li class="user">
                <span>
                  {user.name}{user.sessionId == sessionId ? ' (you)' : ''}
                  {#if user.isHost}<span class="muted">host</span>{/if}
                </span>
                {#if user.sessionId != sessionId}
                  <button class="small" onclick={() => pickFile(user.sessionId)}>Send file</button>
                {/if}
              </li>
            {/each}
          </ul>
        </section>
      {/if}

      {#if current && chatReady}
        <section class="chat">
          <h2>Chat</h2>
          <ul class="chat-list" bind:this={chatList}>
            {#each chatMessages as message (message.id)}
              {@const tag = chatTag(message.text)}
              {@const mine = message.from == sessionId}
              <li class="chat-message">
                {#if tag.kind == 'pin' || tag.kind == 'unpin'}
                  <span class="muted">{message.name} {tag.kind == 'pin' ? `pinned: ${tag.quote}` : 'unpinned a message'}</span>
                {:else}
                  <div class="chat-head">
                    <span class="chat-name">{message.name}</span>
                    <span class="muted chat-time">{chatTime(message.time)}</span>
                  </div>
                  {#if tag.kind == 'reply'}
                    <div class="chat-quote muted">{tag.name}: {tag.quote}</div>
                  {/if}
                  <div class="chat-text">{#each chatParts(tag.body) as part, i (i)}{#if part.url}<a href={part.url} target="_blank" rel="noopener noreferrer">{part.text}</a>{:else}{part.text}{/if}{/each}</div>
                  <div class="chat-actions">
                    <button class="link" onclick={() => replyChat(message)}>Reply</button>
                    {#if mine}
                      <button class="link" onclick={() => editChat(message)}>Edit</button>
                    {/if}
                    {#if mine || isHost}
                      <button class="link" onclick={() => deleteChat(message)}>Delete</button>
                    {/if}
                  </div>
                {/if}
              </li>
            {/each}
            {#if chatMessages.length == 0}
              <li class="muted">No messages yet.</li>
            {/if}
          </ul>
          <form onsubmit={submitChat}>
            {#if chatEditing}
              <div class="muted hint inline">Editing a message <button class="link" type="button" onclick={() => { chatEditing = null; chatInput = '' }}>Cancel</button></div>
            {:else if chatReply}
              <div class="muted hint inline">Replying to {chatReply.name} <button class="link" type="button" onclick={() => { chatReply = null }}>Cancel</button></div>
            {/if}
            <textarea rows="2" aria-label="Message" placeholder="Message (Enter sends, Shift+Enter new line)"
              bind:value={chatInput} onkeydown={onChatKey}></textarea>
            {#if chatBytes(chatInput) > 1000}
              <span class="muted hint">{chatBytes(chatInput)} / 1024 bytes, longer is cut</span>
            {/if}
            <button class="primary small" type="submit" disabled={!chatInput.trim()}>{chatEditing ? 'Save' : 'Send'}</button>
          </form>
        </section>
      {/if}

      {#if dropPending}
        <section>
          <h2>Send {dropPending.length == 1 ? dropPending[0].name : `${dropPending.length} files`} to</h2>
          <ul>
            {#each others as user (user.sessionId)}
              <li><button class="row" onclick={() => dropSend(user.sessionId)}>{user.name}</button></li>
            {/each}
          </ul>
          <button onclick={() => { dropPending = null }}>Cancel</button>
        </section>
      {/if}

      {#if transfers.length}
        <section>
          <h2>Files</h2>
          <ul>
            {#each transfers as item (item.handle)}
              <li class="file">
                <div class="file-head">
                  <span class="name">{item.name}</span>
                  <span class="muted">{formatBytes(item.size)}</span>
                </div>
                <div class="muted">{item.outgoing ? 'to' : 'from'} {userName(item.peer)}</div>
                {#if item.state == 'transferring'}
                  <progress max={item.size} value={item.transferred}></progress>
                  <div class="muted">{percent(item)} {formatBytes(item.transferred)}</div>
                {:else}
                  <div class="muted">{item.status}</div>
                {/if}
                {#if item.code}
                  <div class="muted">Code {item.code}</div>
                {/if}
                {#if !item.outgoing && item.state == 'offered'}
                  <div class="file-actions">
                    <button class="primary small" onclick={() => files.accept(item.handle)}>Accept</button>
                    <button class="small" onclick={() => files.decline(item.handle)}>Decline</button>
                  </div>
                {:else if !isFinished(item)}
                  <div class="file-actions">
                    <button class="small" onclick={() => files.cancel(item.handle)}>Cancel</button>
                  </div>
                {/if}
              </li>
            {/each}
          </ul>
          <p class="muted hint">
            End-to-end encrypted. If the code matches on both sides, nobody in between could read or change the file.
            {#if !canStreamToDisk}
              This browser keeps received files in memory (up to {formatBytes(memoryLimit)}). Use Chrome or Edge for bigger ones.
            {/if}
          </p>
          {#if transfers.some(isFinished)}
            <button class="small" onclick={() => files.clearFinished()}>Clear finished</button>
          {/if}
        </section>
      {/if}

      <div class="actions">
        {#if (shareSupported || cameraSupported) && audioShareSupported}
          <label class="check">
            <input type="checkbox" bind:checked={shareAudio} onchange={toggleShareAudio} disabled={sharing}>
            Share audio
          </label>
        {/if}
        {#if shareSupported}
          <button class="primary" disabled={status != 'online' || sharing} onclick={() => share(false)}>
            Share screen
          </button>
        {/if}
        {#if cameraSupported}
          <button disabled={status != 'online' || sharing} onclick={() => share(true)}>
            Share camera
          </button>
        {/if}
        {#if sharing}
          <button onclick={stopSharing}>Stop sharing</button>
        {/if}
        {#if current}
          <button onclick={leave}>Leave</button>
        {/if}
      </div>
    {/if}

    {#if !viewSupported}
      <p class="error">This browser can't play H.264 streams here. Open the https:// link, or try Chrome.</p>
    {/if}
    {#if !shareSupported && !cameraSupported && !needsPassword && status == 'online'}
      <p class="muted hint">
        {#if !window.isSecureContext}
          Sharing needs the https:// link.
        {:else if !encodesItself && (canRecordScreen() || canRecordCamera())}
          Sharing from this browser needs ffmpeg on the computer that runs the web gateway (on its PATH, or named by
          FFMPEG). Chrome and Edge share without it.
        {:else}
          This browser can't share video, it can only watch. Use Chrome or Edge, on a phone Chrome (Android) or Safari
          (iPhone).
        {/if}
      </p>
    {/if}
    {#if error}
      <p class="error">{error}</p>
    {/if}
  </aside>

  <main class="stage" bind:this={stage}>
    <div
      class="view"
      class:hidden={watched == null}
      class:zoomed={zoom > 1}
      bind:this={view}
      role="application"
      aria-label="Stream"
      style:transform="translate({panX}px, {panY}px) scale({zoom})"
      onpointerdown={onPointerDown}
      onpointermove={onPointerMove}
      onpointerup={onPointerUp}
      onpointercancel={onPointerUp}
      ondblclick={onDoubleClick}
    >
      <canvas bind:this={canvas} class:hidden={useMse}></canvas>
      <video bind:this={video} class:hidden={!useMse} muted playsinline></video>
      <canvas class="draw-overlay" bind:this={overlay}></canvas>
    </div>
    {#if watched != null}
      {#if penOn}
        <div class="pen-tools">
          {#each PEN_COLORS as color, i (i)}
            <button class="swatch" class:picked={penColor == i} style:background={cssColor(color)}
              aria-label="Colour {i + 1}" onclick={() => { penColor = i }}></button>
          {/each}
          <button class="small" onclick={penClear}>Clear</button>
        </div>
      {/if}
      <div class="controls">
        {#if canDraw}
          <button aria-pressed={penOn} class:on={penOn} title="Draw on the stream: everyone watching it and the one sharing it see the lines"
            onclick={() => { penOn = !penOn; penUp() }}>{penOn ? 'Stop drawing' : 'Draw'}</button>
        {/if}
        <button aria-label="Zoom out" disabled={zoom <= 1} onclick={() => zoomAt(zoom / ZOOM_STEP)}>-</button>
        <button aria-label="Reset zoom" disabled={zoom == 1} onclick={resetZoom}>{Math.round(zoom * 100)}%</button>
        <button aria-label="Zoom in" disabled={zoom >= MAX_ZOOM} onclick={() => zoomAt(zoom * ZOOM_STEP)}>+</button>
        {#if audioPlaySupported}
          <button aria-pressed={!audioMuted} onclick={toggleMute}>{audioMuted ? 'Unmute' : 'Mute'}</button>
        {/if}
        <button onclick={fullscreen}>Fullscreen</button>
      </div>
    {:else if sharing}
      <p class="muted">You are sharing your {sharingCamera ? 'camera' : 'screen'}. Nobody else here shares.</p>
    {:else if current}
      <p class="muted">Nobody shares here yet. Share your screen, or wait for someone.</p>
    {:else}
      <p class="muted">Pick a channel to watch.</p>
    {/if}
    {#if ownStream}
      <!-- what goes out, mirrored like a mirror for the camera -->
      <div class="own">
        <video class="own-preview" class:mirrored={sharingCamera} bind:this={ownPreview} muted playsinline autoplay
          aria-label="What you share"></video>
        {#if ownStats}<span class="own-stats">{ownStats}</span>{/if}
        {#if gatewayStats}<span class="own-stats">{gatewayStats}</span>{/if}
      </div>
    {/if}
  </main>
</div>

<style>
  :global(:root) {
    --bg: #101114;
    --panel: #181a1f;
    --line: #2a2d34;
    --text: #e8e9ec;
    --muted: #9195a0;
    --accent: #4f8cff;
    --danger: #ff6b6b;
  }
  :global(html, body, #app) {
    height: 100%;
    margin: 0;
  }
  :global(body) {
    background: var(--bg);
    color: var(--text);
    font: 15px/1.45 system-ui, sans-serif;
  }
  .app {
    display: grid;
    grid-template-columns: 280px 1fr;
    height: 100dvh;
  }
  .side {
    display: flex;
    flex-direction: column;
    gap: 16px;
    padding: 16px;
    background: var(--panel);
    border-right: 1px solid var(--line);
    overflow-y: auto;
  }
  header {
    display: flex;
    align-items: center;
    justify-content: space-between;
  }
  h1 {
    margin: 0;
    font-size: 18px;
  }
  h2 {
    margin: 0 0 8px;
    color: var(--muted);
    font-size: 12px;
    font-weight: 600;
    letter-spacing: 0.04em;
    text-transform: uppercase;
  }
  ul {
    display: flex;
    flex-direction: column;
    gap: 4px;
    margin: 0;
    padding: 0;
    list-style: none;
  }
  button, input {
    font: inherit;
    color: inherit;
  }
  button {
    min-height: 40px;
    padding: 8px 12px;
    background: transparent;
    border: 1px solid var(--line);
    border-radius: 6px;
    cursor: pointer;
  }
  button:disabled {
    opacity: 0.5;
    cursor: default;
  }
  input {
    width: 100%;
    box-sizing: border-box;
    min-height: 40px;
    padding: 8px;
    background: var(--bg);
    border: 1px solid var(--line);
    border-radius: 6px;
  }
  form {
    display: flex;
    flex-direction: column;
    gap: 8px;
  }
  .check {
    display: flex;
    align-items: center;
    gap: 8px;
    cursor: pointer;
  }
  .check input {
    width: auto;
    min-height: 0;
    margin: 0;
  }
  .primary {
    background: var(--accent);
    border-color: var(--accent);
    color: #fff;
  }
  .row {
    display: flex;
    justify-content: space-between;
    gap: 8px;
    width: 100%;
    text-align: left;
  }
  li.active .row {
    border-color: var(--accent);
  }
  .lock {
    margin-right: 4px;
    font-size: 0.85em;
  }
  .lock-form {
    margin-top: 6px;
  }
  .user {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: 8px;
    padding: 4px 0;
  }
  .small {
    min-height: 32px;
    padding: 4px 10px;
  }
  .inline {
    display: flex;
    align-items: center;
    gap: 8px;
  }
  .name-form {
    gap: 4px;
  }
  .danger {
    color: var(--danger);
    border-color: var(--danger);
    margin-top: 8px;
  }
  textarea {
    width: 100%;
    box-sizing: border-box;
    padding: 8px;
    font: inherit;
    color: inherit;
    background: var(--bg);
    border: 1px solid var(--line);
    border-radius: 6px;
    resize: vertical;
  }
  .chat-list {
    max-height: 40vh;
    overflow-y: auto;
    gap: 8px;
    margin-bottom: 8px;
  }
  .chat-message {
    display: flex;
    flex-direction: column;
    gap: 2px;
  }
  .chat-head {
    display: flex;
    justify-content: space-between;
    gap: 8px;
  }
  .chat-name {
    font-weight: 600;
    color: #f2cc73;
  }
  .chat-time {
    font-size: 11px;
  }
  .chat-quote {
    padding-left: 6px;
    border-left: 2px solid var(--line);
    font-size: 13px;
  }
  .chat-text {
    white-space: pre-wrap;
    overflow-wrap: anywhere;
  }
  .chat-text a {
    color: var(--accent);
  }
  .chat-text a:hover {
    color: #8fb6ff;
  }
  .chat-actions {
    display: flex;
    gap: 10px;
  }
  .link {
    min-height: 0;
    padding: 0;
    border: 0;
    color: var(--muted);
    font-size: 12px;
  }
  .link:hover {
    color: var(--text);
  }
  .file {
    display: flex;
    flex-direction: column;
    gap: 4px;
    padding: 8px;
    border: 1px solid var(--line);
    border-radius: 6px;
  }
  .file-head {
    display: flex;
    justify-content: space-between;
    gap: 8px;
  }
  .name {
    overflow-wrap: anywhere;
  }
  .file-actions {
    display: flex;
    gap: 8px;
  }
  .hint {
    margin: 8px 0;
    font-size: 12px;
  }
  progress {
    width: 100%;
  }
  .app.dragging .stage {
    outline: 3px dashed var(--accent);
    outline-offset: -6px;
  }
  .actions {
    display: flex;
    flex-direction: column;
    gap: 8px;
    margin-top: auto;
  }
  .muted {
    color: var(--muted);
  }
  .error {
    margin: 0;
    color: var(--danger);
  }
  .status {
    color: var(--muted);
    font-size: 12px;
  }
  .status.online {
    color: #4cd08a;
  }
  .stage {
    position: relative;
    display: flex;
    align-items: center;
    justify-content: center;
    min-width: 0;
    min-height: 0;
    background: #000;
  }
  canvas, video {
    max-width: 100%;
    max-height: 100%;
  }
  .hidden {
    display: none;
  }
  .stage {
    overflow: hidden;
  }
  .own {
    position: absolute;
    right: 12px;
    bottom: 12px;
    width: min(28%, 240px);
    display: flex;
    flex-direction: column;
    align-items: stretch;
    gap: 4px;
    z-index: 2;
  }
  .own-preview {
    width: 100%;
    max-height: 30vh;
    border: 1px solid var(--line);
    border-radius: 6px;
    background: #000;
  }
  .own-stats {
    font-size: 11px;
    color: var(--muted);
    text-align: right;
    text-shadow: 0 0 3px #000;
  }
  .own-preview.mirrored {
    transform: scaleX(-1);
  }
  .view {
    position: absolute;
    inset: 0;
    display: flex;
    align-items: center;
    justify-content: center;
    touch-action: none;
    user-select: none;
  }
  .view.zoomed {
    cursor: grab;
  }
  .view.hidden {
    display: none;
  }
  .controls {
    position: absolute;
    right: 12px;
    bottom: 12px;
    display: flex;
    gap: 4px;
  }
  .controls button {
    min-width: 40px;
    background: rgba(0, 0, 0, 0.6);
  }
  .controls button.on {
    border-color: var(--accent);
  }
  .draw-overlay {
    position: absolute;
    pointer-events: none;
    max-width: none;
    max-height: none;
  }
  .pen-tools {
    position: absolute;
    left: 12px;
    top: 50%;
    transform: translateY(-50%);
    display: flex;
    flex-direction: column;
    gap: 6px;
    padding: 6px;
    background: rgba(0, 0, 0, 0.6);
    border-radius: 8px;
    z-index: 3;
  }
  .swatch {
    width: 28px;
    min-height: 28px;
    height: 28px;
    padding: 0;
    border-radius: 50%;
    border: 2px solid rgba(255, 255, 255, 0.3);
  }
  .swatch.picked {
    border-color: #fff;
    transform: scale(1.15);
  }
  @media (max-width: 720px) {
    .app {
      grid-template-columns: 1fr;
      grid-template-rows: 56dvh 1fr;
    }
    .stage {
      grid-row: 1;
    }
    .side {
      grid-row: 2;
      border-right: 0;
      border-top: 1px solid var(--line);
    }
  }
</style>
