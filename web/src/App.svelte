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
        if (pendingStream || pendingCreate) {
          pendingCreate = false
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
        selectedChannel = message.channel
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
      if (!showChat && chatReady && message.from != sessionId) {
        chatUnread = true
      }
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


  // ---- the layout, as in the app: the channels at the left, the stream between, the chat at the right. A panel
  // closed with its X opens again from the bar under the stream
  let showChannels = $state(loadSetting('ecps.showChannels', true))
  let showChat = $state(loadSetting('ecps.showChat', true))
  // the channel whose details show under the list: the one you are in, else the one clicked
  let selectedChannel = $state(null)
  let channelSearch = $state('')
  let detailTab = $state('users')
  let nameOpen = $state(false)
  let shareMenu = $state(false)
  let chatUnread = $state(false)
  let toolbarShown = $state(true)
  let toolbarTimer = null
  // a channel asked for with New channel, made once the next session is ready
  let pendingCreate = false

  const shownChannels = $derived(channels.filter(c => !channelSearch.trim() ||
    c.name.toLowerCase().includes(channelSearch.trim().toLowerCase())))
  const detailChannel = $derived(channels.find(c => c.id == (current?.channel ?? selectedChannel)) ?? null)
  const detailJoined = $derived(detailChannel != null && detailChannel.id == current?.channel)

  function togglePanel(which) {
    if (which == 'channels') {
      showChannels = !showChannels
      saveSetting('ecps.showChannels', showChannels)
    }
    else {
      showChat = !showChat
      saveSetting('ecps.showChat', showChat)
      if (showChat) {
        chatUnread = false
      }
    }
  }

  // a channel of your own, without sharing anything yet
  function newChannel() {
    error = ''
    if (current) {
      pendingCreate = true
      freshSession()
    }
    else {
      send({ t: 'share' })
    }
  }

  function clickChannel(channel) {
    selectedChannel = channel.id
    if (channel.id != current?.channel) {
      detailTab = 'users'
    }
  }

  // the bar under the stream: shown while the mouse moves over the stream, gone when it rests
  function pokeToolbar() {
    toolbarShown = true
    clearTimeout(toolbarTimer)
    toolbarTimer = setTimeout(() => { toolbarShown = false }, 1800)
  }

  function startShare(camera) {
    shareMenu = false
    share(camera)
  }

  function closeMenus(event) {
    if (!event.target.closest?.('.menu-anchor')) {
      shareMenu = false
      nameOpen = false
    }
  }

  // the app's icons, drawn as lines like its own
  const ICONS = {
    server: '<rect x="3" y="4" width="18" height="7" rx="2"/><rect x="3" y="13" width="18" height="7" rx="2"/><path d="M7 7.5h.01M7 16.5h.01"/>',
    plus: '<path d="M12 5v14M5 12h14"/>',
    chat: '<path d="M21 12a8 8 0 0 1-11.6 7.1L4 20l1-4.6A8 8 0 1 1 21 12z"/>',
    close: '<path d="M6 6l12 12M18 6L6 18"/>',
    speaker: '<path d="M4 9v6h4l5 4V5L8 9H4z"/><path d="M16.5 8.5a5 5 0 0 1 0 7M19 6a8.5 8.5 0 0 1 0 12"/>',
    muted: '<path d="M4 9v6h4l5 4V5L8 9H4z"/><path d="M17 9l5 6M22 9l-5 6"/>',
    pen: '<path d="M4 20l4-1L19 8a2.1 2.1 0 0 0-3-3L5 16l-1 4z"/>',
    full: '<path d="M4 9V4h5M20 9V4h-5M4 15v5h5M20 15v5h-5"/>',
    eye: '<path d="M2 12s3.5-7 10-7 10 7 10 7-3.5 7-10 7S2 12 2 12z"/><circle cx="12" cy="12" r="3"/>',
    file: '<path d="M14 3H6a2 2 0 0 0-2 2v14a2 2 0 0 0 2 2h12a2 2 0 0 0 2-2V9z"/><path d="M14 3v6h6M12 18v-6M9 15l3-3 3 3"/>',
    monitor: '<rect x="3" y="4" width="18" height="12" rx="2"/><path d="M8 20h8M12 16v4"/>',
    camera: '<rect x="2" y="6" width="14" height="12" rx="2"/><path d="M16 10l6-3v10l-6-3"/>',
    stop: '<rect x="6" y="6" width="12" height="12" rx="2"/>',
    leave: '<path d="M15 4h3a2 2 0 0 1 2 2v12a2 2 0 0 1-2 2h-3M10 17l-5-5 5-5M5 12h11"/>',
    join: '<path d="M10 17l5-5-5-5M15 12H3M15 4h3a2 2 0 0 1 2 2v12a2 2 0 0 1-2 2h-3"/>',
    lock: '<rect x="5" y="11" width="14" height="10" rx="2"/><path d="M8 11V7a4 4 0 0 1 8 0v4"/>',
    chevron: '<path d="M6 9l6 6 6-6"/>',
    back: '<path d="M15 6l-6 6 6 6"/>',
    user: '<circle cx="12" cy="8" r="4"/><path d="M4 21a8 8 0 0 1 16 0"/>',
    zoomIn: '<circle cx="11" cy="11" r="7"/><path d="M21 21l-4.3-4.3M8 11h6M11 8v6"/>',
    zoomOut: '<circle cx="11" cy="11" r="7"/><path d="M21 21l-4.3-4.3M8 11h6"/>',
    search: '<circle cx="11" cy="11" r="7"/><path d="M21 21l-4.3-4.3"/>'
  }
  const iconSvg = name => `<svg viewBox="0 0 24 24">${ICONS[name] ?? ''}</svg>`

  connect()

  onDestroy(() => {
    destroyed = true
    clearTimeout(reconnectTimer)
    stopMedia()
    ws?.close()
  })
</script>

<input type="file" multiple class="hidden" bind:this={fileInput} onchange={onFilesPicked}>

{#snippet ico(name)}<span class="ico" aria-hidden="true">{@html iconSvg(name)}</span>{/snippet}

<div class="app" class:dragging
  onclick={closeMenus} ondragover={onDragOver} ondragleave={onDragLeave} ondrop={onDrop} role="presentation">
  <nav class="topbar">
    <span class="brand">ECPS</span>
    <span class="conn {status}" title={status}><span class="dot"></span>{status}</span>
    <span class="grow"></span>
    {#if !needsPassword}
      <div class="menu-anchor">
        <button class="chip" onclick={() => { nameOpen = !nameOpen }} title="Your name">
          {@render ico('user')}<span>{myName || 'Set your name'}</span>
        </button>
        {#if nameOpen}
          <form class="popover" onsubmit={e => { submitName(e); if (!nameNote) nameOpen = false }}>
            <label for="name" class="muted">Your name</label>
            <div class="inline">
              <!-- svelte-ignore a11y_autofocus -->
              <input id="name" maxlength="31" autocomplete="nickname" autofocus placeholder={myName || 'Name'} bind:value={nameInput}>
              <button class="btn accent" type="submit" disabled={status != 'online'}>Set</button>
            </div>
            {#if nameNote}<span class="error hint">{nameNote}</span>{/if}
          </form>
        {/if}
      </div>
    {/if}
  </nav>

  <div class="body">
  {#if showChannels}
    <aside class="panel left">
      <div class="panel-head">
        <span class="panel-tab">{@render ico('server')}Channels</span>
        <span class="grow"></span>
        <button class="icon-btn" title="Close" onclick={() => togglePanel('channels')}>{@render ico('close')}</button>
      </div>

      {#if needsPassword}
        <form class="pad" onsubmit={submitPassword}>
          <label for="password">Password</label>
          <input id="password" type="password" autocomplete="current-password" bind:value={password}>
          <button class="btn accent" type="submit">Enter</button>
        </form>
      {:else}
        <div class="search-row">
          <label class="search">
            {@render ico('search')}
            <input placeholder="Search channels" aria-label="Search channels" bind:value={channelSearch}>
          </label>
          {#if current}
            <button class="icon-btn" title="Leave the channel" onclick={leave}>{@render ico('leave')}</button>
          {/if}
          <button class="icon-btn" title="New channel" disabled={status != 'online'} onclick={newChannel}>{@render ico('plus')}</button>
        </div>

        <ul class="channels">
          {#each shownChannels as channel (channel.id)}
            {@const mine = channel.hostSessionId == sessionId}
            {@const joined = current?.channel == channel.id}
            {@const live = joined && streamers.length > 0}
            <li>
              <button class="channel" class:selected={detailChannel?.id == channel.id}
                disabled={status != 'online'} title="Double click to join"
                onclick={() => clickChannel(channel)} ondblclick={() => { if (!joined && viewSupported) join(channel.id) }}>
                <span class="live-dot" class:live></span>
                <span class="channel-name">{channel.name}</span>
                {#if mine}<span class="tag accent">yours</span>{:else if joined}<span class="tag green">joined</span>{/if}
                {#if channel.locked}<span class="lock" title="Has a password">{@render ico('lock')}</span>{/if}
                <span class="grow"></span>
                <span class="viewers">{watching(channel)} {watching(channel) == 1 ? 'viewer' : 'viewers'}</span>
              </button>
              {#if lockPrompt?.channel == channel.id}
                <form class="lock-form" onsubmit={submitChannelPassword}>
                  {#if lockPrompt.message}<span class="muted">{lockPrompt.message}</span>{/if}
                  <!-- svelte-ignore a11y_autofocus -->
                  <input type="password" placeholder="Channel password" autocomplete="off" autofocus
                    aria-label="Channel password" bind:value={lockPrompt.text}>
                  <div class="row-btns">
                    <button class="btn accent" type="submit" disabled={!lockPrompt.text}>Join</button>
                    <button class="btn" type="button" onclick={() => { lockPrompt = null }}>Cancel</button>
                  </div>
                </form>
              {/if}
            </li>
          {/each}
          {#if channels.length == 0}
            <li class="empty-list">
              <span class="muted">No channels yet</span>
              <button class="btn accent" disabled={status != 'online'} onclick={newChannel}>Create a channel</button>
            </li>
          {:else if shownChannels.length == 0}
            <li class="empty-list"><span class="muted">No channel matches</span></li>
          {/if}
        </ul>

        {#if detailChannel}
          <section class="details">
            <div class="details-title">
              <span class="title">{detailChannel.name}</span>
              {#if detailChannel.hostSessionId == sessionId}<span class="tag accent">yours</span>{/if}
            </div>
            {#if detailJoined}
              <div class="tabs">
                <button class:on={detailTab == 'users'} onclick={() => { detailTab = 'users' }}>Users</button>
                {#if isHost}
                  <button class:on={detailTab == 'manage'} onclick={() => { detailTab = 'manage' }}>Manage</button>
                {/if}
                {#if transfers.length}
                  <button class:on={detailTab == 'files'} onclick={() => { detailTab = 'files' }}>Files</button>
                {/if}
              </div>

              {#if detailTab == 'manage' && isHost}
                <div class="tab-body">
                  {#if (shareSupported || cameraSupported) && audioShareSupported}
                    <label class="check">
                      <input type="checkbox" bind:checked={shareAudio} onchange={toggleShareAudio} disabled={sharing}>
                      Share audio
                    </label>
                  {/if}
                  <form onsubmit={renameChannel}>
                    <span class="label">Channel name</span>
                    <div class="inline">
                      <input maxlength="31" aria-label="New channel name" placeholder="Empty gives back your name"
                        bind:value={channelNameInput}>
                      <button class="btn" type="submit">Rename</button>
                    </div>
                  </form>
                  <form onsubmit={e => setChannelPassword(e)}>
                    <span class="label">Password</span>
                    <div class="inline">
                      <input type="password" autocomplete="new-password" aria-label="New channel password"
                        placeholder={currentLocked ? 'New password' : 'None, anyone can join'} bind:value={newChannelPassword}>
                      <button class="btn accent" type="submit" disabled={!newChannelPassword}>Set</button>
                    </div>
                    {#if currentLocked}
                      <button class="btn" type="button" onclick={e => setChannelPassword(e, true)}>Remove password</button>
                    {/if}
                    {#if passwordNote}<span class="muted hint">{passwordNote}</span>{/if}
                  </form>
                  <button class="btn danger" onclick={deleteChannel}>Delete channel</button>
                </div>
              {:else if detailTab == 'files' && transfers.length}
                <div class="tab-body">
                  <ul class="files">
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
                        {#if item.code}<div class="muted">Code {item.code}</div>{/if}
                        {#if !item.outgoing && item.state == 'offered'}
                          <div class="row-btns">
                            <button class="btn accent" onclick={() => files.accept(item.handle)}>Accept</button>
                            <button class="btn" onclick={() => files.decline(item.handle)}>Decline</button>
                          </div>
                        {:else if !isFinished(item)}
                          <div class="row-btns">
                            <button class="btn" onclick={() => files.cancel(item.handle)}>Cancel</button>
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
                    <button class="btn" onclick={() => files.clearFinished()}>Clear finished</button>
                  {/if}
                </div>
              {:else}
                <ul class="users">
                  {#each users as user (user.sessionId)}
                    {@const me = user.sessionId == sessionId}
                    {@const userLive = streamers.includes(user.sessionId)}
                    <li class="user" class:watched={watched == user.sessionId}>
                      <span class="user-name">{user.name}</span>
                      {#if me}<span class="muted">(you)</span>{/if}
                      {#if user.isHost}<span class="tag accent">host</span>{/if}
                      {#if userLive}<span class="tag red">live</span>{/if}
                      <span class="dim">#{user.sessionId}</span>
                      <span class="grow"></span>
                      {#if userLive && !me}
                        <button class="icon-btn" class:on={watched == user.sessionId} title="Watch" disabled={!viewSupported}
                          onclick={() => watchSource(user.sessionId)}>{@render ico('eye')}</button>
                      {/if}
                      {#if !me}
                        <button class="icon-btn" title="Send a file" onclick={() => pickFile(user.sessionId)}>{@render ico('file')}</button>
                      {/if}
                    </li>
                  {/each}
                </ul>
              {/if}
            {:else}
              <div class="tab-body">
                <span class="muted">{watching(detailChannel)} watching{detailChannel.locked ? ', has a password' : ''}</span>
                <button class="btn accent" disabled={status != 'online' || !viewSupported} onclick={() => join(detailChannel.id)}>
                  {@render ico('join')}Join
                </button>
              </div>
            {/if}
          </section>
        {/if}
      {/if}

      {#if !viewSupported || error || (!shareSupported && !cameraSupported && !needsPassword && status == 'online')}
        <div class="notes">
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
          {#if error}<p class="error">{error}</p>{/if}
        </div>
      {/if}
    </aside>
  {/if}

  <main class="stage" bind:this={stage} onpointermove={pokeToolbar} onpointerdown={pokeToolbar}>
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

    {#if watched == null}
      <div class="empty-stage">
        {#if needsPassword}
          <span class="muted">Enter the page password at the left.</span>
        {:else if sharing}
          <span class="muted">You are sharing your {sharingCamera ? 'camera' : 'screen'}. Nobody else here shares.</span>
        {:else if current}
          <span class="muted">Nobody shares here yet. Share your screen, or wait for someone.</span>
        {:else if channels.length == 0}
          <span class="muted">No channels yet</span>
          <button class="btn accent" disabled={status != 'online'} onclick={newChannel}>Create a channel</button>
        {:else}
          <span class="muted">Pick a channel to watch</span>
        {/if}
      </div>
    {/if}

    {#if watched != null && penOn}
      <div class="pen-tools">
        {#each PEN_COLORS as color, i (i)}
          <button class="swatch" class:picked={penColor == i} style:background={cssColor(color)}
            aria-label="Colour {i + 1}" onclick={() => { penColor = i }}></button>
        {/each}
        <button class="btn" onclick={penClear}>Clear</button>
      </div>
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

    {#if dropPending}
      <div class="drop-popup">
        <span class="title">Send {dropPending.length == 1 ? dropPending[0].name : `${dropPending.length} files`} to</span>
        <ul>
          {#each others as user (user.sessionId)}
            <li><button class="btn wide" onclick={() => dropSend(user.sessionId)}>{user.name}</button></li>
          {/each}
        </ul>
        <button class="btn" onclick={() => { dropPending = null }}>Cancel</button>
      </div>
    {/if}

    {#if !needsPassword}
      <div class="toolbar" class:shown={toolbarShown || watched == null || shareMenu}>
        <div class="tb-side">
          <button class="icon-btn" class:on={showChannels} title="Channels" onclick={() => togglePanel('channels')}>{@render ico('server')}</button>
          {#if audioPlaySupported && watched != null}
            <button class="icon-btn" title={audioMuted ? 'Unmute' : 'Mute'} onclick={toggleMute}>{@render ico(audioMuted ? 'muted' : 'speaker')}</button>
          {/if}
          <span class="conn-dot {status}" title={status}></span>
          {#if canDraw}
            <button class="icon-btn" class:on={penOn} aria-pressed={penOn}
              title="Draw on the stream: everyone watching it and the one sharing it see the lines"
              onclick={() => { penOn = !penOn; penUp() }}>{@render ico('pen')}</button>
          {/if}
          {#if watched != null}
            <button class="icon-btn" title="Zoom out" disabled={zoom <= 1} onclick={() => zoomAt(zoom / ZOOM_STEP)}>{@render ico('zoomOut')}</button>
            <button class="zoom-text" title="Reset zoom" disabled={zoom == 1} onclick={resetZoom}>{Math.round(zoom * 100)}%</button>
            <button class="icon-btn" title="Zoom in" disabled={zoom >= MAX_ZOOM} onclick={() => zoomAt(zoom * ZOOM_STEP)}>{@render ico('zoomIn')}</button>
          {/if}
        </div>

        <div class="tb-center">
          {#if sharing}
            <button class="pill stop" onclick={stopSharing}>{@render ico('stop')}Stop sharing</button>
          {:else if shareSupported || cameraSupported}
            <div class="menu-anchor pill-group">
              <button class="pill go" disabled={status != 'online'} onclick={() => startShare(!shareSupported)}>
                {@render ico(shareSupported ? 'monitor' : 'camera')}{shareSupported ? 'Share screen' : 'Share camera'}
              </button>
              {#if shareSupported && cameraSupported}
                <button class="pill go more" title="More" disabled={status != 'online'} onclick={() => { shareMenu = !shareMenu }}>{@render ico('chevron')}</button>
              {/if}
              {#if shareMenu}
                <div class="popover up">
                  <button class="menu-item" onclick={() => startShare(false)}>{@render ico('monitor')}Share screen</button>
                  <button class="menu-item" onclick={() => startShare(true)}>{@render ico('camera')}Share camera</button>
                  {#if audioShareSupported}
                    <label class="check menu-item">
                      <input type="checkbox" bind:checked={shareAudio} onchange={toggleShareAudio}>
                      Share audio
                    </label>
                  {/if}
                </div>
              {/if}
            </div>
          {/if}
        </div>

        <div class="tb-side right">
          {#if current && chatReady}
            <button class="icon-btn" class:on={showChat} title="Chat" onclick={() => togglePanel('chat')}>
              {@render ico('chat')}{#if chatUnread && !showChat}<span class="unread"></span>{/if}
            </button>
          {/if}
          <button class="icon-btn" title="Fullscreen" onclick={fullscreen}>{@render ico('full')}</button>
        </div>
      </div>
    {/if}
  </main>

  {#if showChat && current && chatReady}
    <aside class="panel right">
      <div class="panel-head">
        <span class="panel-tab">{@render ico('chat')}Chat</span>
        <span class="grow"></span>
        <button class="icon-btn" title="Close" onclick={() => togglePanel('chat')}>{@render ico('close')}</button>
      </div>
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
      <form class="chat-form" onsubmit={submitChat}>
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
        <button class="btn accent" type="submit" disabled={!chatInput.trim()}>{chatEditing ? 'Save' : 'Send'}</button>
      </form>
    </aside>
  {/if}
  </div>
</div>

<style>
  :global(:root) {
    --accent: #1959ff;
    --accent-hover: #337aff;
    --bg: #070b18;
    --panel: rgba(14, 20, 40, 0.72);
    --surface: rgba(255, 255, 255, 0.05);
    --surface-hover: rgba(255, 255, 255, 0.09);
    --line: rgba(255, 255, 255, 0.07);
    --text: #e6e6e6;
    --muted: #909090;
    --dim: #6a6a6a;
    --danger: #ff4040;
    --green: #3ccf6e;
  }
  :global(html, body, #app) {
    height: 100%;
    margin: 0;
  }
  :global(body) {
    background:
      radial-gradient(ellipse at 20% 0%, rgba(25, 89, 255, 0.22), transparent 60%),
      radial-gradient(ellipse at 100% 100%, rgba(25, 89, 255, 0.12), transparent 55%),
      var(--bg);
    color: var(--text);
    font: 14px/1.4 "Segoe UI", system-ui, sans-serif;
  }
  .app {
    display: flex;
    flex-direction: column;
    padding: 0 6px 6px;
    height: 100dvh;
    box-sizing: border-box;
  }
  .body {
    flex: 1;
    display: flex;
    gap: 6px;
    min-height: 0;
  }

  /* ---- top bar */
  .topbar {
    flex: none;
    height: 40px;
    display: flex;
    align-items: center;
    gap: 12px;
    padding: 0 6px;
  }
  .brand {
    font-weight: 700;
    letter-spacing: 0.08em;
    color: #fff;
  }
  .conn {
    display: flex;
    align-items: center;
    gap: 6px;
    color: var(--muted);
    font-size: 12px;
  }
  .dot, .conn-dot {
    width: 8px;
    height: 8px;
    border-radius: 50%;
    background: #777;
  }
  .conn.online .dot, .conn-dot.online { background: var(--green); }
  .conn-dot { margin: 0 6px; }
  .grow { flex: 1; }

  /* ---- panels */
  .panel {
    display: flex;
    flex-direction: column;
    min-height: 0;
    overflow: hidden;
    background: var(--panel);
    border: 1px solid var(--line);
    border-radius: 8px;
    backdrop-filter: blur(12px);
    box-shadow: 0 0 24px rgba(25, 89, 255, 0.08);
  }
  .panel.left, .panel.right { flex: none; width: 300px; }
  .panel-head {
    display: flex;
    align-items: center;
    gap: 6px;
    padding: 4px 4px 0 4px;
    border-bottom: 1px solid var(--line);
  }
  .panel-tab {
    display: flex;
    align-items: center;
    gap: 6px;
    padding: 6px 12px;
    background: rgba(25, 89, 255, 0.35);
    border-radius: 6px 6px 0 0;
    border-bottom: 2px solid var(--accent);
    font-weight: 600;
  }
  .pad { padding: 10px; }

  /* ---- controls */
  button, input, textarea {
    font: inherit;
    color: inherit;
  }
  button { cursor: pointer; }
  button:disabled { opacity: 0.45; cursor: default; }
  input, textarea {
    width: 100%;
    box-sizing: border-box;
    padding: 6px 8px;
    background: rgba(0, 0, 0, 0.35);
    border: 1px solid var(--line);
    border-radius: 6px;
    outline: none;
  }
  input:focus, textarea:focus { border-color: var(--accent); }
  textarea { resize: vertical; }
  form {
    display: flex;
    flex-direction: column;
    gap: 6px;
  }
  .btn {
    display: inline-flex;
    align-items: center;
    justify-content: center;
    gap: 6px;
    min-height: 30px;
    padding: 4px 12px;
    background: var(--surface);
    border: 1px solid var(--line);
    border-radius: 6px;
    white-space: nowrap;
  }
  .btn:hover:not(:disabled) { background: var(--surface-hover); }
  .btn.accent { background: var(--accent); border-color: var(--accent); color: #fff; }
  .btn.accent:hover:not(:disabled) { background: var(--accent-hover); }
  .btn.danger { color: var(--danger); border-color: rgba(255, 64, 64, 0.5); }
  .btn.danger:hover:not(:disabled) { background: rgba(255, 64, 64, 0.15); }
  .btn.wide { width: 100%; justify-content: flex-start; }
  .icon-btn {
    position: relative;
    display: inline-flex;
    align-items: center;
    justify-content: center;
    width: 30px;
    height: 30px;
    padding: 0;
    background: transparent;
    border: 0;
    border-radius: 6px;
    color: var(--muted);
  }
  .icon-btn:hover:not(:disabled) { background: var(--surface-hover); color: var(--text); }
  .icon-btn.on { color: #fff; background: rgba(25, 89, 255, 0.35); }
  .ico { display: inline-flex; width: 18px; height: 18px; }
  .ico :global(svg) {
    width: 100%;
    height: 100%;
    fill: none;
    stroke: currentColor;
    stroke-width: 1.8;
    stroke-linecap: round;
    stroke-linejoin: round;
  }
  .chip {
    display: flex;
    align-items: center;
    gap: 6px;
    padding: 4px 10px;
    background: var(--surface);
    border: 1px solid var(--line);
    border-radius: 999px;
  }
  .chip:hover { background: var(--surface-hover); }
  .menu-anchor { position: relative; }
  .popover {
    position: absolute;
    right: 0;
    top: calc(100% + 6px);
    z-index: 20;
    min-width: 240px;
    padding: 10px;
    background: rgba(14, 20, 40, 0.96);
    border: 1px solid var(--line);
    border-radius: 8px;
    box-shadow: 0 8px 24px rgba(0, 0, 0, 0.5);
  }
  .popover.up {
    top: auto;
    bottom: calc(100% + 8px);
    left: 50%;
    right: auto;
    transform: translateX(-50%);
    min-width: 180px;
    padding: 4px;
    display: flex;
    flex-direction: column;
  }
  .menu-item {
    display: flex;
    align-items: center;
    gap: 8px;
    padding: 8px 10px;
    background: transparent;
    border: 0;
    border-radius: 6px;
    text-align: left;
  }
  .menu-item:hover { background: var(--surface-hover); }
  .inline {
    display: flex;
    align-items: center;
    gap: 6px;
  }
  .row-btns { display: flex; gap: 6px; }
  .check {
    display: flex;
    align-items: center;
    gap: 8px;
    cursor: pointer;
  }
  .check input { width: auto; margin: 0; accent-color: var(--accent); }
  .label { color: var(--muted); font-size: 12px; }

  /* ---- channels */
  .search-row {
    display: flex;
    align-items: center;
    gap: 4px;
    padding: 8px;
  }
  .search {
    flex: 1;
    position: relative;
    display: flex;
    align-items: center;
    color: var(--muted);
  }
  .search .ico { position: absolute; left: 8px; width: 15px; height: 15px; }
  .search input { padding-left: 30px; }
  ul {
    display: flex;
    flex-direction: column;
    margin: 0;
    padding: 0;
    list-style: none;
  }
  .channels {
    gap: 2px;
    padding: 0 8px 8px;
    overflow-y: auto;
    flex: 1 1 40%;
    min-height: 80px;
  }
  .channel {
    position: relative;
    display: flex;
    align-items: center;
    gap: 8px;
    width: 100%;
    padding: 8px 10px 8px 14px;
    background: transparent;
    border: 0;
    border-radius: 6px;
    text-align: left;
  }
  .channel:hover:not(:disabled) { background: var(--surface-hover); }
  .channel.selected { background: rgba(25, 89, 255, 0.22); }
  .channel.selected::before {
    content: '';
    position: absolute;
    left: 0;
    top: 6px;
    bottom: 6px;
    width: 3px;
    border-radius: 2px;
    background: var(--accent);
  }
  .live-dot {
    flex: none;
    width: 8px;
    height: 8px;
    border-radius: 50%;
    background: #666;
  }
  .live-dot.live { background: var(--danger); box-shadow: 0 0 6px var(--danger); }
  .channel-name {
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .lock { display: inline-flex; color: var(--muted); }
  .lock .ico { width: 13px; height: 13px; }
  .viewers { color: var(--muted); font-size: 12px; white-space: nowrap; }
  .tag {
    flex: none;
    padding: 0 7px;
    border-radius: 999px;
    font-size: 11px;
    line-height: 18px;
  }
  .tag.accent { background: rgba(25, 89, 255, 0.3); color: #9db8ff; }
  .tag.green { background: rgba(60, 207, 110, 0.2); color: var(--green); }
  .tag.red { background: rgba(255, 64, 64, 0.22); color: #ff7b7b; }
  .empty-list {
    display: flex;
    flex-direction: column;
    align-items: center;
    gap: 10px;
    padding: 20px 0;
  }
  .lock-form { padding: 6px 10px 8px; }

  .details {
    display: flex;
    flex-direction: column;
    flex: 1 1 60%;
    min-height: 0;
    border-top: 1px solid var(--line);
  }
  .details-title {
    display: flex;
    align-items: center;
    gap: 8px;
    padding: 10px 12px 4px;
  }
  .title { font-weight: 700; font-size: 15px; }
  .tabs {
    display: flex;
    gap: 2px;
    padding: 4px 8px 0;
    border-bottom: 1px solid var(--line);
  }
  .tabs button {
    padding: 6px 12px;
    background: transparent;
    border: 0;
    border-bottom: 2px solid transparent;
    color: var(--muted);
  }
  .tabs button:hover { color: var(--text); }
  .tabs button.on { color: #fff; border-bottom-color: var(--accent); }
  .tab-body {
    display: flex;
    flex-direction: column;
    gap: 12px;
    padding: 10px 12px;
    overflow-y: auto;
  }
  .users {
    gap: 2px;
    padding: 6px 8px;
    overflow-y: auto;
  }
  .user {
    display: flex;
    align-items: center;
    gap: 6px;
    min-height: 32px;
    padding: 0 6px;
    border-radius: 6px;
  }
  .user:hover { background: var(--surface); }
  .user.watched { background: rgba(25, 89, 255, 0.15); }
  .user-name { overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
  .dim { color: var(--dim); font-size: 12px; }
  .files { gap: 6px; }
  .file {
    display: flex;
    flex-direction: column;
    gap: 4px;
    padding: 8px;
    background: var(--surface);
    border-radius: 6px;
  }
  .file-head { display: flex; justify-content: space-between; gap: 8px; }
  .name { overflow-wrap: anywhere; }
  progress { width: 100%; accent-color: var(--accent); }
  .notes { padding: 8px 12px; border-top: 1px solid var(--line); }

  /* ---- chat */
  .chat-list {
    flex: 1;
    gap: 10px;
    padding: 10px 12px;
    overflow-y: auto;
  }
  .chat-message { display: flex; flex-direction: column; gap: 2px; }
  .chat-head { display: flex; justify-content: space-between; gap: 8px; }
  .chat-name { font-weight: 600; color: #f2cc73; }
  .chat-time { font-size: 11px; }
  .chat-quote { padding-left: 6px; border-left: 2px solid var(--accent); font-size: 13px; }
  .chat-text { white-space: pre-wrap; overflow-wrap: anywhere; }
  .chat-text a { color: #5b8cff; }
  .chat-text a:hover { color: #8fb0ff; }
  .chat-actions { display: flex; gap: 10px; }
  .chat-form { padding: 8px; border-top: 1px solid var(--line); }
  .link {
    padding: 0;
    background: none;
    border: 0;
    color: var(--muted);
    font-size: 12px;
  }
  .link:hover { color: var(--text); }

  .muted { color: var(--muted); }
  .error { margin: 0; color: var(--danger); }
  .hint { margin: 4px 0; font-size: 12px; }
  .hidden { display: none; }

  /* ---- stream */
  .stage {
    flex: 1;
    position: relative;
    display: flex;
    align-items: center;
    justify-content: center;
    min-width: 0;
    min-height: 0;
    overflow: hidden;
    background: #000;
    border-radius: 8px;
  }
  .app.dragging .stage { outline: 3px dashed var(--accent); outline-offset: -6px; }
  canvas, video { max-width: 100%; max-height: 100%; }
  .view {
    position: absolute;
    inset: 0;
    display: flex;
    align-items: center;
    justify-content: center;
    touch-action: none;
    user-select: none;
  }
  .view.zoomed { cursor: grab; }
  .view.hidden { display: none; }
  .draw-overlay {
    position: absolute;
    pointer-events: none;
    max-width: none;
    max-height: none;
  }
  .empty-stage {
    display: flex;
    flex-direction: column;
    align-items: center;
    gap: 12px;
    padding: 0 20px 60px;
    text-align: center;
  }
  .toolbar {
    position: absolute;
    left: 50%;
    bottom: 12px;
    transform: translateX(-50%);
    z-index: 5;
    display: flex;
    align-items: center;
    gap: 16px;
    max-width: calc(100% - 24px);
    padding: 6px 8px;
    background: rgba(14, 20, 40, 0.82);
    border: 1px solid var(--line);
    border-radius: 10px;
    backdrop-filter: blur(10px);
    box-shadow: 0 4px 20px rgba(0, 0, 0, 0.5);
    opacity: 0;
    pointer-events: none;
    transition: opacity 0.25s;
  }
  .toolbar.shown, .toolbar:hover, .toolbar:focus-within { opacity: 1; pointer-events: auto; }
  .tb-side { display: flex; align-items: center; gap: 2px; }
  .zoom-text {
    min-width: 46px;
    padding: 4px;
    background: none;
    border: 0;
    border-radius: 6px;
    color: var(--muted);
    font-size: 12px;
  }
  .zoom-text:hover:not(:disabled) { background: var(--surface-hover); }
  .pill-group { display: flex; gap: 1px; }
  .pill {
    display: inline-flex;
    align-items: center;
    gap: 8px;
    height: 34px;
    padding: 0 18px;
    border: 0;
    border-radius: 999px;
    color: #fff;
    font-weight: 600;
    white-space: nowrap;
  }
  .pill.go { background: #1a720d; }
  .pill.go:hover:not(:disabled) { background: #269c12; }
  .pill.stop { background: #990d0d; }
  .pill.stop:hover { background: #c91212; }
  .pill-group .pill.go:first-child:not(:last-child) { border-radius: 999px 0 0 999px; padding-right: 12px; }
  .pill.more { border-radius: 0 999px 999px 0; padding: 0 10px; }
  .unread {
    position: absolute;
    top: 4px;
    right: 4px;
    width: 8px;
    height: 8px;
    border-radius: 50%;
    background: var(--danger);
  }
  .own {
    position: absolute;
    right: 12px;
    top: 12px;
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
  .own-preview.mirrored { transform: scaleX(-1); }
  .own-stats {
    font-size: 11px;
    color: var(--muted);
    text-align: right;
    text-shadow: 0 0 3px #000;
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
    background: rgba(14, 20, 40, 0.82);
    border-radius: 8px;
    z-index: 3;
  }
  .swatch {
    width: 26px;
    height: 26px;
    padding: 0;
    border-radius: 50%;
    border: 2px solid rgba(255, 255, 255, 0.3);
  }
  .swatch.picked { border-color: #fff; transform: scale(1.15); }
  .drop-popup {
    position: absolute;
    z-index: 6;
    display: flex;
    flex-direction: column;
    gap: 8px;
    min-width: 240px;
    padding: 12px;
    background: rgba(14, 20, 40, 0.96);
    border: 1px solid var(--line);
    border-radius: 8px;
  }
  .drop-popup ul { gap: 4px; }

  /* ---- phones: the stream on top, the panels under it */
  @media (max-width: 720px) {
    .app { height: auto; min-height: 100dvh; }
    .body { flex-direction: column; }
    .stage { flex: none; height: 50dvh; order: -1; }
    .panel.left, .panel.right { width: auto; max-height: 70dvh; }
    .toolbar { gap: 6px; }
    .pill { padding: 0 12px; }
  }
</style>
