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
  fan::graphics::image_load_properties_t background_image_properties() const;
  // the ready backgrounds: always an sRGB texture. In a linear one their dark gradients were stored in steps of
  // 1/255 of linear light, which show as bands (three shades apart) once stretched over the window
  fan::graphics::image_load_properties_t builtin_background_properties() const;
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
    // set by the worker once the file is open
    std::atomic<f32_t> fps = 30.f;
    // over 60 fps every n-th frame is shown, the video keeps its speed
    int frame_step = 1;
    std::int64_t packet_pts = 0;
    // the render thread's: when the next frame is due, and whether one was shown yet
    std::chrono::steady_clock::time_point next_frame;
    bool shown = false;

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
    // the worker gave up (under mutex). Before any frame: the file could not be loaded
    bool failed = false;

    // opens the file and the decoder, on the worker. display: the window's size, the pictures are made no bigger
    bool load(const std::string& path, fan::vec2 display);
    // waits until there is a first picture or none will come
    void wait_loaded();
    // the next frame as RGBA (looping at the end), false when the file gives nothing
    bool decode_next(rgba_frame_t& out);
    void start_worker(const std::string& path, fan::vec2 display);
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
  void hide_background_shape();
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
    fan::json to_json() const;
    static saved_theme_t from_json(const fan::json& j);
  };
  std::vector<saved_theme_t> saved_themes;
  std::string theme_name_input;
  // a theme file picked in the dialog, which runs on another thread
  std::mutex picked_theme_mutex;
  std::string picked_theme;
  // read from a file, with the name of one that is there already: what to do is asked
  std::optional<saved_theme_t> theme_asked;
  void export_theme(const saved_theme_t& entry);
  void take_picked_theme();
  void render_theme_asked();
  bool backdrop_linear = true;
  bool theme_dirty = false;

  struct theme_preset_t {
    const char* name;
    theme_t value;
  };
  static const std::vector<theme_preset_t>& theme_presets();

  static void theme_rgb_to_hsv(f32_t r, f32_t g, f32_t b, f32_t& h, f32_t& s, f32_t& v);
  static fan::color theme_hsv_to_rgb(f32_t h, f32_t s, f32_t v, f32_t a = 1.f);
  // the backdrop colour as it looks on screen, hue and all, for colours that follow it
  f32_t theme_hue() const;
  // how colourful the backdrop colour is, 0 for black, white and grays: those have no hue, so nothing may follow it
  f32_t theme_saturation() const;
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


  static std::uint32_t theme_pack(const fan::color& c);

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
  // the Lantern look's panel glass, drawn here and only here: ImGui's child colour is clear in that look. As the
  // child colour, every panel inside a panel (the users list in the channel panel, a log box) laid its veil over
  // the one around it and the picture behind showed less and less
  inline static std::uint32_t lantern_panel_u32 = 0;
  // the Lantern look's glass on a panel: its see-through colour, its edge, a brighter top edge. Called right after the panel's begin_child, so it lies over the panel's colour and under
  // what the panel holds. The gui's colours are linear: a little white goes a long way over dark
  // a panel attached to an edge of the window (side: 0 right, 1 bottom, 2 left): no rounded card, its glass goes to
  // the window's edge and one line parts it from the middle. Begin it here, end it with end_child
  static bool begin_docked_panel(const char* id, fan::vec2 size, int side);
  static void docked_glass(gui::draw_list_t* list, fan::vec2 min, fan::vec2 max, int side, bool fill);
  static void glass_sheen();
  // the accent for the places that draw with a fixed number: the same colour with another alpha, or darker
  static std::uint32_t accent_alpha(std::uint32_t color, std::uint32_t alpha) {
    return (alpha << 24) | (color & 0x00ffffffu);
  }
  static std::uint32_t accent_scaled(f32_t scale, std::uint32_t alpha = 0xff);

  // settings rhythm: a 4 pt half-step scaled with the text, on an 8 pt-like grid (4/8/12/16/24/32)
  static f32_t settings_unit() {
    return std::max(4.f, std::round(gui::get_font_size() * 0.25f));
  }
  static f32_t settings_space(f32_t steps) {
    return settings_unit() * steps;
  }

  // the rows of a section: under the header's name when that has an icon before it, in line with it in the Lantern look
  static void settings_group_begin();
  static void settings_group_end();
  // a name at the left, a button for it at the right edge. True when the button is clicked
  static bool action_row(const std::string& name, const char* button, bool on = false);

  // a settings section header: an icon in a tinted square, its name, and a line out to the edge
  static void settings_section_icon(icon_e icon, const char* title);

  // a dim line of help under a control: smaller, indented, closer to its row than to the next
  static void settings_hint(const std::string& text_key);

  // an amber line for a choice with a catch, quieter than an error
  static void settings_warning(const std::string& text_key);

  // a part of the panel that folds away: an arrow and its name on a darker strip
  static bool settings_fold(const char* title, bool* open);
