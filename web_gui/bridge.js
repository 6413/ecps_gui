// what the web gui does in the browser itself: sharing a screen or camera, the stream's sound and files. It uses the
// same modules as the web page (web/src, copied next to it by build.sh). The gui (C++) calls it through ecps_js,
// the socket is the one ecps_web.js opens (globalThis.ecpsSocket)
import { AudioPlayer, AudioSharer, FRAME_AUDIO, FRAME_VOICE, VoiceMixer, canPlayAudio, canShareAudio, canVoice } from './audio.js'
import { Sharer, RecordingSharer, canShare, canShareCamera, canRecordScreen, canRecordCamera, canRecordAudio } from './media.js'
import { Transfers, FRAME_FILE } from './transfers.js'

const encodesItself = typeof VideoEncoder != 'undefined'
let recorder = false
let pendingStream = null
let sharer = null
let audioSharer = null
let sharing = false
let sharingCamera = false
let audio = null
let muted = localStorage.getItem('ecps.audioMuted') == 'true'
let shareAudio = localStorage.getItem('ecps.shareAudio') != 'false'
let error = ''
let transfers = []
let filePeer = 0
let sessionId = 0
let joinedChannel = 0
let chatReady = false
let channelUsers = []
let voiceMixer = null
let voiceSharer = null
let voiceStream = null
let voiceJoined = false
let voiceMuted = localStorage.getItem('ecps.voiceMuted') == 'true'
let voiceDeafened = localStorage.getItem('ecps.voiceDeafened') == 'true'
let voiceVolume = Number(localStorage.getItem('ecps.voiceVolume') ?? 1)
let voiceMembers = []
let voiceMutedMembers = []
let voiceError = ''
// the screen or camera being shared, kept through a dropped connection
let sharedStream = null
// what was going on when the connection dropped: the share and the voice chat go on once the gui is back in a
// channel, as the app does after a server update. A while later the capture is let go
let resume = null
let resumeTimer = null
const RESUME_MS = 120000
const pictures = new Map()
const pictureLines = []
const pendingPictures = []
const PICTURE_MAX = 32 * 1024 * 1024

function rememberPicture(name, blob) {
  pictures.set(name, blob)
  // the chat history is longer than this; the oldest pictures leave so a long session does not grow without end
  while (pictures.size > 32) {
    pictures.delete(pictures.keys().next().value)
  }
}

function sendText(message) {
  const ws = globalThis.ecpsSocket
  if (ws?.readyState == 1) {
    ws.send(JSON.stringify(message))
  }
}
function sendBinary(data) {
  const ws = globalThis.ecpsSocket
  if (ws?.readyState == 1) {
    ws.send(data)
  }
}

const files = new Transfers({
  sendControl: sendText,
  sendBinary,
  onChange: list => { transfers = list },
  onError: text => { error = text },
  onOffer: offer => { maybeTakePicture(offer) },
  onMemory: (name, blob) => { rememberPicture(name, blob) }
})

function isPictureName(name) {
  const extension = (name.match(/\.[^.]+$/) ?? [''])[0].toLowerCase()
  return ['.png', '.jpg', '.jpeg', '.gif', '.bmp', '.webp'].includes(extension)
}

// the same label the client writes into the chat line
function sizeLabel(bytes) {
  const units = ['B', 'KB', 'MB', 'GB']
  let value = bytes
  let unit = 0
  while (value >= 1024 && unit < units.length - 1) {
    value /= 1024
    ++unit
  }
  return `${unit == 0 ? value.toFixed(0) : value.toFixed(1)} ${units[unit]}`
}

// a "[file] name (size)" line from the sender says the offer is theirs to take without asking
function noteChat(message) {
  if (typeof message.text != 'string' || !message.text.startsWith('[file] ')) {
    return
  }
  const rest = message.text.slice(7)
  const open = rest.indexOf(' (')
  if (open <= 0) {
    return
  }
  pictureLines.push({ from: message.from, name: rest.slice(0, open), at: Date.now() })
  if (pictureLines.length > 200) {
    pictureLines.shift()
  }
  takeAnnouncedPictures()
}

