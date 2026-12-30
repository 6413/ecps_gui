// Part of ecps_gui_t, included inside the struct by gui.h: drawing on the stream, and the lines on the sharer's screen.

  // ---- the pen ---------------------------------------------------------------------------------------------------
  // A viewer draws on the screen it watches: the lines go to everyone watching that screen and to the one sharing
  // it, and fade a few seconds after they were drawn. Only with a server that answered the Hello (an older one
  // ignores it and no pen shows)

  // RGBA, red in the lowest byte: red, yellow, green, blue, white, black
  static constexpr std::uint32_t pen_colors[] = {0xff4040ffu, 0xff30d8ffu, 0xff50d040u, 0xffff9040u, 0xffffffffu, 0xff000000u};
  // ready to draw whenever a stream is watched, until switched off with the pen button. This, the colour and the size
  // are saved
  bool pen_on = true;
  int pen_color = 0;
  f32_t pen_size = 5.f; // pixels on a screen 1080 high
  // where the host lets its viewers steer the mouse is for that, and a finger scrolls and zooms: there the pen is off
  // until its button is clicked, for the one stream it was clicked on
  bool pen_with_control = false;
  std::uint64_t pen_asked_for = 0;
  bool pen_must_be_asked();
  // the stream watched now, 0 when it can't be drawn on
  std::uint64_t pen_stream();
  // the last thing drawn was a line, not a dot: a quick second line is no double click for full screen
  bool pen_drew_line = false;
  f32_t pen_wheel = 0.f; // a touchpad's small steps, added up to a whole colour
  // the colours show while drawing and a while after, then fade
  std::chrono::steady_clock::time_point pen_tools_until{};
  // the lines show on the shared screen itself too, in a window over everything that is left out of the share
  // (Windows). Saved, off at first
  bool draw_overlay = false;

  struct pen_line_t {
    bool active = false;
    bool sent_any = false;
    std::uint32_t id = 0;
    std::uint32_t channel = 0;
    std::uint32_t source = 0;
    std::uint32_t color = 0;
    std::uint8_t width = 5;
    // a click without moving: a dot, sent once it can't be the first half of a double click (full screen) any more
    bool dot_waits = false;
    std::chrono::steady_clock::time_point released_at;
    // drawn but not sent yet; after the first piece it starts with the last point sent, so the pieces join up
    std::vector<fan::vec2> pending;
    std::chrono::steady_clock::time_point sent_at;
  } pen_line;
  std::uint32_t pen_next_id = 1;

  // the screen this client draws on: the one it watches in the channel it views, the host's by default
  // need_known false: also a channel whose server hasn't said it can draw (the button shows, greyed)
  bool pen_target(ecps_backend_t::Protocol_ChannelID_t& channel_id, std::uint32_t& source, bool need_known = true);

  // the points drawn since the last piece go out, and into this client's own lines
  void pen_send(bool end);

  void pen_stop();

  void pen_start(fan::vec2 at, std::uint32_t channel, std::uint32_t source);

  // the pen draws when the mouse is pressed on the picture
  bool pen_ready();
  // the same, and there is a screen to draw on
  bool pen_in_use();
  void pen_switch(bool on);
  void pen_show_tools();

  void pen_clear(ecps_backend_t::Protocol_ChannelID_t channel_id, std::uint32_t source);

  // the lines on Source's screen over a picture drawn at min, size big
  void draw_strokes(gui::draw_list_t* list, fan::vec2 min, fan::vec2 size, std::uint32_t source);

  // the colours, clear and close, in a strip at the picture's left. True with the mouse over it
  bool render_pen_tools(fan::vec2 frame_min, fan::vec2 frame_size, ecps_backend_t::Protocol_ChannelID_t channel_id, std::uint32_t source);

  // in both stream views, over the picture: the lines on the watched screen, and the pen while it is on.
  // Drag with the left button to draw, the wheel changes the size, with the button held the colour. With Ctrl held the
  // stream zooms as usual
  void draw_pen();
  // the lines viewers draw on your shared screen, over your own small preview in the corner
  void draw_own_corner_strokes();

  // the bottom bar's pen button, only where drawing works
  void render_pen_button(f32_t frame_height, f32_t gap = 8.f);

  // ---- the lines on the sharer's own screen (Windows) ---------------------------------------------------------
  // A see-through window over the shared screen that clicks go through, kept out of the capture so the viewers don't
  // get the lines twice. Drawn into a bitmap only when a line changes or while one fades, and only where lines are
