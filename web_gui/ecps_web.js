// browser side of the web gui: the gateway's websocket and the stream's H.264 decoding (WebCodecs) into a WebGPU
// texture the gui draws. Text messages go to C++ (ecps_on_text), video never leaves JS
addToLibrary({
  $ecps: {
    ws: null,
    decoder: null,
    codec: null,
    waitKey: true,
    work: null,
    pending: null,
    texture: null,
    view: 0,
    width: 0,
    height: 0,
    timestamp: 0,
    frames: 0,
    clipboard: '',
    sound: null,
    // filled in by ecps_clipboard_init: an object literal here is flattened to a plain object by the library's
    // loading, and only a Map made at runtime has get/set
    pictures: null,
    pictureRelease: function(picture) {
      if (picture.view) {
        WebGPU.mgrTextureView.release(picture.view)
        picture.view = 0
      }
      picture.texture?.destroy()
      picture.texture = null
      picture.width = 0
      picture.height = 0
      picture.state = 0
    },
    pictureDecode: async function(device_id, key, picture) {
      try {
        const bitmap = await createImageBitmap(picture.blob)
        // a newer picture with the same name replaced it while it was decoding
        if (ecps.pictures.get(key) !== picture) {
          bitmap.close()
          return
        }
        const device = WebGPU.mgrDevice.get(device_id)
        picture.texture = device.createTexture({
          size: [bitmap.width, bitmap.height],
          format: 'rgba8unorm',
          usage: GPUTextureUsage.TEXTURE_BINDING | GPUTextureUsage.COPY_DST | GPUTextureUsage.RENDER_ATTACHMENT
        })
        device.queue.copyExternalImageToTexture({ source: bitmap }, { texture: picture.texture }, [bitmap.width, bitmap.height])
        picture.view = WebGPU.mgrTextureView.create(picture.texture.createView())
        picture.width = bitmap.width
        picture.height = bitmap.height
        picture.state = 2
        bitmap.close()
        ecps.trimPictures()
      }
      catch {
        picture.state = 3
      }
    },
    // pictures far out of view give their textures back; about 64 MB of them are kept
    trimPictures: function() {
      const limit = 64 * 1024 * 1024
      let total = 0
      for (const picture of ecps.pictures.values()) {
        if (picture.state == 2) {
          total += picture.width * picture.height * 4
        }
      }
      if (total <= limit) {
        return
      }
      // one drawn in the last second is on screen: dropping it would decode it again at once and push out another
      // one in view, over and over. Those stay even when they are over the limit together (two 4K screenshots)
      const now = performance.now()
      const ready = [...ecps.pictures.entries()].filter(([, picture]) => picture.state == 2 && now - (picture.used ?? 0) > 1000)
      ready.sort((a, b) => a[1].used - b[1].used)
      for (const [key, picture] of ready) {
        if (total <= limit * 0.75) {
          break
        }
        total -= picture.width * picture.height * 4
        ecps.pictureRelease(picture)
        ecps.pictures.delete(key)
      }
    },
    // older browsers and plain http have no navigator.clipboard: a temporary field and the old copy command still
    // reach the system clipboard
    copyToSystem: function(text) {
      const area = document.createElement('textarea')
      area.value = text
      area.style.position = 'fixed'
      area.style.left = '-1000px'
      document.body.appendChild(area)
      area.select()
      document.execCommand('copy')
      area.remove()
    },
    send: function(message) {
      if (ecps.ws?.readyState == 1) {
        ecps.ws.send(JSON.stringify(message))
      }
    },
    findSps: function(data) {
      for (let i = 0; i + 7 < data.length; ++i) {
        if (data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1 && (data[i + 3] & 0x1f) == 7) {
          return data.subarray(i + 3)
        }
      }
      return null
    },
    supported: async function(config) {
      for (const candidate of [{ ...config, hardwareAcceleration: 'prefer-hardware' }, config]) {
        if ((await VideoDecoder.isConfigSupported(candidate).catch(() => null))?.supported) {
          return candidate
        }
      }
      return null
    },
    configure: async function(data) {
      const sps = ecps.findSps(data)
      if (!sps) {
        return
      }
      const hex = v => v.toString(16).padStart(2, '0')
      const codec = `avc1.${hex(sps[1])}${hex(sps[2])}${hex(sps[3])}`
      if (codec == ecps.codec && ecps.decoder?.state == 'configured') {
        return
      }
      const config = await ecps.supported({ codec, optimizeForLatency: true })
      if (!config) {
        console.error(`this browser can't decode ${codec}`)
        return
      }
      ecps.closeDecoder()
      ecps.decoder = new VideoDecoder({
        output: frame => {
          if (ecps.pip) {
            ecps.pipFrame(frame)
          }
          ecps.pending?.close()
          ecps.pending = frame
        },
        error: () => {
          ecps.codec = null
          ecps.waitKey = true
          ecps.send({ t: 'keyframe' })
        }
      })
      ecps.decoder.configure(config)
      ecps.codec = codec
    },
    decode: async function(bytes) {
      const keyframe = (bytes[0] & 1) != 0
      const data = bytes.subarray(1)
      if (keyframe) {
        ecps.waitKey = false
        await ecps.configure(data)
      }
      if (ecps.waitKey || ecps.decoder?.state != 'configured') {
        return
      }
      // a slow device skips to the next keyframe instead of falling behind
      if (ecps.decoder.decodeQueueSize > 8) {
        ecps.waitKey = true
        ecps.send({ t: 'keyframe' })
        return
      }
      ecps.decoder.decode(new EncodedVideoChunk({ type: keyframe ? 'key' : 'delta', timestamp: ecps.timestamp++, data }))
    },
    closeDecoder: function() {
      ecps.pending?.close()
      ecps.pending = null
      if (ecps.decoder && ecps.decoder.state != 'closed') {
        ecps.decoder.close()
      }
      ecps.decoder = null
    },

    // The mini player: the browser's picture-in-picture window, the app's mini player in a page. It shows a video
    // element, so the decoded frames also go into a track for it: a MediaStreamTrackGenerator where the browser has
    // one, else a canvas drawn with each frame and captured
    pipFrame: function(frame) {
      const pip = ecps.pip
      if (pip.writer) {
        // a frame the window hasn't taken yet is skipped, the newest one counts
        if (pip.writer.desiredSize > 0) {
          pip.writer.write(frame.clone()).catch(() => {})
        }
        return
      }
      if (pip.canvas.width != frame.displayWidth || pip.canvas.height != frame.displayHeight) {
        pip.canvas.width = frame.displayWidth
        pip.canvas.height = frame.displayHeight
      }
      pip.context.drawImage(frame, 0, 0)
    },
    pipOpen: async function() {
      if (ecps.pip || !document.pictureInPictureEnabled) {
        return
      }
      const pip = { video: document.createElement('video') }
      let track
      if (typeof MediaStreamTrackGenerator != 'undefined') {
        track = new MediaStreamTrackGenerator({ kind: 'video' })
        pip.writer = track.writable.getWriter()
      }
      else {
        pip.canvas = document.createElement('canvas')
        pip.canvas.width = Math.max(ecps.width ?? 0, 16)
        pip.canvas.height = Math.max(ecps.height ?? 0, 16)
        pip.context = pip.canvas.getContext('2d')
        track = pip.canvas.captureStream().getVideoTracks()[0]
      }
      pip.track = track
      pip.video.muted = true
      pip.video.playsInline = true
      pip.video.srcObject = new MediaStream([track])
      pip.video.addEventListener('leavepictureinpicture', () => ecps.pipClose())
      ecps.pip = pip
      try {
        await pip.video.play()
        await pip.video.requestPictureInPicture()
      }
      catch (e) {
        console.error('picture in picture:', e)
        ecps.pipClose()
      }
    },
    pipClose: function() {
      const pip = ecps.pip
      if (!pip) {
        return
      }
      ecps.pip = null
      if (document.pictureInPictureElement == pip.video) {
        document.exitPictureInPicture().catch(() => {})
      }
      pip.writer?.close().catch(() => {})
      pip.track?.stop()
      pip.video.srcObject = null
    }
  },

  // the mini player: on or off, and whether this browser has one at all
  ecps_pip_supported: () => document.pictureInPictureEnabled ? 1 : 0,
  ecps_pip_toggle__deps: ['$ecps'],
  ecps_pip_toggle: () => {
    if (ecps.pip) {
      ecps.pipClose()
    }
    else {
      ecps.pipOpen()
    }
  },
  ecps_pip_open__deps: ['$ecps'],
  ecps_pip_open: () => ecps.pip ? 1 : 0,

  // your own share small in the corner of the stream watched, as in the app: the capture bridge.js shares
  // (globalThis.ecpsOwnStream) through a hidden video element into a texture of its own
  ecps_own_update__deps: ['$ecps', '$WebGPU'],
  ecps_own_update: (device_id, size) => {
    const stream = globalThis.ecpsOwnStream
    if (!stream || !stream.getVideoTracks().some(t => t.readyState == 'live')) {
      if (ecps.ownVideo) {
        ecps.ownVideo.srcObject = null
        ecps.ownVideo = null
      }
      HEAP32[size >> 2] = 0
      HEAP32[(size >> 2) + 1] = 0
      return 0
    }
    if (!ecps.ownVideo || ecps.ownVideo.srcObject != stream) {
      ecps.ownVideo = document.createElement('video')
      ecps.ownVideo.muted = true
      ecps.ownVideo.playsInline = true
      ecps.ownVideo.srcObject = stream
      ecps.ownVideo.play().catch(() => {})
    }
    const video = ecps.ownVideo
    const w = video.videoWidth, h = video.videoHeight
    if (w && h && video.readyState >= 2) {
      const device = WebGPU.mgrDevice.get(device_id)
      if (w != ecps.ownWidth || h != ecps.ownHeight) {
        ecps.ownTexture?.destroy()
        if (ecps.ownView) {
          WebGPU.mgrTextureView.release(ecps.ownView)
        }
        ecps.ownTexture = device.createTexture({
          size: [w, h],
          format: 'rgba8unorm',
          usage: GPUTextureUsage.TEXTURE_BINDING | GPUTextureUsage.COPY_DST | GPUTextureUsage.RENDER_ATTACHMENT
        })
        ecps.ownView = WebGPU.mgrTextureView.create(ecps.ownTexture.createView())
        ecps.ownWidth = w
        ecps.ownHeight = h
      }
      // at most 30 times a second, as the app's own preview: the watched stream keeps the GPU's time
      const now = performance.now()
      if (!ecps.ownAt || now - ecps.ownAt >= 33) {
        ecps.ownAt = now
        device.queue.copyExternalImageToTexture({ source: video }, { texture: ecps.ownTexture }, [w, h])
      }
    }
    HEAP32[size >> 2] = ecps.ownWidth ?? 0
    HEAP32[(size >> 2) + 1] = ecps.ownHeight ?? 0
    return ecps.ownView ?? 0
  },

  ecps_ws_open__deps: ['$ecps', '$stringToNewUTF8', 'free', 'ecps_on_open', 'ecps_on_text', 'ecps_on_close'],
  ecps_ws_open: () => {
    ecps.ws?.close()
    const socket = new WebSocket(`${location.protocol == 'https:' ? 'wss:' : 'ws:'}//${location.host}/ws`)
    socket.binaryType = 'arraybuffer'
    ecps.ws = socket
    globalThis.ecpsSocket = socket
    socket.onopen = () => _ecps_on_open()
    socket.onmessage = e => {
      if (typeof e.data == 'string') {
        if (globalThis.ecpsBridge?.onText(JSON.parse(e.data))) {
          return
        }
        const text = stringToNewUTF8(e.data)
        _ecps_on_text(text)
        _free(text)
        return
      }
      if (globalThis.ecpsBridge?.onBinary(e.data)) {
        return
      }
      const bytes = new Uint8Array(e.data)
      // only bit 0 (keyframe) set: video. Audio, files and recordings have their own high bits
      if (bytes.length > 1 && (bytes[0] & 0xfe) == 0) {
        ecps.work = (ecps.work ?? Promise.resolve()).then(() => ecps.decode(bytes)).catch(() => {})
      }
    }
    socket.onclose = () => {
      if (ecps.ws == socket) {
        ecps.ws = null
        globalThis.ecpsBridge?.onClose()
        _ecps_on_close()
      }
    }
  },

  ecps_ws_send__deps: ['$ecps'],
  ecps_ws_send: text => {
    if (ecps.ws?.readyState == 1) {
      ecps.ws.send(UTF8ToString(text))
    }
  },

  // bridge.js: sharing, the stream's sound, files, fullscreen. Returns its answer as JSON, freed by the caller
  ecps_js__deps: ['$stringToNewUTF8'],
  ecps_js: (cmd, arg) => {
    const out = globalThis.ecpsBridge?.call(UTF8ToString(cmd), arg ? UTF8ToString(arg) : '') ?? null
    return stringToNewUTF8(JSON.stringify(out))
  },

  // the gui's clipboard: ImGui's platform functions call these instead of GLFW's clipboard stubs, which do nothing in
  // this emscripten build. A page can't read its clipboard on demand, so the text comes from the paste event, which
  // the browser sends before the next frame
  ecps_clipboard_init__deps: ['$ecps'],
  ecps_clipboard_init: () => {
    ecps.pictures = new Map()
    document.addEventListener('paste', e => {
      const text = e.clipboardData?.getData('text/plain')
      if (text != null) {
        ecps.clipboard = text
      }
    })
  },

  // C++ asks for the text when ImGui handles Ctrl+V in the same frame
  ecps_clipboard_read__deps: ['$ecps', '$stringToNewUTF8'],
  ecps_clipboard_read: () => stringToNewUTF8(ecps.clipboard),

  // C++ hands over what ImGui copied: keep it for the next paste and put it into the browser's clipboard. ImGui
  // copies one frame after Ctrl+C, so the page's copy event is too early to use and this write is what reaches
  // the system clipboard
  ecps_clipboard_write__deps: ['$ecps'],
  ecps_clipboard_write: text => {
    ecps.clipboard = UTF8ToString(text)
    if (navigator.clipboard?.writeText) {
      navigator.clipboard.writeText(ecps.clipboard).catch(() => ecps.copyToSystem(ecps.clipboard))
    }
    else {
      ecps.copyToSystem(ecps.clipboard)
    }
  },

  ecps_video_supported: () => typeof VideoDecoder != 'undefined',

  ecps_video_reset__deps: ['$ecps'],
  ecps_video_reset: () => {
    ecps.closeDecoder()
    ecps.codec = null
    ecps.waitKey = true
  },

  // the newest decoded frame into the texture; returns the texture view for the gui, 0 before the first frame
  ecps_video_update__deps: ['$ecps', '$WebGPU'],
  ecps_video_update: (device_id, size) => {
    const frame = ecps.pending
    if (frame) {
      ecps.pending = null
      const device = WebGPU.mgrDevice.get(device_id)
      const w = frame.displayWidth, h = frame.displayHeight
      if (w != ecps.width || h != ecps.height) {
        ecps.texture?.destroy()
        if (ecps.view) {
          WebGPU.mgrTextureView.release(ecps.view)
        }
        ecps.texture = device.createTexture({
          size: [w, h],
          format: 'rgba8unorm',
          usage: GPUTextureUsage.TEXTURE_BINDING | GPUTextureUsage.COPY_DST | GPUTextureUsage.RENDER_ATTACHMENT
        })
        ecps.view = WebGPU.mgrTextureView.create(ecps.texture.createView())
        ecps.width = w
        ecps.height = h
      }
      device.queue.copyExternalImageToTexture({ source: frame }, { texture: ecps.texture }, [w, h])
      frame.close()
      ecps.frames++
    }
    HEAP32[size >> 2] = ecps.width
    HEAP32[(size >> 2) + 1] = ecps.height
    return ecps.view
  },

  ecps_video_frames__deps: ['$ecps'],
  ecps_video_frames: () => ecps.frames,

  // pictures in the chat: bridge.js keeps the received (or sent) file's bytes, these decode them once and give the
  // gui a texture. state 1 is decoding, 2 ready, 3 failed; the size is 0 until it is decoded
  ecps_picture_update__deps: ['$ecps', '$WebGPU'],
  ecps_picture_update: (device_id, name, size) => {
    const key = UTF8ToString(name)
    const blob = globalThis.ecpsPictures?.get(key)
    let picture = ecps.pictures.get(key)
    if (!blob) {
      if (picture) {
        ecps.pictureRelease(picture)
        ecps.pictures.delete(key)
      }
      HEAP32[size >> 2] = 0
      HEAP32[(size >> 2) + 1] = 0
      return 0
    }
    if (!picture || picture.blob !== blob) {
      if (picture) {
        ecps.pictureRelease(picture)
      }
      picture = { blob, state: 1, view: 0, texture: null, width: 0, height: 0, used: performance.now() }
      ecps.pictures.set(key, picture)
      ecps.pictureDecode(device_id, key, picture)
    }
    picture.used = performance.now()
    HEAP32[size >> 2] = picture.width
    HEAP32[(size >> 2) + 1] = picture.height
    return picture.state == 2 ? picture.view : 0
  },

  ecps_picture_release__deps: ['$ecps'],
  ecps_picture_release: (name, size) => {
    const key = UTF8ToString(name)
    const picture = ecps.pictures.get(key)
    if (picture) {
      ecps.pictureRelease(picture)
      ecps.pictures.delete(key)
    }
    HEAP32[size >> 2] = 0
    HEAP32[(size >> 2) + 1] = 0
  },

  // notification sounds: the client's samples, at 48 kHz, interleaved stereo. One AudioContext for all of them;
  // browsers keep it asleep until the page has been clicked
  ecps_sound_play__deps: ['$ecps'],
  ecps_sound_play: (kind, ptr, frames) => {
    if (!ecps.sound) {
      ecps.sound = new AudioContext({ sampleRate: 48000 })
      const resume = () => ecps.sound?.resume().catch(() => {})
      document.addEventListener('pointerdown', resume)
      document.addEventListener('keydown', resume)
    }
    const ctx = ecps.sound
    if (ctx.state == 'suspended') {
      ctx.resume().catch(() => {})
    }
    const buffer = ctx.createBuffer(2, frames, 48000)
    const left = buffer.getChannelData(0)
    const right = buffer.getChannelData(1)
    const pcm = HEAPF32.subarray(ptr >> 2, (ptr >> 2) + frames * 2)
    for (let i = 0; i < frames; ++i) {
      left[i] = pcm[i * 2]
      right[i] = pcm[i * 2 + 1]
    }
    const source = ctx.createBufferSource()
    source.buffer = buffer
    source.connect(ctx.destination)
    source.start()
  }
})