function maybeTakePicture(offer) {
  if (offer.outgoing || !isPictureName(offer.name) || offer.size > PICTURE_MAX) {
    return
  }
  const now = Date.now()
  const announced = pictureLines.some(line => line.from == offer.peer && line.name == offer.name && now - line.at < 120000)
  if (announced) {
    files.acceptMemory(offer.handle)
  }
  else {
    // the offer can arrive before its chat line; keep it and take it when the line shows up
    pendingPictures.push({ offer, at: now })
  }
}

function takeAnnouncedPictures() {
  const now = Date.now()
  for (let i = pendingPictures.length - 1; i >= 0; --i) {
    const pending = pendingPictures[i]
    const announced = pictureLines.some(line => line.from == pending.offer.peer && line.name == pending.offer.name &&
      now - line.at < 120000)
    if (announced) {
      files.acceptMemory(pending.offer.handle)
      pendingPictures.splice(i, 1)
    }
    else if (now - pending.at > 120000) {
      pendingPictures.splice(i, 1)
    }
  }
}

// Pictures are found by name in the chat, and a browser calls every pasted one image.png: such a name, or one already
// in the chat, becomes image-<unix seconds>.png like the desktop client's pastes, so one picture doesn't show for all
let lastPictureStamp = 0
function uniquePictureFile(file) {
  const generic = /^image\.(png|jpe?g|gif|bmp|webp)$/i.test(file.name)
  if (!generic && !pictures.has(file.name)) {
    return file
  }
  const extension = (file.name.match(/\.[^.]+$/) ?? ['.png'])[0].toLowerCase()
  // two in the same second still get different names
  lastPictureStamp = Math.max(Math.floor(Date.now() / 1000), lastPictureStamp + 1)
  return new File([file], `image-${lastPictureStamp}${extension}`, { type: file.type })
}

// the chat line first, then the offers: the other side takes them because the line is there
function sendPictures(list) {
  list = [...list].filter(file => file && file.size > 0)
  if (!list.length) {
    return
  }
  if (!joinedChannel) {
    error = 'Join a channel before sending a picture'
    return
  }
  if (!chatReady) {
    error = 'Wait for the chat to be ready before sending a picture'
    return
  }
  const peers = channelUsers.filter(user => user.sessionId != sessionId)
  if (!peers.length) {
    error = 'Nobody else is in the channel to send it to'
    return
  }
  for (let file of list) {
    file = uniquePictureFile(file)
    sendText({ t: 'chat', text: `[file] ${file.name} (${sizeLabel(file.size)})` })
    rememberPicture(file.name, file)
    for (const peer of peers) {
      files.sendFile(file, peer.sessionId)
    }
  }
}

const pictureInput = document.createElement('input')
pictureInput.type = 'file'
pictureInput.accept = 'image/*'
pictureInput.multiple = true
pictureInput.onchange = () => {
  sendPictures(pictureInput.files)
  pictureInput.value = ''
}
pictureInput.style.display = 'none'
document.body.appendChild(pictureInput)

// any kind of file for everyone here: the same chat line and offers as a picture (it shows in the chat only when it
// is one)
const everyoneInput = document.createElement('input')
everyoneInput.type = 'file'
everyoneInput.multiple = true
everyoneInput.onchange = () => {
  sendPictures(everyoneInput.files)
  everyoneInput.value = ''
}
everyoneInput.style.display = 'none'
document.body.appendChild(everyoneInput)
globalThis.ecpsPictures = pictures

async function pictureBlobPng(blob) {
  if (blob.type == 'image/png') {
    return blob
  }
  const bitmap = await createImageBitmap(blob)
  const canvas = document.createElement('canvas')
  canvas.width = bitmap.width
  canvas.height = bitmap.height
  canvas.getContext('2d').drawImage(bitmap, 0, 0)
  bitmap.close()
  return await new Promise(resolve => canvas.toBlob(resolve, 'image/png'))
}