#if defined(_WIN32)
  HWND pen_overlay = nullptr;
  bool pen_overlay_shown = false;
  bool pen_overlay_failed = false;
  bool pen_overlay_full = true;
  HDC pen_overlay_dc = nullptr;
  HBITMAP pen_overlay_bitmap = nullptr;
  HGDIOBJ pen_overlay_old = nullptr;
  std::uint32_t* pen_overlay_pixels = nullptr;
  fan::vec2i pen_overlay_size{ 0, 0 };
  fan::vec2i pen_overlay_at{ 0, 0 };
  RECT pen_overlay_dirty{ 0, 0, 0, 0 }; // where lines were drawn last time, cleared before the next
  std::uint64_t pen_overlay_revision = ~0ull;
  std::chrono::steady_clock::time_point pen_overlay_drawn_at;

  void pen_overlay_destroy() {
    if (pen_overlay_dc) {
      if (pen_overlay_old) {
        SelectObject(pen_overlay_dc, pen_overlay_old);
      }
      DeleteDC(pen_overlay_dc);
    }
    if (pen_overlay_bitmap) {
      DeleteObject(pen_overlay_bitmap);
    }
    if (pen_overlay) {
      DestroyWindow(pen_overlay);
    }
    pen_overlay = nullptr;
    pen_overlay_dc = nullptr;
    pen_overlay_bitmap = nullptr;
    pen_overlay_old = nullptr;
    pen_overlay_pixels = nullptr;
    pen_overlay_shown = false;
    pen_overlay_size = { 0, 0 };
    pen_overlay_dirty = { 0, 0, 0, 0 };
  }

  void pen_overlay_hide() {
    if (pen_overlay && pen_overlay_shown) {
      ShowWindow(pen_overlay, SW_HIDE);
      pen_overlay_shown = false;
    }
    pen_overlay_revision = ~0ull;
  }

  bool pen_overlay_create(fan::vec2i at, fan::vec2i size) {
    if (pen_overlay && size == pen_overlay_size) {
      if (at != pen_overlay_at) {
        SetWindowPos(pen_overlay, HWND_TOPMOST, at.x, at.y, size.x, size.y, SWP_NOACTIVATE);
        pen_overlay_at = at;
      }
      return true;
    }
    pen_overlay_destroy();
    HINSTANCE instance = GetModuleHandleW(nullptr);
    static bool registered = false;
    if (!registered) {
      WNDCLASSW window_class{};
      window_class.lpfnWndProc = DefWindowProcW;
      window_class.hInstance = instance;
      window_class.lpszClassName = L"ecps_pen_overlay";
      RegisterClassW(&window_class);
      registered = true;
    }
    pen_overlay = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
      L"ecps_pen_overlay", L"", WS_POPUP, at.x, at.y, size.x, size.y, nullptr, nullptr, instance, nullptr);
    if (!pen_overlay) {
      pen_overlay_failed = true;
      return false;
    }
    // without it the lines would be in the share as well, and the viewers would see them twice
    if (!SetWindowDisplayAffinity(pen_overlay, 0x11 /* WDA_EXCLUDEFROMCAPTURE */)) {
      fan::print("drawings on the screen: this Windows can't keep a window out of the capture, they show only in the preview");
      pen_overlay_destroy();
      pen_overlay_failed = true;
      return false;
    }
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = size.x;
    info.bmiHeader.biHeight = -size.y;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    HDC screen = GetDC(nullptr);
    pen_overlay_dc = CreateCompatibleDC(screen);
    ReleaseDC(nullptr, screen);
    void* bits = nullptr;
    pen_overlay_bitmap = pen_overlay_dc ? CreateDIBSection(pen_overlay_dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
    if (!pen_overlay_bitmap || !bits) {
      pen_overlay_destroy();
      pen_overlay_failed = true;
      return false;
    }
    pen_overlay_old = SelectObject(pen_overlay_dc, pen_overlay_bitmap);
    pen_overlay_pixels = (std::uint32_t*)bits;
    std::memset(pen_overlay_pixels, 0, (std::size_t)size.x * size.y * 4);
    pen_overlay_size = size;
    pen_overlay_at = at;
    pen_overlay_full = true;
    return true;
  }

  // a round-ended line, anti-aliased, into the premultiplied bitmap. Where lines cross the stronger one stays
  void pen_overlay_segment(fan::vec2 a, fan::vec2 b, f32_t radius, std::uint32_t color, f32_t alpha, RECT& box) {
    int w = pen_overlay_size.x;
    int h = pen_overlay_size.y;
    int x0 = std::max(0, (int)std::floor(std::min(a.x, b.x) - radius - 1.f));
    int y0 = std::max(0, (int)std::floor(std::min(a.y, b.y) - radius - 1.f));
    int x1 = std::min(w - 1, (int)std::ceil(std::max(a.x, b.x) + radius + 1.f));
    int y1 = std::min(h - 1, (int)std::ceil(std::max(a.y, b.y) + radius + 1.f));
    if (x0 > x1 || y0 > y1) {
      return;
    }
    box.left = std::min<LONG>(box.left, x0);
    box.top = std::min<LONG>(box.top, y0);
    box.right = std::max<LONG>(box.right, x1 + 1);
    box.bottom = std::max<LONG>(box.bottom, y1 + 1);
    f32_t red = (f32_t)(color & 0xffu);
    f32_t green = (f32_t)((color >> 8) & 0xffu);
    f32_t blue = (f32_t)((color >> 16) & 0xffu);
    f32_t strength = ((color >> 24) & 0xffu) / 255.f * alpha;
    fan::vec2 d = b - a;
    f32_t length2 = d.x * d.x + d.y * d.y;
    for (int y = y0; y <= y1; ++y) {
      std::uint32_t* row = pen_overlay_pixels + (std::size_t)y * w;
      f32_t py = y + 0.5f;
      for (int x = x0; x <= x1; ++x) {
        f32_t px = x + 0.5f;
        f32_t t = length2 > 0.f ? std::clamp(((px - a.x) * d.x + (py - a.y) * d.y) / length2, 0.f, 1.f) : 0.f;
        f32_t ex = px - (a.x + t * d.x);
        f32_t ey = py - (a.y + t * d.y);
        f32_t cover = std::clamp(radius + 0.5f - std::sqrt(ex * ex + ey * ey), 0.f, 1.f);
        if (cover <= 0.f) {
          continue;
        }
        f32_t A = cover * strength;
        std::uint32_t a8 = (std::uint32_t)(A * 255.f + 0.5f);
        if (a8 <= (row[x] >> 24)) {
          continue;
        }
        row[x] = (a8 << 24) | ((std::uint32_t)(red * A + 0.5f) << 16) | ((std::uint32_t)(green * A + 0.5f) << 8) |
          (std::uint32_t)(blue * A + 0.5f);
      }
    }
  }

  void update_pen_overlay() {
    auto* rt = get_render_thread();
    std::vector<ecps_backend_t::draw_stroke_t> strokes;
    if (draw_overlay && !pen_overlay_failed && rt && ecps_backend.is_streaming_to_any_channel() && !stream_settings.share_camera) {
      strokes = ecps_backend.draw_strokes_of((std::uint32_t)ecps_backend.session_id.i);
    }
    if (strokes.empty()) {
      pen_overlay_hide();
      if (!draw_overlay && pen_overlay) {
        pen_overlay_destroy();
      }
      return;
    }
    auto& geometry = rt->screen_encoder.mdscr.Geometry;
    fan::vec2i size(geometry.Resolution.x, geometry.Resolution.y);
    fan::vec2i origin = rt->screen_encoder.mdscr.desktop_origin;
    if (size.x <= 0 || size.y <= 0) {
      pen_overlay_hide();
      return;
    }
    std::int64_t now_ms = ecps_backend_t::draw_now_ms();
    bool fading = std::any_of(strokes.begin(), strokes.end(), [&](const auto& stroke) { return ecps_backend_t::draw_alpha(stroke, now_ms) < 1.f; });
    std::uint64_t revision = ecps_backend.draw_revision.load();
    auto now = std::chrono::steady_clock::now();
    if (revision == pen_overlay_revision && (!fading || now - pen_overlay_drawn_at < std::chrono::milliseconds(33))) {
      return;
    }
    if (!pen_overlay_create(origin, size)) {
      return;
    }
    pen_overlay_revision = revision;
    pen_overlay_drawn_at = now;

    RECT old = pen_overlay_dirty;
    for (LONG y = old.top; y < old.bottom; ++y) {
      std::memset(pen_overlay_pixels + (std::size_t)y * size.x + old.left, 0, (std::size_t)(old.right - old.left) * 4);
    }
    RECT box{ size.x, size.y, 0, 0 };
    f32_t scale = size.y / 1080.f;
    for (const auto& stroke : strokes) {
      f32_t alpha = ecps_backend_t::draw_alpha(stroke, now_ms);
      f32_t radius = std::max(1.f, stroke.width * scale * 0.5f);
      for (const auto& part : stroke.parts) {
        for (std::size_t i = 0; i < part.size(); ++i) {
          fan::vec2 a(part[i].x * size.x, part[i].y * size.y);
          fan::vec2 b = i + 1 < part.size() ? fan::vec2(part[i + 1].x * size.x, part[i + 1].y * size.y) : a;
          if (i + 1 < part.size() || part.size() == 1) {
            pen_overlay_segment(a, b, radius, stroke.color, alpha, box);
          }
        }
      }
    }
    if (box.right <= box.left) {
      box = { 0, 0, 0, 0 };
    }
    pen_overlay_dirty = box;

    RECT dirty{ std::min(old.left, box.left), std::min(old.top, box.top), std::max(old.right, box.right), std::max(old.bottom, box.bottom) };
    if (old.right <= old.left) {
      dirty = box;
    }
    else if (box.right <= box.left) {
      dirty = old;
    }
    POINT destination{ origin.x, origin.y };
    POINT source{ 0, 0 };
    SIZE extent{ size.x, size.y };
    BLENDFUNCTION blend{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    UPDATELAYEREDWINDOWINFO update{};
    update.cbSize = sizeof(update);
    update.pptDst = &destination;
    update.psize = &extent;
    update.hdcSrc = pen_overlay_dc;
    update.pptSrc = &source;
    update.pblend = &blend;
    update.dwFlags = ULW_ALPHA;
    update.prcDirty = pen_overlay_full || dirty.right <= dirty.left ? nullptr : &dirty;
    UpdateLayeredWindowIndirect(pen_overlay, &update);
    pen_overlay_full = false;
    if (!pen_overlay_shown) {
      SetWindowPos(pen_overlay, HWND_TOPMOST, origin.x, origin.y, size.x, size.y, SWP_NOACTIVATE | SWP_SHOWWINDOW);
      pen_overlay_shown = true;
    }
  }
#else
  void update_pen_overlay() {}
#endif
