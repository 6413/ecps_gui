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
    }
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
  ecps_video_frames: () => ecps.frames
})