async function copyPicture(name) {
  const blob = pictures.get(name)
  if (!blob || !navigator.clipboard?.write || typeof ClipboardItem == 'undefined') {
    error = 'This browser cannot put a picture on the clipboard'
    return
  }
  try {
    await navigator.clipboard.write([new ClipboardItem({ 'image/png': await pictureBlobPng(blob) })])
  }
  catch {
    error = 'Could not copy the picture to the clipboard'
  }
}

function pictureUrl(name) {
  const blob = pictures.get(name)
  return blob ? URL.createObjectURL(blob) : null
}

function savePicture(name) {
  const url = pictureUrl(name)
  if (!url) {
    return
  }
  const link = document.createElement('a')
  link.href = url
  link.download = name
  document.body.append(link)
  link.click()
  link.remove()
  setTimeout(() => URL.revokeObjectURL(url), 60000)
}

function openPicture(name) {
  const url = pictureUrl(name)
  if (!url) {
    return
  }
  window.open(url, '_blank', 'noopener')
  setTimeout(() => URL.revokeObjectURL(url), 60000)
}

document.addEventListener('dragover', e => {
  if ([...(e.dataTransfer?.types ?? [])].includes('Files')) {
    e.preventDefault()
  }
})
document.addEventListener('drop', e => {
  const list = e.dataTransfer?.files
  if (list?.length) {
    e.preventDefault()
    sendPictures(list)
  }
})
// an image on the clipboard joins the chat as a file; text still goes to the input above
document.addEventListener('paste', e => {
  const list = [...(e.clipboardData?.files ?? [])].filter(file => file.type.startsWith('image/') || isPictureName(file.name))
  if (list.length) {
    e.preventDefault()
    sendPictures(list)
  }
})

const fileInput = document.createElement('input')
fileInput.type = 'file'
fileInput.multiple = true
fileInput.onchange = () => {
  for (const file of fileInput.files) {
    files.sendFile(file, filePeer)
  }
}
fileInput.style.display = 'none'
document.body.appendChild(fileInput)

const audioShareSupported = () => encodesItself ? canShareAudio() : recorder && canRecordAudio()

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
  const withAudio = shareAudio && audioShareSupported()
  try {
    return await navigator.mediaDevices.getUserMedia({
      video: { width: { ideal: 1920 }, height: { ideal: 1080 }, frameRate: { ideal: 30 } },
      audio: withAudio
    })
  }
  catch (e) {
    if (e?.name != 'OverconstrainedError' && e?.name != 'TypeError') {
      throw e
    }
    return await navigator.mediaDevices.getUserMedia({ video: true, audio: withAudio })
  }
}

// in a channel: shares into it. Else the gateway makes a channel for it first ('created')
async function share(camera, inChannel) {
  error = ''
  try {
    pendingStream = camera ? await openCamera() : await navigator.mediaDevices.getDisplayMedia({
      video: { frameRate: 60 },
      audio: shareAudio && audioShareSupported(),
      systemAudio: 'include'
    })
  }
  catch (e) {
    error = mediaError(e, camera)
    return
  }
  sharingCamera = camera
  if (inChannel) {
    startSharing()
  }
  else {
    sendText({ t: 'share' })
  }
}

async function startSharing() {
  const stream = pendingStream
  pendingStream = null
  if (!stream) {
    return
  }
  const onError = text => { error = text }
  sharer = encodesItself
    ? new Sharer(stream, sendBinary, stopSharing, onError)
    : new RecordingSharer(stream, sendBinary, sendText, shareAudio && audioShareSupported(), stopSharing, onError)
  if (!await sharer.start()) {
    stopSharing()
    return
  }
  sharing = true
  sharedStream = stream
  // the gui shows it small in the corner of the stream watched (ecps_own_update)
  globalThis.ecpsOwnStream = stream
  sendText({ t: 'shareHere' })
  const track = stream.getAudioTracks()[0]
  if (encodesItself && track && audioShareSupported()) {
    audioSharer = new AudioSharer(track, sendBinary, onError)
    if (!await audioSharer.start()) {
      audioSharer = null
    }
  }
}

