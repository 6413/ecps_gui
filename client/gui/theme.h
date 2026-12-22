// Part of ecps_gui_t, included inside the struct by gui.h: the colours and the settings panel building blocks.

  // ---- the backdrop ----------------------------------------------------------------------------------------
  // A deep blue behind everything, with large soft glows that drift and swell slowly; the panels are see-through
  // so it shows through them like glass. Nothing of it is drawn over the stream picture

  fan::graphics::image_t glow_image;
  std::vector<std::uint8_t> glow_pixels;
  std::chrono::steady_clock::time_point backdrop_started = std::chrono::steady_clock::now();
  // where the stream picture was drawn last frame, the glows leave it alone
  bool picture_shown = false;
  fan::vec2 picture_min, picture_max;
  // the stream view's area, black behind the picture
  bool stream_area_shown = false;
  fan::vec2 stream_area_min, stream_area_max;
  // a second place the background leaves out: your own preview, when the background shows beside the picture
  bool stream_hole2_shown = false;
  fan::vec2 stream_hole2_min, stream_hole2_max;
  // the background beside the stream picture instead of black bars (saved with the theme)
  bool stream_bars_backdrop = false;
  // the window is cleared to black while the stream view is up (render_backdrop)
  bool backdrop_black = false;

  // ---- a picture behind the panels ---------------------------------------------------------------------------
  // A static picture (png, jpg, webp) fills the window under the drifting lights. The path and the dimming are
  // saved with the theme; the texture is made the first time it is drawn and whenever the path changes
  std::string background_image;
  f32_t background_image_dim = 0.35f;
  // an outline around all light text, readable over a bright picture or video
  bool text_outline = false;
  // the outline as a soft shadow down right instead of a ring
  bool text_outline_shadow = false;
  // The picture's colours are as it looks (sRGB). With a renderer whose screen takes linear colour (Vulkan), a plain
  // texture was taken as linear and brightened once more on the way out: washed out, whitish. An sRGB texture is
  // turned back to linear when it is read, the picture comes out as in the file
  fan::graphics::image_load_properties_t background_image_properties() const {
    auto properties = smooth_image();
    if (backdrop_linear) {
      properties.format = fan::graphics::image_format_e::r8g8b8a8_srgb;
    }
    return properties;
  }
  // the ready backgrounds: always an sRGB texture. In a linear one their dark gradients were stored in steps of
  // 1/255 of linear light, which show as bands (three shades apart) once stretched over the window
  fan::graphics::image_load_properties_t builtin_background_properties() const {
    auto properties = smooth_image();
    properties.format = fan::graphics::image_format_e::r8g8b8a8_srgb;
    return properties;
  }
  fan::graphics::image_t background_image_texture;
  std::string background_image_loaded;
  // the loaded picture is the blurred one of the Lantern look
  // the blur the loaded picture was made with (-1 none loaded yet)
  f32_t background_image_blur_loaded = -1.f;
  // how soft the background picture is, 0 sharp to 1 frosted glass; below 0: not picked, the theme's own (the
  // Lantern look blurs fully, the others not)
  f32_t background_blur = -1.f;
  f32_t background_blur_amount() const {
    return background_blur >= 0.f ? background_blur : (lantern_style ? 1.f : 0.f);
  }
  bool background_image_failed = false;
  // a GIF plays its frames into the same texture, one at a time
  bool background_animated = false;
  std::vector<fan::image::owned_t> background_frames;
  std::vector<int> background_frame_delays_ms;
  std::size_t background_frame_index = 0;
  std::chrono::steady_clock::time_point background_frame_at;

  // MP4/WebM/MKV backgrounds. A worker thread decodes a few frames ahead (a 4K 60 fps frame takes too long to
  // decode on the render thread, the whole window would stutter); the render thread only uploads the one that is due
  struct background_video_t {
    fan::mp4_demuxer_t demuxer;
    fan::graphics::libav_decoder_t decoder;
    std::vector<std::uint8_t> packet;
    std::vector<fan::graphics::libav_decoder_t::decode_result_t> frames;
    std::string codec_name;
    fan::vec2ui target_size;
    f32_t fps = 30.f;
    // over 60 fps every n-th frame is shown, the video keeps its speed
    int frame_step = 1;
    std::int64_t packet_pts = 0;
    std::chrono::steady_clock::time_point next_frame;

    // A frame as the decoder gives it (NV12, yuv420p, yuv444p: planes, turned into colours by the GPU when drawn), or
    // as RGBA for the formats the shader doesn't take (10 bit): format undefined, the pixels in pixels
    struct rgba_frame_t {
      std::vector<std::uint8_t> pixels;
      fan::vec2ui size;
      std::array<std::vector<std::uint8_t>, 3> planes;
      std::uint32_t stride = 0;
      std::uint8_t format = fan::graphics::image_format_e::undefined;
    };
    // frames come as YUV planes until one comes in a format the shader can't show, RGBA from then on
    bool yuv = true;
    std::thread worker;
    std::mutex mutex;
    std::condition_variable wake;
    std::deque<rgba_frame_t> ready;
    bool stop = false;
    bool failed = false;

    // the next frame as RGBA (looping at the end), false when the file gives nothing
    bool decode_next(rgba_frame_t& out);
    void start_worker();
    ~background_video_t() {
      {
        std::lock_guard<std::mutex> lock(mutex);
        stop = true;
      }
      wake.notify_all();
      if (worker.joinable()) {
        worker.join();
      }
      decoder.close();
      demuxer.close();
    }
  };
  std::unique_ptr<background_video_t> background_video;
  // The video background as a picture the engine draws under the whole gui, from the decoder's YUV planes (the
  // stream's own way): no RGBA conversion on the CPU and a third of the upload. Its own view covers the window
  fan::graphics::render_view_t background_view;
  bool background_view_made = false;
  fan::graphics::universal_image_renderer_t background_shape;
  bool background_shape_made = false;
  bool background_shape_has_frame = false;
  fan::vec2ui background_shape_size;
  std::uint32_t background_shape_stride = 0;
  // the gui frame it was last placed in; not placed in a frame (full screen stream, no backdrop drawn): hidden
  std::uint64_t background_shape_frame = 0;
  std::uint64_t theme_frame = 0;
  bool has_background_picture() const {
    return background_image_texture.valid() || background_shape_has_frame;
  }
  void hide_background_shape() {
    if (background_shape_made) {
      background_shape.set_size(fan::vec2(0, 0));
    }
  }
  // The file picker answers on the main thread, the background lives on the render thread: loading it there freed
  // the playing video's decoder while this thread was decoding with it (a crash on picking an MP4). The path waits
  // here and the render thread takes it on its next frame
  std::mutex picked_background_mutex;
  std::string picked_background;
  bool background_was_picked = false;

  void refresh_background_image();
  void load_gif_background(const std::string& path);
  void show_background_frame(std::size_t index);
  void load_video_background(const std::string& path);
  void upload_background_frame(const background_video_t::rgba_frame_t& frame);
  void draw_background_image();

  // ---- the colours the user picks ---------------------------------------------------------------------------
  // A theme is one accent colour and a few sliders: the dark colour behind the panels, the soft lights of the
  // backdrop and the buttons' blues all follow the accent, so nothing else has to be picked. The accent is in the
  // gui's own colour space (what the colour picker shows is what the buttons look like). The fields are shared with
  // the web gui (theme_shared.h)
  using theme_t = ecps_theme::theme_t;
  theme_t theme;
  // themes the user saved, alongside the built-in presets; kept in config.json under saved_themes
  struct saved_theme_t {
    std::string name;
    theme_t value;
    fan::json to_json() const {
      fan::json j = fan::json::object();
      j["name"] = name;
      fan::json accent = fan::json::array();
      accent.push_back((double)value.accent.r);
      accent.push_back((double)value.accent.g);
      accent.push_back((double)value.accent.b);
      j["accent"] = accent;
      fan::json background = fan::json::array();
      background.push_back((double)value.background.r);
      background.push_back((double)value.background.g);
      background.push_back((double)value.background.b);
      j["background"] = background;
      j["background_brightness"] = value.background_brightness;
      j["panel_opacity"] = value.panel_opacity;
      j["glow"] = value.glow;
      j["contrast"] = value.contrast;
      j["style"] = value.style;
      return j;
    }
    static saved_theme_t from_json(const fan::json& j) {
      saved_theme_t out;
      out.name = j.value("name", std::string("Theme"));
      auto read_color = [](const fan::json& a, fan::color& c) {
        if (a.is_array() && a.size() == 3) {
          c = fan::color(std::clamp((f32_t)a[0].get<double>(), 0.f, 1.f),
            std::clamp((f32_t)a[1].get<double>(), 0.f, 1.f), std::clamp((f32_t)a[2].get<double>(), 0.f, 1.f), 1.f);
        }
      };
      if (j.contains("accent")) read_color(j["accent"], out.value.accent);
      if (j.contains("background")) read_color(j["background"], out.value.background);
      out.value.background_brightness = std::clamp((f32_t)j.value("background_brightness", 0.14), 0.02f, 0.4f);
      out.value.panel_opacity = std::clamp((f32_t)j.value("panel_opacity", 0.72), 0.3f, 1.f);
      out.value.glow = std::clamp((f32_t)j.value("glow", 1.0), 0.f, 1.5f);
      out.value.contrast = std::clamp((f32_t)j.value("contrast", 0.0), 0.f, 1.f);
      out.value.style = std::clamp(j.value("style", 0), 0, 1);
      return out;
    }
  };
  std::vector<saved_theme_t> saved_themes;
  std::string theme_name_input;
  bool backdrop_linear = true;
  bool theme_dirty = false;

  struct theme_preset_t {
    const char* name;
    theme_t value;
  };
  static const std::vector<theme_preset_t>& theme_presets() {
    // colours as they look on screen, taken into the gui's space
    auto lin = [](f32_t r, f32_t g, f32_t b) { return fan::color(std::pow(r, 2.2f), std::pow(g, 2.2f), std::pow(b, 2.2f), 1.f); };
    // a preset's backdrop has the accent's hue, as many of the colours did before they were picked separately
    auto make = [](fan::color accent, f32_t brightness, f32_t tint, f32_t opacity, f32_t glow, f32_t contrast = 0.f) {
      f32_t h, s, v;
      theme_rgb_to_hsv(std::pow(accent.r, 1.f / 2.2f), std::pow(accent.g, 1.f / 2.2f), std::pow(accent.b, 1.f / 2.2f), h, s, v);
      fan::color shown = theme_hsv_to_rgb(h, tint, 1.f);
      theme_t t;
      t.accent = accent;
      t.background = fan::color(std::pow(shown.r, 2.2f), std::pow(shown.g, 2.2f), std::pow(shown.b, 2.2f), 1.f);
      t.background_brightness = brightness;
      t.panel_opacity = opacity;
      t.glow = glow;
      t.contrast = contrast;
      return t;
    };
    static const std::vector<theme_preset_t> list = {
      {"Blue", make(fan::color(0.1f, 0.35f, 1.f, 1.f), 0.14f, 0.64f, 0.72f, 1.f)},
      {"Violet", make(lin(0.62f, 0.45f, 1.f), 0.15f, 0.60f, 0.72f, 1.f)},
      {"Emerald", make(lin(0.30f, 0.85f, 0.55f), 0.11f, 0.55f, 0.72f, 1.f)},
      {"Crimson", make(lin(1.f, 0.38f, 0.42f), 0.14f, 0.60f, 0.72f, 1.f)},
      {"Amber", make(lin(1.f, 0.72f, 0.28f), 0.13f, 0.55f, 0.72f, 1.f)},
      {"Graphite", make(lin(0.75f, 0.78f, 0.85f), 0.09f, 0.12f, 0.80f, 0.5f)},
      // near black, no colour and no lights, solid panels
      {"Dark", make(lin(0.62f, 0.66f, 0.74f), 0.03f, 0.f, 1.f, 0.f)},
      // black, yellow and white: everything solid and outlined, for reading it easily
      {"High contrast", make(lin(1.f, 0.86f, 0.f), 0.02f, 0.f, 1.f, 0.f, 1.f)},
      // charcoal glass like the Lantern launcher: grey panels with thin light edges, a light grey pill for what is
      // chosen, blue switches, Segoe UI
      {"Lantern", [&] {
        // a cool blue-grey backdrop, lighter than the panels, so they stand out as dark glass over it. Panels mostly
        // solid as Lantern's: the glass feel comes from the soft backdrop in the gaps around them
        theme_t t = make(lin(0.04f, 0.47f, 0.9f), 0.1f, 0.22f, 0.88f, 0.45f);
        t.style = 1;
        return t;
      }()},
    };
    return list;
  }

  static void theme_rgb_to_hsv(f32_t r, f32_t g, f32_t b, f32_t& h, f32_t& s, f32_t& v) {
    f32_t hi = std::max({r, g, b});
    f32_t lo = std::min({r, g, b});
    f32_t d = hi - lo;
    v = hi;
    s = hi <= 0.f ? 0.f : d / hi;
    if (d <= 0.f) {
      h = 0.f;
    }
    else if (hi == r) {
      h = std::fmod((g - b) / d, 6.f);
    }
    else if (hi == g) {
      h = (b - r) / d + 2.f;
    }
    else {
      h = (r - g) / d + 4.f;
    }
    h /= 6.f;
    if (h < 0.f) {
      h += 1.f;
    }
  }
  static fan::color theme_hsv_to_rgb(f32_t h, f32_t s, f32_t v, f32_t a = 1.f) {
    h = h - std::floor(h);
    f32_t c = v * s;
    f32_t x = c * (1.f - std::fabs(std::fmod(h * 6.f, 2.f) - 1.f));
    f32_t m = v - c;
    f32_t r = 0, g = 0, b = 0;
    int sector = (int)(h * 6.f) % 6;
    switch (sector) {
      case 0: r = c; g = x; break;
      case 1: r = x; g = c; break;
      case 2: g = c; b = x; break;
      case 3: g = x; b = c; break;
      case 4: r = x; b = c; break;
      default: r = c; b = x; break;
    }
    return fan::color(r + m, g + m, b + m, a);
  }
  // the backdrop colour as it looks on screen, hue and all, for colours that follow it
  f32_t theme_hue() const {
    f32_t h, s, v;
    theme_rgb_to_hsv(std::pow(theme.background.r, 1.f / 2.2f), std::pow(theme.background.g, 1.f / 2.2f), std::pow(theme.background.b, 1.f / 2.2f), h, s, v);
    return h;
  }
  // how colourful the backdrop colour is, 0 for black, white and grays: those have no hue, so nothing may follow it
  f32_t theme_saturation() const {
    f32_t h, s, v;
    theme_rgb_to_hsv(std::pow(theme.background.r, 1.f / 2.2f), std::pow(theme.background.g, 1.f / 2.2f), std::pow(theme.background.b, 1.f / 2.2f), h, s, v);
    return s;
  }
  // the backdrop's colour as it looks on screen
  fan::color theme_background_display() const {
    return theme_hsv_to_rgb(theme_hue(), theme_saturation(), std::clamp(theme.background_brightness, 0.f, 1.f));
  }
  void apply_backdrop_color();

  // after the theme changed: what draws with fixed numbers has to be told
  void apply_theme();
  // the Lantern look brings its fonts (Segoe UI, Lucida Console) where the system has them; leaving it puts back the
  // engine's own, unless other fonts were picked meanwhile
  void apply_theme_fonts();
  // a chosen button in a row of choices (codec, GPU or CPU): pushes two colours, and for the Lantern look the text
  // colour too. Returns how many to pop

  // the tab bars of docked windows, the title bars and the menu bar are drawn outside push_theme(), with the
  // style's own colours, so these are set there too
  void apply_global_colors();

  void save_theme();

  void save_saved_themes();

  void load_saved_themes(const fan::json& saved);


  void load_theme(const fan::json& saved);


  static std::uint32_t theme_pack(const fan::color& c) {
    auto byte = [](f32_t v) { return (std::uint32_t)std::lround(std::clamp(v, 0.f, 1.f) * 255.f); };
    return 0xff000000u | (byte(c.b) << 16) | (byte(c.g) << 8) | byte(c.r);
  }

  // ---- Ctrl + and Ctrl - make the text bigger and smaller, Ctrl 0 back to normal -------------------------------
  // Saved as fan's Text size (Graphics settings), the same value its slider changes
  int font_keys_held = 0;
  void handle_font_keys() {
    auto& window = engine.window;
    bool ctrl = window.is_key_down(fan::key_left_control) || window.is_key_down(fan::key_right_control);
    int keys = 0;
    if (ctrl) {
#if defined(_WIN32)
      // the layout's own + and - keys (a Finnish + is where a US - is), and the keypad's
      auto down = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; };
      keys |= (down(VK_OEM_PLUS) || down(VK_ADD)) ? 1 : 0;
      keys |= (down(VK_OEM_MINUS) || down(VK_SUBTRACT)) ? 2 : 0;
      keys |= (down('0') || down(VK_NUMPAD0)) ? 4 : 0;
#else
      // GLFW key codes are physical US-layout positions, so on a Finnish keyboard the key labelled + arrives as
      // GLFW_KEY_MINUS and the one labelled - as GLFW_KEY_SLASH. Ask GLFW for the symbol under the active layout
      // instead of assuming the US positions.
      bool plus = window.is_key_down(fan::key_numpad_add);
      bool minus = window.is_key_down(fan::key_numpad_subtract);
      for (int key = fan::key_space; key <= fan::key_grave_accent; ++key) {
        if (!window.is_key_down(key)) {
          continue;
        }
        const char* symbol = fan::get_key_symbol(key);
        if (!symbol || symbol[0] == '\0' || symbol[1] != '\0') {
          continue;
        }
        if (symbol[0] == '+' || symbol[0] == '=') {
          plus = true;
        }
        else if (symbol[0] == '-' || symbol[0] == '_') {
          minus = true;
        }
      }
      keys |= plus ? 1 : 0;
      keys |= minus ? 2 : 0;
      keys |= (window.is_key_down(fan::key_0) || window.is_key_down(fan::key_numpad_0)) ? 4 : 0;
#endif
    }
    int pressed = keys & ~font_keys_held;
    font_keys_held = keys;
    if (!pressed) {
      return;
    }
    f32_t scale = gui::get_font_scale();
    if (pressed & 1) {
      scale += 0.1f;
    }
    if (pressed & 2) {
      scale -= 0.1f;
    }
    if (pressed & 4) {
      scale = 1.f;
    }
    // the range fan's Text size slider allows
    scale = std::clamp(std::round(scale * 10.f) / 10.f, 0.5f, 3.f);
    gui::set_font_scale(scale);
    if (auto* settings = fan_settings_menu()) {
      settings->config.interface_.font_scale = scale;
      settings->mark_dirty();
    }
  }

  // the Theme tab of the settings panel: a few ready-made themes, and the accent and four sliders to make one
  void render_theme_tab();

  // the language of the interface, a code from fan::i18n::languages. Empty: the system's, when there is a table for it
  std::string ui_language;
  // adds the client's string tables (once) and switches fan's text and the client's to ui_language
  void apply_ui_language();
  void render_language_row();


  void setup_backdrop();


  // drawn into the full-window background window, before the main window
  void render_backdrop();


  // ---- the theme -------------------------------------------------------------------------------------------
  // Pushed around the main window, so every panel, popup and control in it shares it. Dark fields and buttons,
  // blue where something is chosen or used. (The gui is drawn in linear colour and shown through sRGB: small
  // numbers here look much lighter on screen)
  int theme_colors_pushed = 0;
  int theme_vars_pushed = 0;

  void push_theme();


  void pop_theme();


  // ---- the share preview's size ------------------------------------------------------------------------------
  // a part of the panel's width, changed with the handle at the picture's lower right corner and kept in the config
  f32_t preview_fraction = 1.f;
  bool preview_resizing = false;

  // with_drawings: the lines viewers draw on this client's own shared screen go over it
  void draw_resizable_preview(fan::graphics::image_t image, fan::vec2 image_size, bool with_drawings = false);


  // ---- building blocks of the settings panel ---------------------------------------------------------------
  // (the gui is drawn in linear colour and shown through sRGB: small numbers here look much lighter on screen)

  // the accent for what is drawn by hand: a clear blue until the theme says otherwise (apply_theme)
  inline static std::uint32_t accent_u32 = 0xffff5919u;
  inline static std::uint32_t accent_hover_u32 = 0xffff7a33u;
  // the strip behind the top bar, from the backdrop's colour
  inline static std::uint32_t bar_u32 = 0xc80c0402u;
  // the Lantern look is chosen (theme_t::style 1): for the static helpers that draw by themselves
  inline static bool lantern_style = false;
  // a small tag beside a name (yours, host): the accent faded, in the Lantern look a dark chip with light text
  // tabs without a box: the open one white with a line in the accent under it, the others dim. push before
  // begin_tab_bar and before each begin_tab_item, pop right after each
  static int push_flat_tab(bool open) {
    fan::color clear(0.f, 0.f, 0.f, 0.f);
    fan::color hover(1.f, 1.f, 1.f, 0.05f);
    gui::push_style_color(gui::col_tab, clear);
    gui::push_style_color(gui::col_tab_hovered, hover);
    gui::push_style_color(gui::col_tab_selected, clear);
    gui::push_style_color(gui::col_tab_selected_overline, clear);
    gui::push_style_color(gui::col_tab_dimmed, clear);
    gui::push_style_color(gui::col_tab_dimmed_selected, clear);
    gui::push_style_color(gui::col_text, open ? fan::color(1.f, 1.f, 1.f, 1.f) : fan::color(0.36f, 0.36f, 0.38f, 1.f));
    return 7;
  }
  // a search box: a magnifying glass, and what it searches while it is empty. True while it is typed in
  static bool search_field(const char* id, std::string* text, const char* hint) {
    f32_t font = gui::get_font_size();
    fan::vec2 at = gui::get_cursor_screen_pos();
    fan::vec2 padding(font * 1.75f, gui::get_style().FramePadding.y);
    gui::push_style_var(gui::style_var_frame_padding, padding);
    gui::input_text(id, text);
    gui::pop_style_var();
    bool active = gui::is_item_active();
    auto* list = gui::get_window_draw_list();
    std::uint32_t dim = gui::get_color_u32(gui::col_text_disabled);
    std::uint32_t ink = active ? gui::get_color_u32(gui::col_text) : dim;
    fan::vec2 c = at + fan::vec2(font * 0.9f, padding.y + font * 0.46f);
    f32_t r = font * 0.28f;
    f32_t thick = std::max(1.5f, font * 0.08f);
    list->AddCircle(c, r, ink, 20, thick);
    list->AddLine(c + fan::vec2(r * 0.75f), c + fan::vec2(r * 1.75f), ink, thick);
    if (text->empty() && !active) {
      list->AddText(at + padding, dim, hint);
    }
    return active;
  }
  // a short accent line under an icon button: what it opens is open
  static void active_mark(fan::vec2 min, fan::vec2 max) {
    f32_t half = (max.x - min.x) * 0.16f;
    f32_t x = (min.x + max.x) * 0.5f;
    gui::get_window_draw_list()->AddRectFilled(fan::vec2(x - half, max.y - 2.f), fan::vec2(x + half, max.y + 1.f),
      gui::with_style_alpha(gui::widget_palette.accent_hover), 1.5f);
  }
  // the accent to fill something with: a light accent is made darker until white words on it read well
  static fan::color accent_fill() {
    fan::color c = gui::palette_color(gui::widget_palette.accent);
    f32_t light = c.r * 0.2126f + c.g * 0.7152f + c.b * 0.0722f;
    f32_t scale = light > 0.17f ? 0.17f / light : 1.f;
    return fan::color(c.r * scale, c.g * scale, c.b * scale, 1.f);
  }
  static bool filled_button(const char* label, fan::color c, fan::vec2 size) {
    gui::push_style_color(gui::col_button, c);
    gui::push_style_color(gui::col_button_hovered, fan::color(c.r * 0.8f, c.g * 0.8f, c.b * 0.8f, 1.f));
    gui::push_style_color(gui::col_button_active, fan::color(c.r * 0.6f, c.g * 0.6f, c.b * 0.6f, 1.f));
    gui::push_style_color(gui::col_text, fan::color(1.f, 1.f, 1.f, 1.f));
    bool clicked = gui::button(label, size);
    gui::pop_style_color(4);
    return clicked;
  }
  // the one button of a dialog that goes on: filled in the accent
  static bool primary_button(const char* label, fan::vec2 size = 0) {
    return filled_button(label, accent_fill(), size);
  }
  // one that can't be taken back, or hands something out: red
  static bool danger_button(const char* label, fan::vec2 size = 0) {
    return filled_button(label, fan::color(0.45f, 0.035f, 0.035f, 1.f), size);
  }
  static void tab_underline(fan::vec2 min, fan::vec2 max) {
    f32_t inset = std::min(gui::get_font_size() * 0.35f, (max.x - min.x) * 0.25f);
    f32_t thick = std::max(2.f, std::round(gui::get_font_size() * 0.1f));
    gui::get_window_draw_list()->AddRectFilled(fan::vec2(min.x + inset, max.y - thick), fan::vec2(max.x - inset, max.y),
      gui::widget_palette.accent_hover, thick * 0.5f);
  }
  static std::uint32_t badge_fill() {
    return lantern_style ? 0xe0161616u : (0x50u << 24) | (accent_u32 & 0x00ffffffu);
  }
  // the Lantern look's panel glass, drawn here and only here: ImGui's child colour is clear in that look. As the
  // child colour, every panel inside a panel (the users list in the channel panel, a log box) laid its veil over
  // the one around it and the picture behind showed less and less
  inline static std::uint32_t lantern_panel_u32 = 0;
  // the Lantern look's glass on a panel: its see-through colour, its edge, a brighter top edge. Called right after the panel's begin_child, so it lies over the panel's colour and under
  // what the panel holds. The gui's colours are linear: a little white goes a long way over dark
  static void glass_sheen() {
    if (!lantern_style) {
      return;
    }
    auto* list = gui::get_window_draw_list();
    fan::vec2 pos = gui::get_window_pos();
    fan::vec2 size = gui::get_window_size();
    if (size.x < 8.f || size.y < 8.f) {
      return;
    }
    f32_t round = std::min(gui::get_style().ChildRounding, std::min(size.x, size.y) * 0.5f);
    list->PushClipRect(pos, pos + size, false);
    // the glass itself, then the edge again (ImGui drew it before this, under the glass)
    list->AddRectFilled(pos, pos + size, lantern_panel_u32, round);
    list->AddRect(pos, pos + size, gui::get_color_u32(gui::col_border), round, 0, 1.f);
    f32_t fade = std::max(size.y * 0.35f, round + 4.f);
    // No light fading down the panel: a gradient that faint over a dark panel shows as bands, the window has 8 bits
    // per colour and nothing breaks the steps up (measured in screenshots: steps of 2-3 shades every 10-30 pixels).
    // Only a thin second line under the edge, so the edge reads as a bevel of glass
    (void)fade;
    list->PathArcTo(pos + fan::vec2(round, round + 1.f), round - 0.5f, 3.14159265f, 3.14159265f * 1.5f);
    list->PathArcTo(pos + fan::vec2(size.x - round, round + 1.f), round - 0.5f, 3.14159265f * 1.5f, 3.14159265f * 2.f);
    list->PathStroke(0x0cffffffu, 0, 1.f);
    // the lit top edge, along the rounded corners
    list->PathArcTo(pos + fan::vec2(round, round), round - 0.5f, 3.14159265f, 3.14159265f * 1.5f);
    list->PathArcTo(pos + fan::vec2(size.x - round, round), round - 0.5f, 3.14159265f * 1.5f, 3.14159265f * 2.f);
    list->PathStroke(0x2effffffu, 0, 1.f);
    list->PopClipRect();
  }
  static std::uint32_t badge_ink() {
    return lantern_style ? 0xffc8c8c8u : accent_hover_u32;
  }
  // the accent for the places that draw with a fixed number: the same colour with another alpha, or darker
  static std::uint32_t accent_alpha(std::uint32_t color, std::uint32_t alpha) {
    return (alpha << 24) | (color & 0x00ffffffu);
  }
  static std::uint32_t accent_scaled(f32_t scale, std::uint32_t alpha = 0xff) {
    auto part = [&](int shift) { return (std::uint32_t)std::clamp((int)std::lround(((accent_u32 >> shift) & 0xff) * scale), 0, 255); };
    return (alpha << 24) | (part(16) << 16) | (part(8) << 8) | part(0);
  }

  // settings rhythm: a 4 pt half-step scaled with the text, on an 8 pt-like grid (4/8/12/16/24/32)
  static f32_t settings_unit() {
    return std::max(4.f, std::round(gui::get_font_size() * 0.25f));
  }
  static f32_t settings_space(f32_t steps) {
    return settings_unit() * steps;
  }

  // a settings section header: an icon in a tinted square, its name, and a line out to the edge
  static void settings_section_icon(icon_e icon, const char* title) {
    if (gui::settings_filtering()) {
      return;
    }
    title = fan::tr(title);
    {
      // a faint line across, half way between the groups
      fan::vec2 line = gui::get_cursor_screen_pos() + fan::vec2(0.f, settings_space(1.f));
      gui::get_window_draw_list()->AddLine(line, line + fan::vec2(gui::get_content_region_avail().x, 0.f), 0x12ffffffu, 1.f);
    }
    gui::dummy(fan::vec2(0, settings_space(2.f)));
    if (lantern_style) {
      // Lantern: just the name, small and grey, like a sidebar's group title
      f32_t size = gui::get_font_size() * 0.8f;
      fan::vec2 at = gui::get_cursor_screen_pos();
      gui::get_window_draw_list()->AddText(gui::get_font(), size, at, 0xff8c8c8cu, title);
      gui::dummy(fan::vec2(0, size + settings_space(0.5f)));
      return;
    }
    f32_t box = gui::get_frame_height() * 0.9f;
    fan::vec2 at = gui::get_cursor_screen_pos();
    auto* list = gui::get_window_draw_list();
    list->AddRectFilled(at, at + fan::vec2(box, box), accent_scaled(0.24f, 0x70), 5.f);
    draw_icon(list, icon, at + fan::vec2(box, box) * 0.5f, box * 0.62f, accent_u32);
    f32_t text_x = at.x + box + 10.f;
    list->AddText(fan::vec2(text_x, at.y + (box - gui::get_font_size()) * 0.5f),
      gui::widget_palette.accent_text, title);
    f32_t line_x = text_x + gui::calc_text_size(title).x + 10.f;
    f32_t right = at.x + gui::get_content_region_avail().x;
    if (right > line_x + 4.f) {
      f32_t y = at.y + box * 0.5f;
      list->AddLine(fan::vec2(line_x, y), fan::vec2(right, y), accent_alpha(accent_u32, 0x40), 1.f);
    }
    gui::dummy(fan::vec2(0, box + settings_space(2.f)));
  }

  // a dim line of help under a control: smaller, indented, closer to its row than to the next
  static void settings_hint(const std::string& text_key) {
    if (gui::settings_filtering()) {
      return;
    }
    std::string text = fan::tr(text_key);
    // get_font_size is already the scaled size, get_font applies the scale again: undo it here or a text scale
    // above 1 makes every hint bigger than the row it belongs to
    gui::font_scope_t small(gui::get_font_size() * 0.9f / std::max(gui::get_font_scale(), 0.5f));
    // close under its row and in line with the labels, in the dim colour: a see-through one came out almost white
    gui::set_cursor_pos_y(gui::get_cursor_pos_y() - gui::get_style().ItemSpacing.y * 0.5f);
    gui::text_wrapped_disabled(text);
  }

  // an amber line for a choice with a catch, quieter than an error
  static void settings_warning(const std::string& text_key) {
    if (gui::settings_filtering()) {
      return;
    }
    std::string text = fan::tr(text_key);
    gui::font_scope_t small(gui::get_font_size() * 0.9f / std::max(gui::get_font_scale(), 0.5f));
    gui::set_cursor_pos_x(gui::get_cursor_pos_x() + 10.f);
    // the colour goes to text() itself: text(std::string) takes fan's overload that sets white, over a pushed colour
    fan::color warm(1.f, 0.6f, 0.2f, 1.f);
    gui::push_text_wrap_pos(0.f);
    gui::text(warm, text);
    gui::pop_text_wrap_pos();
    gui::dummy(fan::vec2(0, settings_space(1.f)));
  }

  // a part of the panel that folds away: an arrow and its name on a darker strip
  static bool settings_fold(const char* title, bool* open) {
    // searching: what is folded away is searched too, without its strip
    if (gui::settings_filtering()) {
      return true;
    }
    gui::dummy(fan::vec2(0, 2.f));
    f32_t height = gui::get_frame_height();
    f32_t width = gui::get_content_region_avail().x;
    fan::vec2 at = gui::get_cursor_screen_pos();
    gui::push_id(title);
    if (gui::invisible_button("##fold", fan::vec2(width, height))) {
      *open = !*open;
    }
    gui::pop_id();
    bool hovered = gui::is_item_hovered();
    auto* list = gui::get_window_draw_list();
    if (hovered) {
      list->AddRectFilled(at, at + fan::vec2(width, height), 0x0cffffffu, 6.f);
    }
    f32_t size = gui::get_font_size() * 0.3f;
    fan::vec2 center = at + fan::vec2(16.f, height * 0.5f);
    if (*open) {
      list->AddTriangleFilled(center + fan::vec2(-size, -size * 0.55f), center + fan::vec2(size, -size * 0.55f),
        center + fan::vec2(0, size * 0.75f), accent_u32);
    }
    else {
      list->AddTriangleFilled(center + fan::vec2(-size * 0.55f, -size), center + fan::vec2(-size * 0.55f, size),
        center + fan::vec2(size * 0.75f, 0), accent_u32);
    }
    list->AddText(at + fan::vec2(32.f, (height - gui::get_font_size()) * 0.5f), hovered ? gui::widget_palette.text_hot : gui::widget_palette.text, title);
    return *open;
  }
