// The backend's methods that are not message handlers, the frame decode, the adaptive rates
#include "gui_std.h" // precompiled, first
#include "app_state.h"
#include "ecps_threads.h"


void ecps_backend_t::update_host_mouse_coordinate(Protocol_ChannelID_t channel_id, const fan::vec2ui& pos) {
  auto* rt = render_thread_ptr.load(std::memory_order_acquire);
  if (!rt) return;

  for (auto& channel : channel_info) {
    if (channel.channel_id.i == channel_id.i && channel.is_viewing) {
      rt->host_mouse_pos = pos;
      break;
    }
  }
}

// ---- the page a phone on the same network sends pictures from ------------------------------------------------
static const char* web_upload_page() {
  return R"PAGE(<!doctype html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Send a picture to ECPS</title>
<style>
  :root { color-scheme: dark; }
  body { margin: 0; font: 16px/1.45 system-ui, sans-serif; background: #140a08; color: #f2e8e4; }
  main { max-width: 520px; margin: 0 auto; padding: 24px 18px 48px; }
  h1 { font-size: 1.45rem; margin: 8px 0 4px; }
  p { color: #c9b6ae; margin: 8px 0; }
  .card { background: #201310; border: 1px solid #4a2c24; border-radius: 14px; padding: 16px; margin-top: 18px; }
  input[type=file] { position: absolute; width: 1px; height: 1px; opacity: 0; }
  label.pick { display: block; text-align: center; padding: 44px 12px; border: 2px dashed #7a4a3c; border-radius: 12px; color: #e8d4cc; font-weight: 600; cursor: pointer; }
  img { display: none; width: 100%; height: auto; border-radius: 10px; margin-top: 14px; }
  img.shown { display: block; }
  button { width: 100%; margin-top: 14px; padding: 13px; font: inherit; font-weight: 700; color: #1c0f0b; background: #ff8a5a; border: 0; border-radius: 10px; }
  button:disabled { opacity: .45; }
  #status { min-height: 1.4em; margin-top: 12px; color: #ffb795; font-weight: 600; }
  small { color: #9c8278; display: block; margin-top: 16px; }
</style></head>
<body><main>
  <h1>Send a picture</h1>
  <p>It goes to the channel open in ECPS on the computer.</p>
  <div class="card">
    <input id="file" type="file" accept="image/*" capture="environment">
    <label class="pick" for="file">Take a photo or choose one</label>
    <img id="preview" alt="">
    <button id="send" disabled>Send to the channel</button>
    <div id="status"></div>
  </div>
  <small>Both devices must be on the same Wi-Fi. The link works only while Phone upload is on.</small>
</main>
<script>
const input = document.getElementById('file');
const send = document.getElementById('send');
const status = document.getElementById('status');
const preview = document.getElementById('preview');
let chosen = null;
input.addEventListener('change', () => {
  chosen = input.files[0] || null;
  send.disabled = !chosen;
  status.textContent = '';
  if (chosen) {
    preview.src = URL.createObjectURL(chosen);
    preview.classList.add('shown');
  }
  else {
    preview.removeAttribute('src');
    preview.classList.remove('shown');
  }
});
send.addEventListener('click', async () => {
  if (!chosen) return;
  send.disabled = true;
  status.textContent = 'Sending...';
  try {
    const response = await fetch(location.pathname.replace(/\/$/, '') + '/upload', {
      method: 'POST',
      headers: { 'Content-Type': 'application/octet-stream', 'X-File-Name': encodeURIComponent(chosen.name || 'picture') },
      body: chosen
    });
    if (!response.ok) {
      throw new Error(await response.text());
    }
    status.textContent = 'Sent. Take another?';
    input.value = '';
    chosen = null;
    preview.removeAttribute('src');
    preview.classList.remove('shown');
  }
  catch (e) {
    status.textContent = 'Failed: ' + e.message;
    send.disabled = false;
  }
});
</script></body></html>)PAGE";
}

void ecps_backend_t::start_web_upload(std::uint16_t port, const std::string& token) {
  web_upload_token = token;
  web_upload_enabled.store(true);
  if (web_upload_task.valid()) {
    return;
  }
  web_upload_server = {};
  std::string base = "/" + token;
  web_upload_server.get(base, [](const fan::network::http::request_t&, fan::network::http::response_t& res) -> fan::event::task_t {
    res.header("Cache-Control", "no-store");
    res.html(web_upload_page());
    co_return;
  });
  web_upload_server.post(base + "/upload", [this](const fan::network::http::request_t& req, fan::network::http::response_t& res) -> fan::event::task_t {
    if (!web_upload_enabled.load()) {
      res.status(403).text("Phone upload is off");
      co_return;
    }
    if (req.body.size() < 16 || req.body.size() > 25 * 1024 * 1024) {
      res.status(413).text("Picture is too large (25 MB at most)");
      co_return;
    }
    const auto* data = (const std::uint8_t*)req.body.data();
    const std::size_t size = req.body.size();
    const char* extension = nullptr;
    if (size >= 8 && data[0] == 0x89 && data[1] == 'P' && data[2] == 'N' && data[3] == 'G') {
      extension = "png";
    }
    else if (size >= 3 && data[0] == 0xFF && data[1] == 0xD8 && data[2] == 0xFF) {
      extension = "jpg";
    }
    else if (size >= 6 && data[0] == 'G' && data[1] == 'I' && data[2] == 'F' && data[3] == '8') {
      extension = "gif";
    }
    else if (size >= 12 && data[0] == 'R' && data[1] == 'I' && data[2] == 'F' && data[3] == 'F' &&
      data[8] == 'W' && data[9] == 'E' && data[10] == 'B' && data[11] == 'P') {
      extension = "webp";
    }
    else if (size >= 2 && data[0] == 'B' && data[1] == 'M') {
      extension = "bmp";
    }
    if (!extension) {
      res.status(415).text("That is not an image");
      co_return;
    }
    std::uint16_t channel = web_upload_channel.load();
    if (channel == (std::uint16_t)-1) {
      res.status(409).text("Join a channel in ECPS on the computer first");
      co_return;
    }
    Protocol_ChannelID_t channel_id;
    channel_id.i = channel;
    if (!is_channel_joined(channel_id)) {
      res.status(409).text("The channel was left; join one in ECPS first");
      co_return;
    }
    std::error_code ec;
    auto folder = std::filesystem::temp_directory_path(ec) / "ecps" / "phone_uploads";
    std::filesystem::create_directories(folder, ec);
    if (ec) {
      res.internal_error("Could not save the picture");
      co_return;
    }
    auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::system_clock::now().time_since_epoch()).count();
    std::string name = "phone-" + std::to_string(now) + "." + extension;
    auto path = folder / name;
    {
      std::ofstream out(path, std::ios::binary);
      out.write((const char*)data, (std::streamsize)size);
      if (!out) {
        res.internal_error("Could not save the picture");
        co_return;
      }
    }
    {
      std::lock_guard<std::mutex> lock(web_upload_mutex);
      web_upload_files.emplace_back(channel, path.string());
    }
    res.header("Cache-Control", "no-store");
    res.text("sent");
    co_return;
  });
  try {
    web_upload_task = web_upload_server.listen(fan::network::listen_address_t{ "0.0.0.0", port });
  }
  catch (...) {
    web_upload_enabled.store(false);
  }
}

void ecps_backend_t::stop_web_upload() {
  web_upload_enabled.store(false);
}

std::vector<std::pair<std::uint16_t, std::string>> ecps_backend_t::take_web_uploads() {
  std::lock_guard<std::mutex> lock(web_upload_mutex);
  auto files = std::move(web_upload_files);
  web_upload_files.clear();
  return files;
}

void ecps_backend_t::share_t::CalculateNetworkFlowBucket() {
  uintptr_t MaxBufferSize = (sizeof(ScreenShare_StreamHeader_Head_t) + 0x400) * 8;

  m_NetworkFlow.BucketSize = dynamic_config_t::get_adaptive_bucket_size();
  m_NetworkFlow.Bucket = m_NetworkFlow.BucketSize;

#if ecps_debug_prints >= 1
  uint32_t fps = dynamic_config_t::get_target_framerate();
  ecps_print_throttled("Adaptive bucket: {}fps -> {} bits ({} MB)",
    fps, m_NetworkFlow.BucketSize, m_NetworkFlow.BucketSize / 8 / 1024 / 1024);
#endif
}

void ecps_backend_t::view_t::RequestKeyframe(const char* why, bool hold) {
  // whatever broke the picture, the frames after it refer to what is missing: hold them back until the keyframe
  if (hold && !ecps_backend.view_need_keyframe.exchange(true, std::memory_order_relaxed)) {
    ecps_flick("holding frames back until a keyframe: {}", why);
  }
  // keyframes are big, asking for one per lost frame makes the congestion worse
  static auto last_request = std::chrono::steady_clock::time_point{};
  auto now = std::chrono::steady_clock::now();
  if (now - last_request < std::chrono::milliseconds(250)) {
    return;
  }
  last_request = now;
  ecps_flick("keyframe asked for: {}", why);

  if (auto* rt = get_render_thread()) {
    rt->ecps_gui.request_idr_reset();
  }
}

static bool is_displayable(const fan::graphics::screen_decode_t::decode_data_t& frame) {
  using image_format_e = fan::graphics::image_format_e;
  // still on the GPU (zero copy): no planes here, only its size to check
  if (frame.gpu_slot >= 0) {
    return frame.image_size.x > 0 && frame.image_size.x <= 7680 && frame.image_size.y > 0 && frame.image_size.y <= 4320;
  }
  size_t planes = frame.pixel_format == image_format_e::yuv420p ? 3 : frame.pixel_format == image_format_e::nv12 ? 2 : 1;
  for (size_t i = 0; i < planes; ++i) {
    if (frame.data[i].empty()) {
      return false;
    }
  }
  return frame.image_size.x > 0 && frame.image_size.x <= 7680 &&
    frame.image_size.y > 0 && frame.image_size.y <= 4320 &&
    frame.stride[0].x >= frame.image_size.x;
}

void decode_frame(render_thread_t* rt, std::vector<uint8_t>& frame_data) {
  // the viewer waited for a keyframe that never came: the decoder may be stuck (AV1 hardware decoders can be)
  if (ecps_backend.view_decoder_reopen.exchange(false)) {
    ecps_flick("decoder opened again (no keyframe came for 3 s)");
    std::lock_guard<std::mutex> lock(rt->screen_decoder.mutex);
    rt->screen_decoder.update_flags |= codec_update_e::codec;
  }
  // frames in a row that gave no picture. A decoder fed frames whose reference is missing can keep going without
  // an error and without a picture: after a few, a keyframe is asked for, the picture comes back from it
  static int without_picture = 0;
  // rounds of 5 frames with no picture since the last picture
  static int no_picture_rounds = 0;
  auto decoded = ecps_expected_sync([&]() -> bool {
    auto frame = rt->screen_decoder.decode(frame_data.data(), frame_data.size(), rt->network_frame);
    // the stream changed codec: only the new codec's keyframe can start it
    if (std::exchange(rt->screen_decoder.decoder_.codec_switched_, false)) {
      fan::print("video: asking for a keyframe in the new codec");
      ecps_backend.view.RequestKeyframe("the stream changed codec");
    }
    if (frame.type == 1 && is_displayable(frame)) {
      without_picture = 0;
      no_picture_rounds = 0;
      rt->latest_frame.publish(frame, decode_queue.popped_came);
      display_phase.on_published(precise_now_ns(), decode_queue.popped_due);
      frame_trace.mark(frame_trace_t::published, precise_now_ns());
      rt->screen_decoder.recycle(frame);
      ecps_backend.view_frames_decoded.fetch_add(1, std::memory_order_relaxed);
      return true;
    }
    // with more waiting several are on their way in a browser, and their pictures come together: none for each is no sign
    // of a broken stream then, only none for half a second of them
    if (++without_picture >= (rt->screen_decoder.more_waiting.load(std::memory_order_relaxed) ? 30 : 5)) {
      without_picture = 0;
      // Frames reach the decoder after a keyframe request only from the keyframe on (they are held back until
      // one comes): 5 more with no picture after that and the decoder itself is stuck. It only asked for keyframes
      // again and again, the picture froze until the share was restarted (that opened the decoder again). Now it is
      // opened again here, and the keyframe asked for starts it
      if (++no_picture_rounds >= 2) {
        no_picture_rounds = 0;
        fan::print("video: no picture even from a keyframe, opening the decoder again");
        ecps_backend.view_decoder_reopen.store(true, std::memory_order_relaxed);
      }
      // said once every 5 s at most, a stream that stays broken would fill the log
      static auto told_at = std::chrono::steady_clock::time_point {};
      if (std::chrono::steady_clock::now() - told_at > std::chrono::seconds(5)) {
        told_at = std::chrono::steady_clock::now();
        fan::print("video: 5 frames gave no picture, asking for a keyframe");
      }
      ecps_backend.view.RequestKeyframe("5 frames in a row gave no picture");
    }
    return false;
  });
  if (decoded && *decoded) {
    return;
  }
  if (!decoded) {
  #if ecps_debug_prints >= 1
    ecps_print_throttled("NETWORK: Decode exception: {}", decoded.error());
  #endif
  }
  ecps_backend.view_decode_failed.fetch_add(1, std::memory_order_relaxed);
  ecps_backend.view.m_stats.Frame_Drop++;
  ecps_flick("a frame failed to decode ({} bytes)", frame_data.size());
}

// a CPU frame of the preview made about as small as the corner shows it, as NV12 (what the picture's shader is set
// to). The whole 1080p frame went up from the window's thread before, its colour planes put together there too, up to
// 60 times a second for a picture a quarter of the size: the window drew only ~40 times a second and the watched
// stream stuttered. False when the format isn't one this knows
static bool shrink_own_frame(const fan::graphics::screen_decode_t::decode_data_t& in,
  fan::graphics::screen_decode_t::decode_data_t& out) {
  bool nv12 = in.pixel_format == fan::graphics::image_format_e::nv12;
  bool yuv420p = in.pixel_format == fan::graphics::image_format_e::yuv420p;
  if ((!nv12 && !yuv420p) || in.image_size.x < 2 || in.image_size.y < 2 || in.data[0].empty() || in.data[1].empty() ||
    (yuv420p && in.data[2].empty())) {
    return false;
  }
  std::uint32_t f = 1;
  while (in.image_size.x / f > 960) {
    f *= 2;
  }
  std::uint32_t w = (in.image_size.x / f) & ~1u;
  std::uint32_t h = (in.image_size.y / f) & ~1u;
  std::uint32_t ys = in.stride[0].x;
  std::uint32_t cs1 = in.stride[1].x;
  std::uint32_t cs2 = yuv420p ? in.stride[2].x : 0;
  std::uint32_t half = f > 1 ? f / 2 : 0; // the second row and column of the 2x2 that is averaged
  // every read inside the planes as they came
  std::uint32_t last_y = std::min(in.image_size.y - 1, (h - 1) * f + half);
  std::uint32_t last_c = std::min((in.image_size.y + 1) / 2 - 1, (h / 2 - 1) * f + half);
  if ((std::size_t)ys * last_y + std::min(in.image_size.x - 1, (w - 1) * f + half) >= in.data[0].size() ||
    (std::size_t)cs1 * last_c + (nv12 ? 2 * ((w / 2 - 1) * f + half) + 1 : (w / 2 - 1) * f + half) >= in.data[1].size() ||
    (yuv420p && (std::size_t)cs2 * last_c + (w / 2 - 1) * f + half >= in.data[2].size())) {
    return false;
  }
  out.data[0].resize((std::size_t)w * h);
  out.data[1].resize((std::size_t)w * (h / 2));
  out.data[2].clear();
  out.data[3].clear();
  const std::uint8_t* y = in.data[0].data();
  for (std::uint32_t r = 0; r < h; ++r) {
    const std::uint8_t* a = y + (std::size_t)ys * (r * f);
    const std::uint8_t* b = y + (std::size_t)ys * (r * f + half);
    std::uint8_t* o = out.data[0].data() + (std::size_t)w * r;
    for (std::uint32_t x = 0; x < w; ++x) {
      std::uint32_t sx = x * f;
      o[x] = (std::uint8_t)((a[sx] + a[sx + half] + b[sx] + b[sx + half] + 2) / 4);
    }
  }
  const std::uint8_t* c1 = in.data[1].data();
  const std::uint8_t* c2 = yuv420p ? in.data[2].data() : nullptr;
  for (std::uint32_t r = 0; r < h / 2; ++r) {
    std::uint32_t r0 = r * f, r1 = r * f + half;
    std::uint8_t* o = out.data[1].data() + (std::size_t)w * r;
    for (std::uint32_t x = 0; x < w / 2; ++x) {
      std::uint32_t c0 = x * f, cx = x * f + half;
      if (nv12) {
        const std::uint8_t* p0 = c1 + (std::size_t)cs1 * r0;
        const std::uint8_t* p1 = c1 + (std::size_t)cs1 * r1;
        o[x * 2] = (std::uint8_t)((p0[c0 * 2] + p0[cx * 2] + p1[c0 * 2] + p1[cx * 2] + 2) / 4);
        o[x * 2 + 1] = (std::uint8_t)((p0[c0 * 2 + 1] + p0[cx * 2 + 1] + p1[c0 * 2 + 1] + p1[cx * 2 + 1] + 2) / 4);
      }
      else {
        const std::uint8_t* u0 = c1 + (std::size_t)cs1 * r0;
        const std::uint8_t* u1 = c1 + (std::size_t)cs1 * r1;
        const std::uint8_t* v0 = c2 + (std::size_t)cs2 * r0;
        const std::uint8_t* v1 = c2 + (std::size_t)cs2 * r1;
        o[x * 2] = (std::uint8_t)((u0[c0] + u0[cx] + u1[c0] + u1[cx] + 2) / 4);
        o[x * 2 + 1] = (std::uint8_t)((v0[c0] + v0[cx] + v1[c0] + v1[cx] + 2) / 4);
      }
    }
  }
  out.stride = {};
  out.stride[0] = {w, 0};
  out.stride[1] = {w, 0};
  out.image_size = {w, h};
  out.pixel_format = fan::graphics::image_format_e::nv12;
  out.type = 1;
  out.gpu_slot = -1;
  out.gpu_frame_id = 0;
  return true;
}

// your own frame for the corner preview, on its own decoder: a loss there is yours, so the keyframe it needs is made
// here by the encoder, no viewer is asked
void decode_own_frame(render_thread_t* rt, std::vector<uint8_t>& frame_data) {
  static int without_picture = 0;
  // keyframes asked for since the last picture, and when the last one was asked: a preview that can't decode this
  // codec here (Linux decodes it on the CPU, which has no AV1 decoder) asked for one every 5 frames, forever. The
  // stream became mostly keyframes and froze for the viewers, and the decoder reopened over and over on the decode
  // thread the watched stream shares
  static int keyframes_asked = 0;
  static std::chrono::steady_clock::time_point last_asked {};
  static std::chrono::steady_clock::time_point paused_until {};
  auto now = std::chrono::steady_clock::now();
  if (now < paused_until) {
    return;
  }
  // an NVIDIA decoder gives the preview its pictures about as small as the corner shows them, scaled on the card
  // (960 wide or less, the stream's shape). Its output and zero copy buffers are then a quarter of the size. A new size
  // opens the decoder again, the frames after need a keyframe (asked for below as for any frame without a picture)
  {
    std::uint32_t w = rt->screen_encoder.config_.width;
    std::uint32_t h = rt->screen_encoder.config_.height;
    std::uint32_t f = 1;
    while (w / f > 960) {
      f *= 2;
    }
    std::string want = w && h && f > 1 ? std::to_string((w / f) & ~1u) + "x" + std::to_string((h / f) & ~1u) : std::string();
    auto& own = rt->own_decoder;
    if (own.decoder_.resize_to != want) {
      own.decoder_.resize_to = want;
      if (own.decoder_.using_hardware_) {
        std::lock_guard<std::mutex> lock(own.mutex);
        own.update_flags |= fan::graphics::codec_update_e::codec;
      }
    }
  }
  auto decoded = ecps_expected_sync([&]() -> bool {
    auto frame = rt->own_decoder.decode(frame_data.data(), frame_data.size(), rt->own_frame);
    bool switched = std::exchange(rt->own_decoder.decoder_.codec_switched_, false);
    // The first change to AV1 gave a black preview for about a second though pictures came. While the new codec's
    // pictures are black the last good one stays, 2 s at most (the screen may really be black), and a keyframe is asked for
    static std::chrono::steady_clock::time_point switched_at {};
    static bool wait_picture = false;
    static int black_frames = 0;
    if (switched) {
      switched_at = now;
      wait_picture = true;
      black_frames = 0;
    }
    if (wait_picture && frame.type == 1 && is_displayable(frame)) {
      if (frame.brightest >= 0 && frame.brightest <= 18 && now - switched_at < std::chrono::seconds(2)) {
        without_picture = 0;
        if (black_frames++ == 0) {
          last_asked = now;
          rt->screen_encoder.encode_write_flags |= fan::graphics::codec_update_e::force_keyframe;
        }
        rt->own_decoder.recycle(frame);
        return false;
      }
      wait_picture = false;
      fan::print("own preview in the corner: first picture in the new codec, brightest " + std::to_string(frame.brightest) +
        ", " + std::to_string(black_frames) + " black ones before it");
    }
    if (frame.type == 1 && is_displayable(frame)) {
      static bool told = false;
      if (!std::exchange(told, true)) {
        fan::print("own preview in the corner: first frame decoded " + fan::size_text(frame.image_size.x, frame.image_size.y) +
          (frame.gpu_slot >= 0 ? " (GPU)" : " (CPU)"));
      }
      without_picture = 0;
      keyframes_asked = 0;
      rt->ecps_gui.own_decoder_ran.store(true);
      if (frame.gpu_slot >= 0) {
        // on the graphics card (Windows): nothing goes through memory, shown as it is
        rt->own_latest_frame.publish(frame);
        rt->own_decoder.recycle(frame);
        return true;
      }
      // a CPU frame: every frame is decoded (the next ones need it), at most 30 a second are shown, made small first
      static std::chrono::steady_clock::time_point last_shown {};
      static fan::graphics::screen_decode_t::decode_data_t small;
      if (now - last_shown >= std::chrono::milliseconds(32)) {
        if (shrink_own_frame(frame, small)) {
          last_shown = now;
          rt->own_latest_frame.publish(small);
        }
        else {
          last_shown = now;
          rt->own_latest_frame.publish(frame);
        }
      }
      rt->own_decoder.recycle(frame);
      return true;
    }
    if (switched || ++without_picture >= 5) {
      without_picture = 0;
      if (keyframes_asked >= 3) {
        // three keyframes gave nothing: this codec doesn't decode here. Left alone for 10 s, then tried again (the
        // stream may have changed codec by then)
        static int told_pause = 0;
        if (told_pause++ < 3) {
          fan::print("own preview in the corner: no picture after 3 keyframes (type " + std::to_string(frame.type) +
            "), paused for 10 s");
        }
        keyframes_asked = 0;
        paused_until = now + std::chrono::seconds(10);
        return false;
      }
      // at most one every 2 s: each keyframe is a big frame every viewer gets too
      if (now - last_asked >= std::chrono::seconds(2)) {
        static int told = 0;
        if (told++ < 3) {
          fan::print("own preview in the corner: 5 frames gave no picture (type " + std::to_string(frame.type) + "), asking for a keyframe");
        }
        last_asked = now;
        ++keyframes_asked;
        rt->screen_encoder.encode_write_flags |= fan::graphics::codec_update_e::force_keyframe;
      }
    }
    return false;
  });
  (void)decoded;
}

void ecps_backend_t::view_t::WriteFramePacket(const frame_assembler_t::frame_t& frame) {
  if (frame.size == 0 || frame.size > 0x1000000) {
    this->m_stats.Frame_Drop++;
  #if ecps_debug_prints >= 1
    ecps_print_throttled("NETWORK: Frame dropped - invalid size: {} bytes (valid range: 1 byte - 16MB)", frame.size);
  #endif
    return;
  }

#if ecps_debug_prints >= 2
  printf("NETWORK: Frame %u received, %zu bytes%s\n", frame.sequence, frame.size, frame.recovered ? " (resends)" : "");
#endif

  ecps_backend.view_frames_assembled.fetch_add(1, std::memory_order_relaxed);
  pacing_arrived.mark(precise_now_ns());

  // a frame before this one was dropped (its resends never came): decoding this one would show blocks until intra
  // refresh swept over them. A keyframe needs nothing before it
  // With intra refresh (the sharer marks its frames) it is decoded anyway: a moving picture with a damaged part
  // that is painted over, not a frozen one until a keyframe got through. The keyframe is still asked for, it
  // repairs it all at once. A decoder that then gives no picture asks again, holding (decode_frame)
  if (frame.after_loss && !frame.keyframe) {
    ecps_flick("frame {} came after one that was lost", frame.sequence);
    RequestKeyframe("a frame before this one was lost",
      frame.other_stream || !ecps_backend.view_intra_refresh.load(std::memory_order_relaxed));
  }

  // after a start or a loss only a keyframe can be decoded cleanly; the frames before it are held back (the last
  // picture stays) instead of decoding into blocks. A sharer that never marks keyframes isn't waited on forever
  if (ecps_backend.view_need_keyframe.load(std::memory_order_relaxed)) {
    uint64_t now = fan::event::now();
    if (frame.keyframe) {
      ecps_backend.view_need_keyframe.store(false, std::memory_order_relaxed);
      ecps_flick("keyframe {} came, {:.0f} ms after the frames were held back", frame.sequence,
        m_KeyFrameWaitSince ? (double)(now - m_KeyFrameWaitSince) / 1e6 : 0.0);
      m_KeyFrameWaitSince = 0;
      m_KeyFrameRetried = false;
    }
    else {
      if (m_KeyFrameWaitSince == 0) {
        m_KeyFrameWaitSince = now;
      }
      if (now - m_KeyFrameWaitSince < 3000000000ull) {
        ecps_backend.view_keyframe_waits.fetch_add(1, std::memory_order_relaxed);
        RequestKeyframe("waiting for a keyframe, a frame that is not one came");
        frame_index++;
        return;
      }
      if (!m_KeyFrameRetried) {
        // no keyframe for 3 s: a decoder stuck on this stream is opened again, once, and given another 3 s
        m_KeyFrameRetried = true;
        m_KeyFrameWaitSince = now;
        ecps_backend.view_decoder_reopen.store(true, std::memory_order_relaxed);
        ecps_backend.view_keyframe_waits.fetch_add(1, std::memory_order_relaxed);
        RequestKeyframe("no keyframe for 3 s, the decoder is opened again");
        frame_index++;
        return;
      }
      // a sharer that never marks keyframes isn't waited on forever
      ecps_backend.view_need_keyframe.store(false, std::memory_order_relaxed);
      m_KeyFrameWaitSince = 0;
      m_KeyFrameRetried = false;
    }
  }

  // With "Preview own stream" on while sharing, the own frames go to the decoder: the watched stream's frames
  // put in between would make the picture jump between the two screens, and each stream's frames would be decoded
  // on top of the other's. The preview wins while it gets frames
  // checked by the setting, not by when an own frame last came: a still screen sends no frames for seconds, and
  // watched frames slipping in then made the decoder switch codec back and forth
  {
    static bool told = false;
    auto* rt = render_thread_ptr.load(std::memory_order_acquire);
    if (rt && rt->ecps_gui.show_own_stream && ecps_backend.is_streaming_to_any_channel()) {
      if (!std::exchange(told, true)) {
        ecps_flick("watched frames not decoded: own preview is on and uses the picture (from frame {})", frame.sequence);
      }
      frame_index++;
      return;
    }
    told = false;
  }
  // a stamped frame waits for its time before decoding, so the network's bunching isn't shown (playout_t)
  std::uint64_t due = frame.timed ?
    playout.due(frame.sender_ns, precise_now_ns()) + (std::uint64_t)display_phase.offset_ns.load(std::memory_order_relaxed) : 0;
  // the margin is still measured, it is there again when the control ends
  bool low_delay = ecps_backend.view_low_delay.load(std::memory_order_relaxed);
  if (low_delay && due) {
    due = precise_now_ns();
  }
  if (frame.timed) {
    ecps_backend.view_playout_ms.store(low_delay ? 0.f : (float)playout.margin_ms(), std::memory_order_relaxed);
    frame_trace.maybe_start(ecps_backend.view_timed_frames.fetch_add(1, std::memory_order_relaxed) + 1);
    frame_trace.mark(frame_trace_t::made, frame.sender_ns);
    frame_trace.mark(frame_trace_t::arrived, precise_now_ns());
  }
  if (low_delay && frame.timed) {
    delay_meter.frame_came(playout.fastest(frame.sender_ns), frame.sender_ns);
  }
  if (!decode_queue.push(std::vector<uint8_t>(frame.data, frame.data + frame.size), false, due, frame.timed ? playout.fastest(frame.sender_ns) : 0)) {
    this->m_stats.Frame_Drop++;
    ecps_backend.view_queue_full.fetch_add(1, std::memory_order_relaxed);
    ecps_flick("decode queue full, frame {} thrown away", frame.sequence);
    RequestKeyframe("the decode queue was full, a frame was thrown away");
  }

  frame_index++;
}
uint32_t dynamic_config_t::get_target_framerate() {
  auto* rt = render_thread_ptr.load(std::memory_order_acquire);
  if (rt && rt->screen_encoder.config_.frame_rate > 0) {
    return rt->screen_encoder.config_.frame_rate;
  }
  return 60;
}

uint64_t dynamic_config_t::get_adaptive_bitrate() {
  auto* rt = render_thread_ptr.load(std::memory_order_acquire);
  if (rt && rt->ecps_gui.lossless) {
    // lossless: the pacer must not clamp it to the adaptive rate
    return 1000000000;
  }
  if (rt && rt->ecps_gui.stream_settings.bitrate_mode == 1) {
    return rt->ecps_gui.stream_settings.bitrate_mbps * 1000000;
  }

  // 1080p at 60 fps had 12 Mbit/s: games with foliage and shade turned into squares. A little more at each rate
  uint64_t bitrate = pick_by_fps(30000000, 25000000, 20000000, 18000000, 12000000);
  // the table is for 1080p. More pixels need more bits, but less than in proportion: 1440p gets 1.33x, 4k 2x
  if (rt) {
    f64_t pixels = (f64_t)rt->screen_encoder.config_.width * rt->screen_encoder.config_.height;
    bitrate = (uint64_t)(bitrate * std::clamp(std::sqrt(pixels / (1920.0 * 1080.0)), 1.0, 3.0));
    bitrate = std::min<uint64_t>(bitrate, (uint64_t)(rt->ecps_gui.stream_settings.max_bitrate_mbps * 1000000.f));
  }
  return bitrate;
}

// ---- backend.h

bool ecps_backend_t::channel_create_awaiter::await_ready() const noexcept {
      auto it = backend.pending_requests.find(request_id);
      return it != backend.pending_requests.end() && it->second.completed;
    }

void ecps_backend_t::channel_create_awaiter::await_suspend(std::coroutine_handle<> h) noexcept {
      auto it = backend.pending_requests.find(request_id);
      if (it != backend.pending_requests.end()) {
        it->second.continuation = h;
      }
    }

uint16_t ecps_backend_t::channel_create_awaiter::await_resume() {
      auto it = backend.pending_requests.find(request_id);
      if (it != backend.pending_requests.end()) {
        uint16_t channel_id = it->second.channel_id;
        backend.pending_requests.erase(it);
        return channel_id;
      }
      throw std::runtime_error("Channel creation request not found");
    }

void ecps_backend_t::view_t::SyncStats() {
      auto& s = assembler.stats;
      m_stats.Frame_Drop += s.dropped - m_AssemblerDropped;
      m_AssemblerDropped = s.dropped;
      m_stats.Frame_Total = s.frames + s.dropped;
      m_stats.Packet_Total = s.packets;
      m_stats.Packet_HeadDrop = s.dropped_head;
      m_stats.Packet_BodyDrop = s.dropped_packets;
      m_stats.Frame_Corrected = s.recovered;
      auto& b = stamp_stats;
      b.frames.store(s.frames, std::memory_order_relaxed);
      b.timed.store(s.timed_frames, std::memory_order_relaxed);
      b.unstamped.store(s.unstamped_frames, std::memory_order_relaxed);
      b.stamped_repairs.store(s.stamped_repairs, std::memory_order_relaxed);
      b.repairs.store(s.repair_packets, std::memory_order_relaxed);
      b.late_repairs.store(s.late_repairs, std::memory_order_relaxed);
      b.late_repair_ns.store(s.late_repair_ns, std::memory_order_relaxed);
    }

void ecps_backend_t::view_t::SendRecoveryRequest(uint16_t sequence, const std::vector<uint16_t>& missing) {
      if (!recovery_callback || missing.empty()) {
        return;
      }
      std::vector<uint8_t> request_data(sizeof(recovery_request_t) + missing.size() * sizeof(uint16_t));
      auto req = reinterpret_cast<recovery_request_t*>(request_data.data());
      req->sequence = sequence;
      req->missing_count = static_cast<uint16_t>(missing.size());
      std::memcpy(req + 1, missing.data(), missing.size() * sizeof(uint16_t));
      recovery_callback(std::move(request_data));
    }

void ecps_backend_t::share_t::StorePacketForRecovery(uint16_t sequence, uint16_t current,
      const void* data, size_t size) {
      auto& frame = m_SentFrames[sequence % m_SentFrames.size()];
      if (frame.sequence != sequence) {
        frame.sequence = sequence;
        frame.data.clear();
        frame.packets.clear();
      }
      if (frame.packets.size() <= current) {
        frame.packets.resize(current + 1);
      }
      frame.packets[current] = {(uint32_t)frame.data.size(), (uint16_t)size};
      frame.data.insert(frame.data.end(), (const uint8_t*)data, (const uint8_t*)data + size);
    }

void ecps_backend_t::share_t::ProcessRecoveryRequest(uint16_t sequence, const uint16_t* missing_indices,
      uint16_t missing_count) {
      auto& frame = m_SentFrames[sequence % m_SentFrames.size()];
      if (frame.sequence != sequence || !resend_packet_callback) {
        return;
      }
      for (uint16_t i = 0; i < missing_count; ++i) {
        uint16_t packet_index = missing_indices[i];
        if (packet_index < frame.packets.size() && frame.packets[packet_index].second) {
          auto begin = frame.data.begin() + frame.packets[packet_index].first;
          resend_packet_callback(std::vector<uint8_t>(begin, begin + frame.packets[packet_index].second));
        }
      }
    }

bool ecps_backend_t::share_congestion_t::line_full(std::size_t waiting, std::size_t limit) {
      uint64_t now = fan::event::now();
      if (waiting < limit / 2) {
        full_since = 0;
      }
      if (waiting < limit) {
        return false;
      }
      if (!full_since) {
        full_since = now;
      }
      // a keyframe fills it for a moment. One that doesn't empty is a line slower than the stream
      if (now - full_since > 400'000'000ull && now - last_cut.load(std::memory_order_relaxed) > 1'000'000'000ull) {
        last_cut.store(now, std::memory_order_relaxed);
        cut_here.store(true, std::memory_order_relaxed);
        scale.store(std::max(0.15f, scale.load(std::memory_order_relaxed) * 0.75f), std::memory_order_relaxed);
        cuts.fetch_add(1, std::memory_order_relaxed);
      }
      last_report.store(now, std::memory_order_relaxed);
      return true;
    }

void ecps_backend_t::share_congestion_t::on_ping(double ms, bool sharing) {
      constexpr uint64_t second = 1'000'000'000ull;
      uint64_t now = fan::event::now();
      auto& t = trip;
      if (now - t.minute_at > 60 * second) {
        t.low_before = t.low;
        t.low = 0;
        t.minute_at = now;
      }
      t.low = t.low > 0 ? std::min(t.low, ms) : ms;
      double usual = t.low_before > 0 ? std::min(t.low, t.low_before) : t.low;
      if (ms - usual > 35) {
        trip_long.store(now, std::memory_order_relaxed);
        if (++trips_long >= 2 || ms - usual > 100) {
          trip_full.store(now, std::memory_order_relaxed);
        }
      }
      else {
        trips_long = 0;
      }
      if (!sharing || sending_little.load(std::memory_order_relaxed)) {
        t.high = t.cuts = 0;
        t.high_sum = t.at_cut = 0;
        return;
      }
      // did the last cut help? The router first has to get rid of what it holds: looked at from the second one on
      if (t.at_cut > 0) {
        if (++t.after >= 3) {
          t.after_sum += ms;
        }
        if (t.after < 5) {
          return;
        }
        double over = t.after_sum / 3 - usual;
        bool helped = over < (t.at_cut - usual) * 0.6;
        t.at_cut = 0;
        if (over <= 35) {
          t.cuts = 0;
        }
        else if (!helped && ++t.cuts >= 3) {
          t.cuts = 0;
          t.ignored_until = now + 120 * second;
          hold_until.store(0, std::memory_order_relaxed);
          scale.store(std::max(scale.load(std::memory_order_relaxed), t.scale_before), std::memory_order_relaxed);
          return;
        }
      }
      if (ms - usual <= 35 || now < t.ignored_until) {
        t.high = 0;
        t.high_sum = 0;
        return;
      }
      t.high_sum += ms;
      if (++t.high < 3 || now - last_cut.load(std::memory_order_relaxed) < 3 * second) {
        return;
      }
      t.at_cut = t.high_sum / t.high;
      t.high = t.after = 0;
      t.high_sum = t.after_sum = 0;
      float before = scale.load(std::memory_order_relaxed);
      if (t.cuts == 0) {
        t.scale_before = before;
      }
      last_cut.store(now, std::memory_order_relaxed);
      last_report.store(now, std::memory_order_relaxed);
      hold_until.store(now + 30 * second, std::memory_order_relaxed);
      cut_here.store(true, std::memory_order_relaxed);
      scale.store(std::min(before, std::max(0.4f, before * (t.cuts ? 0.75f : 0.85f))), std::memory_order_relaxed);
      this->cuts.fetch_add(1, std::memory_order_relaxed);
    }

void ecps_backend_t::share_congestion_t::on_report(int percent) {
      uint64_t now = fan::event::now();
      last_report.store(now, std::memory_order_relaxed);
      last_percent.store(std::max(percent, now - last_loss_second.load(std::memory_order_relaxed) < 700'000'000ull ?
        last_percent.load(std::memory_order_relaxed) : 0), std::memory_order_relaxed);
      // every viewer reports: the reports within 700 ms are the same second of loss
      uint64_t previous = last_loss_second.load(std::memory_order_relaxed);
      if (now - previous < 700'000'000ull) {
        return;
      }
      last_loss_second.store(now, std::memory_order_relaxed);
      if (now - previous > 2'500'000'000ull) {
        bursts.fetch_add(1, std::memory_order_relaxed);
        return;
      }
      // a still screen sends few packets: a handful lost read as 28%, and the bitrate went down though the line was
      // nearly empty. Going back into the game then began with a bad picture
      if (sending_little.load(std::memory_order_relaxed)) {
        bursts.fetch_add(1, std::memory_order_relaxed);
        return;
      }
      // what was already on its way is still lost and reported after a cut: counted again, one loss took the bitrate
      // from 25.9 to 11.7 Mb/s in two seconds. A loss that really goes on cuts again after this
      if (now - last_cut.load(std::memory_order_relaxed) < 2'500'000'000ull) {
        return;
      }
      last_cut.store(now, std::memory_order_relaxed);
      cut_here.store(false, std::memory_order_relaxed);
      float factor = percent >= 10 ? 0.6f : percent >= 4 ? 0.75f : 0.85f;
      scale.store(std::max(0.25f, scale.load(std::memory_order_relaxed) * factor), std::memory_order_relaxed);
      cuts.fetch_add(1, std::memory_order_relaxed);
    }

void ecps_backend_t::mark_disconnected(const char* reason, bool comes_back) {
    if (!connected) {
      return;
    }
    // the channels we were in, joined again once the connection is back (connect() forgets them): without this only
    // a "Join automatically" channel came back, the rest needed a restart
    if (comes_back) {
      std::lock_guard<std::mutex> lock(rejoin_mutex);
      // sharing: started again into the same channel once it is back (a server update restarts the server)
      if (auto* sharing = streaming_channel()) {
        for (const auto& channel : available_channels) {
          if (channel.channel_id.i == sharing->channel_id.i && !channel.name.empty()) {
            reshare_after_reconnect = channel.name;
            share_comes_back.store(true);
            reshare_own = sharing->is_own;
          }
        }
      }
      for (const auto& joined : channel_info) {
        if (joined.is_own) {
          // our own: the server keeps it over a restart, without us in it a link to it led to nobody
          for (const auto& channel : available_channels) {
            if (channel.channel_id.i == joined.channel_id.i) {
              own_after_reconnect = channel.name;
            }
          }
          continue;
        }
        for (const auto& channel : available_channels) {
          if (channel.channel_id.i == joined.channel_id.i && !channel.name.empty() &&
            std::find(rejoin_after_reconnect.begin(), rejoin_after_reconnect.end(), channel.name) == rejoin_after_reconnect.end()) {
            rejoin_after_reconnect.push_back(channel.name);
          }
        }
      }
    }
    lost_in_channel = comes_back && !channel_info.empty();
    lost_at_ns.store(comes_back ? fan::event::now() : 0);
    lost_sound_due = comes_back;
    notify_sounds.quiet_people(std::chrono::seconds(6)); // everyone comes back at the same time
    connected = false;
    tcp_secure_ready = false;
    forget_link_answer();
    should_stop_tcp_read.store(true);
    session_id = {};
    joins_on_the_way.clear();
    udp_crypto = {};
    server_new = false;
    username_retry_at = 0;
    username_retries = 0;
    voice_joined.store(false);
    connection_serial.fetch_add(1);
    last_voice_send_ns.store(0);
    {
      std::lock_guard<std::mutex> lock(voice_mutex);
      voice_members.clear();
    }
    {
      std::lock_guard<std::mutex> lock(username_mutex);
      my_username.clear();
    }
    fail_active_file_transfers("connection to the server was lost");
    fan::print("disconnected from server:", reason);
  }

void ecps_backend_t::leave_for_good() {
    left_for_good = true;
    mark_disconnected("the new version goes on");
    tcp_client.reset();
  }

std::uint64_t ecps_backend_t::since_lost_ns() const {
    std::uint64_t lost = lost_at_ns.load();
    return lost ? fan::event::now() - lost : ~0ull;
  }

bool ecps_backend_t::has_stream_link(Protocol_ChannelID_t channel_id) const {
    std::string where = password_key(channel_name_of(channel_id));
    std::lock_guard<std::mutex> lock(link_mutex);
    return !link.where.empty() && link.where == where;
  }

void ecps_backend_t::make_stream_link(Protocol_ChannelID_t channel_id) {
    std::string name = channel_name_of(channel_id);
    if (name.empty()) {
      return;
    }
    {
      std::lock_guard<std::mutex> lock(link_mutex);
      link.where = password_key(name);
      // the system's random source
      std::random_device device;
      for (auto& byte : link.key) {
        byte = (std::uint8_t)device();
      }
      link_answered = false;
      link_channel = (std::uint32_t)channel_id.i;
    }
    link_changed();
  }

void ecps_backend_t::forget_link_answer() {
    std::lock_guard<std::mutex> lock(link_mutex);
    link_answered = false;
    link_has_no_page = false;
  }

void ecps_backend_t::on_stream_link(bool on, std::string address) {
    std::lock_guard<std::mutex> lock(link_mutex);
    link_answered = on;
    if (on) {
      link_has_no_page = address.empty();
    }
    link_address = std::move(address);
  }

std::optional<std::string> ecps_backend_t::stream_link_text() const {
    std::lock_guard<std::mutex> lock(link_mutex);
    if (!link_answered || link.where.empty()) {
      return std::nullopt;
    }
    if (link_address.empty()) {
      return std::string();
    }
    // after a #: a browser keeps that part to itself, it is in no server's log
    std::string out = link_address + "/#s=";
    for (auto byte : link.key) {
      out += "0123456789abcdef"[byte >> 4];
      out += "0123456789abcdef"[byte & 15];
    }
    return out;
  }

bool ecps_backend_t::open_stream_link(std::string_view text) {
    std::size_t at = text.rfind("#s=");
    if (at == std::string_view::npos || text.size() - at - 3 != Protocol::LinkKeySize * 2) {
      return false;
    }
    std::array<std::uint8_t, Protocol::LinkKeySize> key;
    for (std::size_t i = 0; i < key.size(); ++i) {
      const char* digits = text.data() + at + 3 + i * 2;
      if (auto [end, error] = std::from_chars(digits, digits + 2, key[i], 16); error != std::errc() || end != digits + 2) {
        return false;
      }
    }
    std::lock_guard<std::mutex> lock(link_mutex);
    opened_link = {};
    opened_link.key = key;
    return true;
  }

bool ecps_backend_t::came_by_link() const {
    std::lock_guard<std::mutex> lock(link_mutex);
    return opened_link.key.has_value();
  }

std::uint32_t ecps_backend_t::link_streamer() const {
    std::lock_guard<std::mutex> lock(link_mutex);
    return opened_link.streamer;
  }

void ecps_backend_t::forget_opened_link() {
    std::lock_guard<std::mutex> lock(link_mutex);
    opened_link = {};
  }

auto ecps_backend_t::take_link_channel() -> std::optional<Protocol_ChannelID_t> {
    std::lock_guard<std::mutex> lock(link_mutex);
    if (!std::exchange(opened_link.select, false)) {
      return std::nullopt;
    }
    return opened_link.channel_id;
  }

bool ecps_backend_t::on_link_joined(std::uint32_t request_id, Protocol_ChannelID_t channel_id) {
    {
      std::lock_guard<std::mutex> lock(link_mutex);
      if (!opened_link.key || opened_link.request_id != request_id || find_channel(channel_id)) {
        return false;
      }
      opened_link.channel_id = channel_id;
      opened_link.select = true;
    }
    channel_info_t ci;
    ci.join_request_id = request_id;
    channel_added(channel_id, std::move(ci));
    did_just_join = true;
    return true;
  }

void ecps_backend_t::remember_own_chat(Protocol_ChannelID_t channel_id, std::uint32_t id, std::int64_t time) {
    std::string key = own_chat_key(channel_id, id, time);
    {
      std::lock_guard<std::mutex> lock(own_chat_mutex);
      if (!own_chat_set.insert(key).second) {
        return;
      }
      own_chat.push_back(std::move(key));
      while (own_chat.size() > own_chat_max) {
        own_chat_set.erase(own_chat.front());
        own_chat.pop_front();
      }
    }
    if (own_chat_changed) {
      own_chat_changed();
    }
  }

bool ecps_backend_t::is_own_chat(Protocol_ChannelID_t channel_id, std::uint32_t from, std::uint32_t id, std::int64_t time) const {
    if (from == (std::uint32_t)session_id.i) {
      return true;
    }
    std::string key = own_chat_key(channel_id, id, time);
    std::lock_guard<std::mutex> lock(own_chat_mutex);
    return own_chat_set.contains(key);
  }

void ecps_backend_t::note_midi(std::uint32_t session, std::uint8_t status, std::uint8_t data2) {
    if ((status & 0xF0) != 0x90 || data2 == 0) {
      return;
    }
    std::lock_guard<std::mutex> lock(midi_activity_mutex);
    midi_activity[session] = { fan::event::now(), data2 / 127.f };
  }

float ecps_backend_t::midi_level(std::uint32_t session) const {
    std::lock_guard<std::mutex> lock(midi_activity_mutex);
    auto found = midi_activity.find(session);
    if (found == midi_activity.end()) {
      return -1.f;
    }
    float since = (float)(fan::event::now() - found->second.first) / 1e9f;
    if (since > 5.f) {
      return -1.f;
    }
    return std::max(0.f, found->second.second * (1.f - since / 0.8f));
  }

std::uint32_t ecps_backend_t::channel_host_session(Protocol_ChannelID_t channel_id) const {
    for (const auto& channel : available_channels) {
      if (channel.channel_id.i == channel_id.i && channel.host_session_id.i != decltype(channel.host_session_id.i)(-1)) {
        return (std::uint32_t)channel.host_session_id.i;
      }
    }
    return (std::uint32_t)-1;
  }

std::vector<std::uint32_t> ecps_backend_t::streamers_of(Protocol_ChannelID_t channel_id) const {
    std::lock_guard<std::mutex> lock(streamers_mutex);
    auto it = channel_streamers.find((std::uint32_t)channel_id.i);
    return it == channel_streamers.end() ? std::vector<std::uint32_t>() : it->second;
  }

bool ecps_backend_t::verify_server_key(const fan::network::crypto::x25519_key_t& key) {
    using namespace fan::network::crypto;
    std::string host = ip + ":" + std::to_string(port);
    switch (check_pinned_key(known_hosts_path, host, key)) {
      case pin_result_e::matched: return true;
      case pin_result_e::pinned: fan::print("pinned server key for", host, to_hex(key.data(), key.size())); return true;
      case pin_result_e::mismatch: fan::print("server key for", host, "changed, refusing. delete its line in", known_hosts_path, "if this is expected"); return false;
      default: fan::print("failed to write", known_hosts_path); return false;
    }
  }

void ecps_backend_t::finish_request(uint32_t request_id, Protocol_ChannelID_t channel_id) {
    auto it = pending_requests.find(request_id);
    if (it == pending_requests.end()) {
      return;
    }
    it->second.channel_id = channel_id;
    it->second.completed = true;
    if (it->second.continuation) {
      it->second.continuation.resume();
    }
  }

void ecps_backend_t::channel_rename(Protocol_ChannelID_t channel_id, std::string name) {
    name = channel_title_of(name);
    own_channel_title = name;
    pending_renames.set((std::uint32_t)channel_id.i, name,
      Protocol_MessageTraits::retries<ProtocolUDP::C2S_t::Channel_Rename_t>());
    voice_probed_at = {};
  }

std::string ecps_backend_t::channel_name_of(Protocol_ChannelID_t channel_id) const {
    for (const auto& channel : available_channels) {
      if (channel.channel_id.i == channel_id.i) {
        return channel.name;
      }
    }
    return {};
  }

std::string ecps_backend_t::trim_password(std::string password) {
    auto space = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\0'; };
    while (!password.empty() && space(password.back())) {
      password.pop_back();
    }
    std::size_t start = 0;
    while (start < password.size() && space(password[start])) {
      ++start;
    }
    return password.substr(start);
  }

std::string ecps_backend_t::channel_title_of(const std::string& name) {
    std::string title = trim_password(name);
    std::size_t end = std::min<std::size_t>(title.size(), 31);
    while (end > 0 && end < title.size() && ((std::uint8_t)title[end] & 0xC0) == 0x80) {
      --end;
    }
    return title.substr(0, end);
  }

std::string ecps_backend_t::saved_password(Protocol_ChannelID_t channel_id) {
    std::string name = channel_name_of(channel_id);
    if (name.empty()) {
      return {};
    }
    std::lock_guard<std::mutex> lock(password_mutex);
    auto it = channel_passwords.find(password_key(name));
    return it == channel_passwords.end() ? std::string() : it->second;
  }

void ecps_backend_t::remember_password(const std::string& channel_name, const std::string& password) {
    if (channel_name.empty() || password.empty()) {
      return;
    }
    {
      std::lock_guard<std::mutex> lock(password_mutex);
      auto& saved = channel_passwords[password_key(channel_name)];
      if (saved == password) {
        return;
      }
      saved = password;
    }
    if (passwords_changed) {
      passwords_changed();
    }
  }

void ecps_backend_t::forget_password(const std::string& channel_name) {
    {
      std::lock_guard<std::mutex> lock(password_mutex);
      if (channel_passwords.erase(password_key(channel_name)) == 0) {
        return;
      }
    }
    if (passwords_changed) {
      passwords_changed();
    }
  }

void ecps_backend_t::forget_channel(Protocol_ChannelID_t channel_id) {
    {
      auto lock = change_lists();
      channel_info.erase(std::remove_if(channel_info.begin(), channel_info.end(),
        [&](const auto& channel) { return channel.channel_id.i == channel_id.i; }), channel_info.end());
      channel_sessions.erase(channel_id.i);
    }
    {
      std::lock_guard<std::mutex> lock(chat_mutex);
      chat_messages.erase((std::uint32_t)channel_id.i);
      chat_channels.erase((std::uint32_t)channel_id.i);
      chat_live.erase((std::uint32_t)channel_id.i);
    }
    {
      std::lock_guard<std::mutex> lock(draw_mutex);
      draw_channels.erase((std::uint32_t)channel_id.i);
    }
    {
      std::lock_guard<std::mutex> lock(voice_mutex);
      voice_members.erase((std::uint32_t)channel_id.i);
      voice_muted.erase((std::uint32_t)channel_id.i);
    }
    std::lock_guard<std::mutex> lock(streamers_mutex);
    channel_streamers.erase((std::uint32_t)channel_id.i);
  }

bool ecps_backend_t::voice_muted_by_self(Protocol_ChannelID_t channel_id, std::uint32_t session) const {
    std::lock_guard<std::mutex> lock(voice_mutex);
    auto it = voice_muted.find((std::uint32_t)channel_id.i);
    return it != voice_muted.end() && std::find(it->second.begin(), it->second.end(), session) != it->second.end();
  }

bool ecps_backend_t::voice_known(Protocol_ChannelID_t channel_id) const {
    std::lock_guard<std::mutex> lock(voice_mutex);
    return voice_members.contains((std::uint32_t)channel_id.i);
  }

std::vector<std::uint32_t> ecps_backend_t::voice_members_of(Protocol_ChannelID_t channel_id) const {
    std::lock_guard<std::mutex> lock(voice_mutex);
    auto it = voice_members.find((std::uint32_t)channel_id.i);
    return it == voice_members.end() ? std::vector<std::uint32_t>() : it->second;
  }

bool ecps_backend_t::chat_known(Protocol_ChannelID_t channel_id) const {
    std::lock_guard<std::mutex> lock(chat_mutex);
    return chat_channels.contains((std::uint32_t)channel_id.i);
  }

auto ecps_backend_t::chat_of(Protocol_ChannelID_t channel_id) const -> std::vector<chat_message_t> {
    std::lock_guard<std::mutex> lock(chat_mutex);
    auto it = chat_messages.find((std::uint32_t)channel_id.i);
    return it == chat_messages.end() ? std::vector<chat_message_t>() : it->second;
  }

void ecps_backend_t::on_chat_message(Protocol_ChannelID_t channel_id, chat_message_t message) {
    {
      std::lock_guard<std::mutex> lock(chat_mutex);
      chat_channels[(std::uint32_t)channel_id.i] = true;
      auto& list = chat_messages[(std::uint32_t)channel_id.i];
      // a message with an id that is here already is the history repeating after a reconnect, or the server telling
      // that it was edited (new text) or deleted (no text)
      for (auto have = list.begin(); have != list.end(); ++have) {
        if (have->id != message.id) {
          continue;
        }
        if (message.text.empty()) {
          list.erase(have);
        }
        else if (message.text != have->text) {
          have->text = std::move(message.text);
          have->edited = true;
        }
        else {
          return;
        }
        chat_revision.fetch_add(1);
        return;
      }
      if (message.text.empty()) {
        return; // a delete of one this client never had
      }
      if (chat_live.contains((std::uint32_t)channel_id.i) && message.from != (std::uint32_t)session_id.i) {
        notify_sounds.request(notify_sounds_t::message);
      }
      // one we just wrote (live, not the history: an old message can carry our session number from someone else)
      if (chat_live.contains((std::uint32_t)channel_id.i) && message.from == (std::uint32_t)session_id.i) {
        remember_own_chat(channel_id, message.id, message.time);
      }
      list.push_back(std::move(message));
      std::sort(list.begin(), list.end(), [](const auto& a, const auto& b) { return a.id < b.id; });
      if (list.size() > 500) {
        list.erase(list.begin(), list.begin() + (list.size() - 500));
      }
    }
    chat_revision.fetch_add(1);
  }

void ecps_backend_t::on_chat_known(Protocol_ChannelID_t channel_id) {
    {
      std::lock_guard<std::mutex> lock(chat_mutex);
      chat_channels[(std::uint32_t)channel_id.i] = true;
      chat_live.insert((std::uint32_t)channel_id.i);
    }
    // the history that came with joining isn't new: it doesn't count as unread
    chat_history_revision.store(chat_revision.load());
  }

bool ecps_backend_t::draw_known(Protocol_ChannelID_t channel_id) const {
    std::lock_guard<std::mutex> lock(draw_mutex);
    return draw_channels.contains((std::uint32_t)channel_id.i);
  }

void ecps_backend_t::on_draw_known(Protocol_ChannelID_t channel_id) {
    std::lock_guard<std::mutex> lock(draw_mutex);
    draw_channels.insert((std::uint32_t)channel_id.i);
  }

void ecps_backend_t::on_draw_piece(std::uint32_t from, std::uint32_t source, std::uint32_t id, std::uint32_t color, f32_t width,
    std::uint8_t flags, std::vector<fan::vec2> points) {
    std::lock_guard<std::mutex> lock(draw_mutex);
    draw_revision.fetch_add(1);
    if (flags & Protocol::DrawFlag_Clear) {
      std::erase_if(draw_strokes, [&](const auto& stroke) { return stroke.source == source; });
      return;
    }
    if (points.empty()) {
      return;
    }
    std::int64_t now = draw_now_ms();
    for (auto& stroke : draw_strokes) {
      if (stroke.from == from && stroke.source == source && stroke.id == id) {
        stroke.parts.push_back(std::move(points));
        stroke.last_ms = now;
        return;
      }
    }
    draw_stroke_t stroke;
    stroke.from = from;
    stroke.source = source;
    stroke.id = id;
    stroke.color = color;
    stroke.width = std::clamp(width, 1.f, 40.f);
    stroke.parts.push_back(std::move(points));
    stroke.last_ms = now;
    draw_strokes.push_back(std::move(stroke));
    if (draw_strokes.size() > 300) {
      draw_strokes.erase(draw_strokes.begin());
    }
  }

auto ecps_backend_t::draw_strokes_of(std::uint32_t source) -> std::vector<draw_stroke_t> {
    std::lock_guard<std::mutex> lock(draw_mutex);
    std::int64_t now = draw_now_ms();
    std::erase_if(draw_strokes, [&](const auto& stroke) { return now - stroke.last_ms > draw_keep_ms + draw_fade_ms; });
    std::vector<draw_stroke_t> out;
    for (const auto& stroke : draw_strokes) {
      if (stroke.source == source) {
        out.push_back(stroke);
      }
    }
    return out;
  }

f32_t ecps_backend_t::draw_alpha(const draw_stroke_t& stroke, std::int64_t now) {
    std::int64_t age = now - stroke.last_ms - draw_keep_ms;
    return age <= 0 ? 1.f : std::max(0.f, 1.f - (f32_t)age / draw_fade_ms);
  }

bool ecps_backend_t::is_channel_available(Protocol_ChannelID_t channel_id) const {
    return is_channel_id_valid(channel_id) && std::any_of(available_channels.begin(), available_channels.end(),
      [channel_id](const channel_list_info_t& channel) {
        return channel.channel_id.i == channel_id.i;
      });
  }

bool ecps_backend_t::is_current_user_host_of_channel(Protocol_ChannelID_t channel) const {
    auto session_it = channel_sessions.find(channel);
    if (session_it == channel_sessions.end()) {
      return false;
    }

    // by session, not by name: two clients can both be called User_1
    for (const auto& session : session_it->second) {
      if (session.is_host && session.session_id.i == session_id.i) {
        return true;
      }
    }
    return false;
  }

bool ecps_backend_t::is_hosting_channel(Protocol_ChannelID_t channel_id) const {
    for (const auto& channel : channel_info) {
      if (channel.channel_id.i == channel_id.i) {
        return channel.is_own || is_current_user_host_of_channel(channel_id);
      }
    }
    return false;
  }

bool ecps_backend_t::is_hosting_any_channel() const {
    return std::any_of(channel_info.begin(), channel_info.end(), [this](const channel_info_t& channel) {
      return is_hosting_channel(channel.channel_id);
    });
  }

std::string ecps_backend_t::get_current_username() const {
    {
      // what the server told us is newer than what the user lists say
      std::lock_guard<std::mutex> lock(username_mutex);
      if (!my_username.empty()) {
        return my_username;
      }
    }
    for (const auto& [channel_id, sessions] : channel_sessions) {
      for (const auto& session : sessions) {
        if (session.session_id.i == this->session_id.i) {
          return session.username;
        }
      }
    }

    if (session_id.i != 0) {
      return "Anonymous_" + std::to_string(session_id.i);
    }

    return "Not Connected";
  }

void ecps_backend_t::set_channel_streaming(Protocol_ChannelID_t channel_id, bool streaming) {
    if (auto* channel = find_channel(channel_id)) {
      channel->is_streaming = streaming;
      channel->stream_start_timer.start();
    }
  }

void ecps_backend_t::set_channel_viewing(Protocol_ChannelID_t channel_id, bool viewing) {
    if (auto* channel = find_channel(channel_id)) {
      channel->is_viewing = viewing;
    }
  }

bool ecps_backend_t::is_channel_streaming(Protocol_ChannelID_t channel_id) const {
    auto* channel = find_channel(channel_id);
    return channel && channel->is_streaming;
  }

uint64_t ecps_backend_t::get_channel_stream_time(Protocol_ChannelID_t channel_id) {
    auto* channel = find_channel(channel_id);
    return channel ? channel->stream_start_timer.elapsed() : 0;
  }

bool ecps_backend_t::is_channel_viewing(Protocol_ChannelID_t channel_id) const {
    auto* channel = find_channel(channel_id);
    return channel && channel->is_viewing;
  }

bool ecps_backend_t::is_viewing_any_channel() const {
    return std::any_of(channel_info.begin(), channel_info.end(),
      [](const channel_info_t& ch) { return ch.is_viewing; });
  }

void ecps_backend_t::channel_added(Protocol_ChannelID_t channel_id, channel_info_t ci) {
    ci.channel_id = channel_id;
    ci.joined_at.start();
    {
      auto lock = change_lists();
      channel_info.emplace_back(std::move(ci));
    }
    voice_probes.set((std::uint32_t)channel_id.i, 0, 5);
    chat_probes.set((std::uint32_t)channel_id.i, 0,
      Protocol_MessageTraits::retries<ProtocolUDP::C2S_t::Channel_Chat_Probe_t>());
    draw_probes.set((std::uint32_t)channel_id.i, 0,
      Protocol_MessageTraits::retries<ProtocolUDP::C2S_t::Channel_Draw_t>());
    view_need_keyframe = true;
  }

auto ecps_backend_t::find_channel(Protocol_ChannelID_t channel_id) -> channel_info_t* {
    for (auto& channel : channel_info) {
      if (channel.channel_id.i == channel_id.i) {
        return &channel;
      }
    }
    return nullptr;
  }

auto ecps_backend_t::streaming_channel() const -> const channel_info_t* {
    for (const auto& channel : channel_info) {
      if (channel.is_streaming) {
        return &channel;
      }
    }
    return nullptr;
  }

std::string ecps_backend_t::username_of(std::uint32_t session) const {
    for (const auto& [id, list] : channel_sessions) {
      for (const auto& s : list) {
        if ((std::uint32_t)s.session_id.i == session) {
          return s.username;
        }
      }
    }
    return {};
  }

void ecps_backend_t::arrivals_tick(std::uint64_t now) {
    auto due = arrivals.tick(now, [this](std::uint32_t channel, const session_info_t& session) {
      auto it = channel_sessions.find((Protocol_ChannelID_t::Type)channel);
      if (it != channel_sessions.end()) {
        it->second.push_back(session);
        notify_sounds.request(notify_sounds_t::join);
      }
    }, [this](const std::string& name) {
      return std::any_of(channel_sessions.begin(), channel_sessions.end(), [&](const auto& c) {
        return std::any_of(c.second.begin(), c.second.end(), [&](const auto& s) { return s.username == name; });
      });
    }, [this](std::uint32_t session) { return !username_of(session).empty(); });
    if (due.leave) {
      notify_sounds.request(notify_sounds_t::leave);
    }
    if (due.stream_start) {
      notify_sounds.request(notify_sounds_t::stream_start);
    }
    if (due.stream_stop) {
      notify_sounds.request(notify_sounds_t::stream_stop);
    }
  }

bool ecps_backend_t::profiles_supported() const {
    std::lock_guard<std::mutex> lock(profile_mutex);
    return profile_server;
  }

void ecps_backend_t::set_own_profile(std::string bio, std::vector<std::uint8_t> picture) {
    std::lock_guard<std::mutex> lock(profile_mutex);
    if (bio.size() > Protocol::ProfileBioMax) {
      bio.resize(Protocol::ProfileBioMax);
    }
    own_bio = std::move(bio);
    own_picture = std::move(picture);
    own_profile_set = true;
    own_profile_sent = false;
  }

void ecps_backend_t::profile_reset() {
    std::lock_guard<std::mutex> lock(profile_mutex);
    profile_server = false;
    profile_hello_tries = 0;
    profile_hello_ns = 0;
    own_profile_id = 0;
    own_profile_sent = false;
    profiles.clear();
    profile_sessions.clear();
    profile_messages.clear();
    profile_changes.fetch_add(1);
  }

std::uint32_t ecps_backend_t::profile_of_session(std::uint32_t session) {
    std::lock_guard<std::mutex> lock(profile_mutex);
    if (!profile_server) {
      return 0;
    }
    if (session == (std::uint32_t)session_id.i && own_profile_id) {
      return own_profile_id;
    }
    return profile_sessions[session].profile_id;
  }

std::uint32_t ecps_backend_t::profile_of_message(Protocol_ChannelID_t channel_id, std::uint32_t message_id) {
    std::lock_guard<std::mutex> lock(profile_mutex);
    if (!profile_server) {
      return 0;
    }
    return profile_messages[((std::uint64_t)channel_id.i << 32) | message_id].profile_id;
  }

std::uint32_t ecps_backend_t::profile_revision(std::uint32_t profile_id, std::string* bio, std::vector<std::uint8_t>* picture) const {
    std::lock_guard<std::mutex> lock(profile_mutex);
    auto found = profiles.find(profile_id);
    if (found == profiles.end() || !found->second.loaded) {
      return 0;
    }
    if (bio) {
      *bio = found->second.bio;
    }
    if (picture) {
      *picture = found->second.picture;
    }
    return found->second.revision;
  }

void ecps_backend_t::profile_keep_sessions(const std::unordered_set<std::uint32_t>& present) {
    std::lock_guard<std::mutex> lock(profile_mutex);
    std::erase_if(profile_sessions, [&](const auto& entry) { return !present.contains(entry.first); });
  }

void ecps_backend_t::on_profile_link(std::uint8_t kind, Protocol_ChannelID_t channel_id, std::uint32_t value, std::uint32_t profile_id, std::uint32_t revision) {
    std::lock_guard<std::mutex> lock(profile_mutex);
    profile_link_t* link = nullptr;
    if (kind == Protocol::ProfileKind_Hello) {
      profile_server = true;
      own_profile_id = profile_id;
    }
    else if (kind == Protocol::ProfileKind_Session) {
      link = &profile_sessions[value];
    }
    else if (kind == Protocol::ProfileKind_Message) {
      link = &profile_messages[((std::uint64_t)channel_id.i << 32) | value];
    }
    if (link) {
      link->known = true;
      link->profile_id = profile_id;
    }
    // someone changed theirs: fetched again only when it is one already seen here. One not seen may be someone who
    // had none before, so those found without a profile are asked again
    if (kind == Protocol::ProfileKind_Data && profile_id && !profiles.contains(profile_id)) {
      auto ask_again = [](auto& links) {
        for (auto& [key, entry] : links) {
          if (entry.known && !entry.profile_id) {
            entry = {};
          }
        }
      };
      ask_again(profile_sessions);
      ask_again(profile_messages);
      return;
    }
    if (!profile_id) {
      return;
    }
    auto& profile = profiles[profile_id];
    if (revision > profile.wanted_revision) {
      profile.wanted_revision = revision;
      profile.tries = 0;
      profile.asked_ns = 0;
    }
  }

void ecps_backend_t::on_profile_data(std::uint32_t profile_id, std::uint32_t revision, std::uint32_t total, std::uint32_t offset,
    const std::uint8_t* data, std::uint16_t size, std::string bio) {
    if (total > Protocol::ProfilePictureMax || (std::size_t)offset + size > total) {
      return;
    }
    std::lock_guard<std::mutex> lock(profile_mutex);
    auto& profile = profiles[profile_id];
    if (offset == 0) {
      profile.partial.clear();
      profile.partial_revision = revision;
    }
    if (offset != profile.partial.size() || revision != profile.partial_revision) {
      return;
    }
    profile.partial.insert(profile.partial.end(), data, data + size);
    if (profile.partial.size() < total) {
      return;
    }
    profile.picture = std::move(profile.partial);
    profile.partial = {};
    profile.bio = std::move(bio);
    profile.revision = revision;
    profile.wanted_revision = std::max(profile.wanted_revision, revision);
    profile.loaded = true;
    profile.tries = 0;
    profile_changes.fetch_add(1);
  }