// keepStream: the connection dropped, the capture stays for the share to go on after the reconnect
function stopSharing(keepStream = false) {
  sharer?.stop(keepStream)
  sharer = null
  globalThis.ecpsOwnStream = null
  audioSharer?.stop()
  audioSharer = null
  if (!keepStream) {
    pendingStream?.getTracks().forEach(t => t.stop())
    pendingStream = null
    sharedStream = null
  }
  if (sharing) {
    sendText({ t: 'stopShare' })
  }
  sharing = false
}

function dropResume() {
  clearTimeout(resumeTimer)
  resumeTimer = null
  if (resume?.stream && resume.stream != pendingStream && resume.stream != sharedStream) {
    resume.stream.getTracks().forEach(t => t.stop())
  }
  resume = null
}

// back in a channel after a dropped connection: the share and the voice chat as they were
function resumeAfterReconnect(created) {
  const r = resume
  if (!r) {
    return
  }
  clearTimeout(resumeTimer)
  resumeTimer = null
  resume = null
  if (r.stream && r.stream.getVideoTracks().some(t => t.readyState == 'live')) {
    pendingStream = r.stream
    sharingCamera = r.camera
    // a new channel of its own starts sharing on 'created' anyway
    if (!created) {
      startSharing()
    }
  }
  if (r.voice && canVoice()) {
    joinVoice(r.voice.muted)
  }
}

function stopAudio() {
  audio?.close()
  audio = null
}

function userName(session) {
  return channelUsers.find(u => u.sessionId == session)?.name ?? ('user ' + session)
}

function userVolume(name) {
  const value = Number(localStorage.getItem('ecps.voiceUser.' + name))
  return Number.isFinite(value) ? Math.min(Math.max(value, 0), 1) : 1
}

function applyVoiceVolumes() {
  for (const session of voiceMembers) {
    voiceMixer?.setVolume(session, userVolume(userName(session)))
  }
}

function microphoneError(e) {
  switch (e?.name) {
    case 'NotAllowedError':
    case 'SecurityError':
      return "The microphone was not allowed. Allow it for this site in the browser's settings and try again."
    case 'NotFoundError':
      return 'No microphone was found.'
    case 'NotReadableError':
      return 'The microphone is in use by another app.'
    case 'AbortError':
      return ''
    default:
      return `Could not open the microphone: ${e?.message ?? e}`
  }
}

// called from the Join click: the browser starts the AudioContext only after one
async function joinVoice(muted) {
  voiceError = ''
  if (voiceJoined) {
    return
  }
  try {
    voiceStream = await navigator.mediaDevices.getUserMedia({
      audio: { echoCancellation: true, noiseSuppression: true, autoGainControl: true }
    })
  }
  catch (e) {
    if (e?.name != 'OverconstrainedError' && e?.name != 'TypeError') {
      voiceError = microphoneError(e)
      return
    }
    try {
      voiceStream = await navigator.mediaDevices.getUserMedia({ audio: true })
    }
    catch (e2) {
      voiceError = microphoneError(e2)
      return
    }
  }
  if (!voiceMixer) {
    voiceMixer = new VoiceMixer(voiceVolume, voiceDeafened)
  }
  else {
    voiceMixer.setMaster(voiceVolume, voiceDeafened)
    voiceMixer.ctx.resume().catch(() => {})
  }
  const track = voiceStream.getAudioTracks()[0]
  voiceSharer = new AudioSharer(track, sendBinary, text => { voiceError = text }, FRAME_VOICE)
  voiceMuted = muted
  localStorage.setItem('ecps.voiceMuted', muted)
  voiceSharer.muted = muted
  if (!await voiceSharer.start()) {
    stopVoice(false)
    return
  }
  voiceJoined = true
  sendText({ t: 'voiceJoin', joined: true, muted })
  applyVoiceVolumes()
}

