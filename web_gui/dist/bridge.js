// what the web gui does in the browser itself: sharing a screen or camera, the stream's sound and files. It uses the
// same modules as the web page (web/src, copied next to it by build.sh). The gui (C++) calls it through ecps_js,
// the socket is the one ecps_web.js opens (globalThis.ecpsSocket)
import { AudioPlayer, AudioSharer, FRAME_AUDIO, canPlayAudio, canShareAudio } from './audio.js'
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
  onError: text => { error = text }
})

const fileInput = document.createElement('input')
fileInput.type = 'file'
fileInput.multiple = true
fileInput.onchange = () => {
  for (const file of fileInput.files) {
    files.sendFile(file, filePeer)
  }
}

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
  sendText({ t: 'shareHere' })
  const track = stream.getAudioTracks()[0]
  if (encodesItself && track && audioShareSupported()) {
    audioSharer = new AudioSharer(track, sendBinary, onError)
    if (!await audioSharer.start()) {
      audioSharer = null
    }
  }
}

function stopSharing() {
  sharer?.stop()
  sharer = null
  audioSharer?.stop()
  audioSharer = null
  pendingStream?.getTracks().forEach(t => t.stop())
  pendingStream = null
  if (sharing) {
    sendText({ t: 'stopShare' })
  }
  sharing = false
}

function stopAudio() {
  audio?.close()
  audio = null
}

globalThis.ecpsBridge = {
  // a binary frame from the gateway that isn't video; true when it was taken
  onBinary(buffer) {
    const bits = new Uint8Array(buffer, 0, 1)[0]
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
    if (files.handle(message)) {
      return true
    }
    switch (message.t) {
      case 'ready': recorder = !!message.recorder; break
      case 'created': startSharing(); break
      case 'keyframe': sharer?.requestKeyframe(); break
      case 'kicked': stopSharing(); stopAudio(); break
    }
    return false
  },
  onClose() {
    files.reset()
    stopSharing()
    stopAudio()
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
      case 'leave': files.reset(); stopSharing(); stopAudio(); break
      case 'sendFile': filePeer = a; fileInput.value = ''; fileInput.click(); break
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