function stopVoice(tell) {
  if (tell && voiceJoined) {
    sendText({ t: 'voiceJoin', joined: false })
  }
  voiceJoined = false
  voiceSharer?.stop()
  voiceSharer = null
  voiceStream?.getTracks().forEach(t => t.stop())
  voiceStream = null
  voiceMixer?.close()
  voiceMixer = null
  voiceMembers = []
  voiceMutedMembers = []
}

function setVoiceMuted(muted) {
  voiceMuted = muted
  localStorage.setItem('ecps.voiceMuted', muted)
  if (voiceSharer) {
    voiceSharer.muted = muted
  }
  if (voiceJoined) {
    sendText({ t: 'voiceJoin', joined: true, muted })
  }
}

function setVoiceDeafened(deafened) {
  voiceDeafened = deafened
  localStorage.setItem('ecps.voiceDeafened', deafened)
  voiceMixer?.setMaster(voiceVolume, deafened)
}

function setVoiceVolume(volume) {
  voiceVolume = Math.min(Math.max(Number(volume), 0), 1)
  localStorage.setItem('ecps.voiceVolume', voiceVolume)
  voiceMixer?.setMaster(voiceVolume, voiceDeafened)
}

globalThis.ecpsBridge = {
  // a binary frame from the gateway that isn't video; true when it was taken
  onBinary(buffer) {
    const bits = new Uint8Array(buffer, 0, 1)[0]
    if (bits & FRAME_VOICE) {
      if (buffer.byteLength > 5 && voiceMixer) {
        // the session that spoke, then the audio header and Opus
        voiceMixer.push(new DataView(buffer).getUint32(1, true), new Uint8Array(buffer, 5))
      }
      return true
    }
    if (bits & FRAME_AUDIO) {
      audio?.push(buffer)
      return true
    }
    if (bits & FRAME_FILE) {
      files.onBinary(buffer)
      return true
    }
    return false
  },
  // a control message; true when it was about files and the gui doesn't need it
  onText(message) {
    if (message.t == 'chat') {
      noteChat(message)
    }
    if (files.handle(message)) {
      return true
    }
    switch (message.t) {
      case 'ready':
        recorder = !!message.recorder
        sessionId = message.sessionId
        break
      case 'created':
        joinedChannel = message.channel
        resumeAfterReconnect(true)
        startSharing()
        break
      case 'joined':
        if (voiceJoined && joinedChannel != message.channel) {
          stopVoice(false)
        }
        joinedChannel = message.channel
        chatReady = false
        voiceMembers = []
        voiceMutedMembers = []
        pictureLines.length = 0
        pendingPictures.length = 0
        resumeAfterReconnect(false)
        break
      case 'chatReady': chatReady = true; break
      case 'users':
        if (message.channel == joinedChannel) {
          channelUsers = message.users ?? []
          applyVoiceVolumes()
        }
        break
      case 'voiceMembers':
        if (message.channel == joinedChannel) {
          voiceMembers = message.members ?? []
          applyVoiceVolumes()
        }
        break
      case 'voiceMuted':
        if (message.channel == joinedChannel) {
          voiceMutedMembers = message.muted ?? []
        }
        break
      case 'keyframe': sharer?.requestKeyframe(); break
      case 'kicked':
        joinedChannel = 0
        chatReady = false
        stopSharing()
        stopAudio()
        stopVoice(false)
        break
    }
    return false
  },
  onClose() {
    files.reset()
    // a share or a voice chat that was on goes on after the reconnect (a deliberate leave stopped them already)
    const keep = sharing && sharedStream?.getVideoTracks().some(t => t.readyState == 'live')
    dropResume()
    if (keep || voiceJoined) {
      resume = { stream: keep ? sharedStream : null, camera: sharingCamera, voice: voiceJoined ? { muted: voiceMuted } : null }
      resumeTimer = setTimeout(dropResume, RESUME_MS)
    }
    stopSharing(keep)
    stopAudio()
    stopVoice(false)
    joinedChannel = 0
    chatReady = false
    pictures.clear()
    pictureLines.length = 0
    pendingPictures.length = 0
  },
  call(cmd, arg) {
    const a = arg ? JSON.parse(arg) : null
    switch (cmd) {
      case 'state': {
        const out = {
          sharing, camera: sharingCamera, muted, shareAudio, error,
          canShare: canShare() || (!encodesItself && recorder && canRecordScreen()),
          canCamera: canShareCamera() || (!encodesItself && recorder && canRecordCamera()),
          canShareAudio: audioShareSupported(),
          canAudio: canPlayAudio(),
          fullscreen: !!document.fullscreenElement,
          joined: !!joinedChannel,
          voice: {
            supported: canVoice(),
            joined: voiceJoined,
            muted: voiceMuted,
            deafened: voiceDeafened,
            volume: voiceVolume,
            members: voiceMembers,
            mutedMembers: voiceMutedMembers,
            levels: voiceMixer?.levels() ?? {},
            error: voiceError
          },
          transfers: transfers.map(t => ({ handle: t.handle, outgoing: t.outgoing, peer: t.peer, name: t.name, size: t.size,
            transferred: t.transferred, state: t.state, status: t.status ?? '' }))
        }
        error = ''
        return out
      }
      case 'share': share(!!a.camera, !!a.inChannel); break
      case 'stopShare': stopSharing(); break
      case 'shareAudio': shareAudio = !!a; localStorage.setItem('ecps.shareAudio', shareAudio); break
      case 'watch': stopAudio(); if (a && canPlayAudio()) { audio = new AudioPlayer(1, muted) } break
      case 'mute': muted = !!a; localStorage.setItem('ecps.audioMuted', muted); audio?.setVolume(1, muted); break
      case 'voiceJoin': joinVoice(a?.muted ?? true); break
      case 'voiceLeave': stopVoice(true); break
      case 'voiceMute': setVoiceMuted(!!a); break
      case 'voiceDeafen': setVoiceDeafened(!!a); break
      case 'voiceVolume': setVoiceVolume(a); break
      case 'voiceUserVolume': {
        localStorage.setItem('ecps.voiceUser.' + a.name, a.volume)
        voiceMixer?.setVolume(a.session, a.volume)
        break
      }
      case 'leave': files.reset(); dropResume(); stopSharing(); stopAudio(); stopVoice(true); joinedChannel = 0; chatReady = false; pictures.clear(); pictureLines.length = 0; pendingPictures.length = 0; break
      case 'sendFile': filePeer = a; fileInput.value = ''; fileInput.click(); break
      case 'sendPicture': pictureInput.value = ''; pictureInput.click(); break
      // the chat's /send and /file: any files, to everyone in the channel, as the app's command does
      case 'sendToEveryone': everyoneInput.value = ''; everyoneInput.click(); break
      case 'language': return navigator.language || 'en'
      case 'copyPicture': copyPicture(a); break
      case 'savePicture': savePicture(a); break
      case 'openPicture': openPicture(a); break
      case 'accept': files.accept(a); break
      case 'decline': files.decline(a); break
      case 'cancel': files.cancel(a); break
      case 'clearFiles': files.clearFinished(); break
      case 'fullscreen':
        if (document.fullscreenElement) {
          document.exitFullscreen()
        }
        else {
          document.documentElement.requestFullscreen?.().catch(() => {})
        }
        break
      case 'openLink': window.open(a, '_blank', 'noopener'); break
      case 'load': return localStorage.getItem('ecps.' + a) ?? ''
      case 'save': localStorage.setItem('ecps.' + a[0], a[1]); break
    }
    return null
  }
}
