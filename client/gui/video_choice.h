// Part of ecps_gui_t, included inside the struct by gui.h: encode and decode on the GPU or on the CPU.
  // ---- GPU or CPU ---------------------------------------------------------------------------------------------
  // Two simple choices in the settings panel. GPU encoding picks the first video encoder of the graphics card that
  // works (NVIDIA, AMD, or VAAPI on Linux), CPU encoding is x264. GPU decoding uses the card's video decoder when
  // one opens, CPU decoding is libavcodec's own. Which GPU encoders this computer can run is found once: the
  // encoder has to be in the bundled FFmpeg and its driver library has to load

  bool encode_on_gpu = true;
  bool decode_on_gpu = true;
  // the codec shared with: 0 H.264, 1 HEVC, 2 AV1 (codec_config_t's order). A card that can't encode it falls back to
  // H.264 by itself. Viewers find out from the stream which one it is
  int video_codec = 2;
  // colour at full resolution (4:4:4): sharp coloured text, for code and documents. H.264 and HEVC on an NVIDIA card
  bool sharp_text = false;

  // HEVC 4:4:4 at QP 0: no quality knob left, but hundreds of Mbit/s. For a LAN, or a very fast link
  bool lossless = false;

  void apply_lossless() {
    if (auto* rt = get_render_thread()) {
      if (lossless) {
        video_codec = 1;
        sharp_text = true;
        rt->screen_encoder.config_.codec = codec_config_t::H265;
        rt->screen_encoder.config_.chroma_444 = true;
        rt->screen_encoder.config_.rate_control = codec_config_t::CRF;
        rt->screen_encoder.config_.crf_value = 0;
        rt->screen_encoder.config_.bitrate = 1000000000;
      }
      else {
        rt->screen_encoder.config_.chroma_444 = sharp_text;
        rt->screen_encoder.config_.rate_control = codec_config_t::CBR;
        rt->screen_encoder.config_.crf_value = 23;
        rt->screen_encoder.config_.bitrate = stream_settings.bitrate_mode == 1
          ? (int)(stream_settings.bitrate_mbps * 1000000)
          : (int)dynamic_config_t::get_adaptive_bitrate();
      }
      {
        std::lock_guard<std::mutex> lock(rt->screen_encoder.mutex);
        rt->screen_encoder.update_flags |= codec_update_e::codec;
      }
      rt->screen_encoder.encode_write_flags |= codec_update_e::force_keyframe;
    }
  }

  void apply_codec_choice() {
    if (auto* rt = get_render_thread()) {
      rt->screen_encoder.config_.codec = (codec_config_t::codec_type_e)std::clamp(video_codec, 0, 2);
      rt->screen_encoder.config_.chroma_444 = sharp_text;
      {
        std::lock_guard<std::mutex> lock(rt->screen_encoder.mutex);
        rt->screen_encoder.update_flags |= codec_update_e::codec;
      }
      rt->screen_encoder.encode_write_flags |= codec_update_e::force_keyframe;
    }
  }
  bool video_choice_applied = false;
  std::vector<std::string> gpu_encoder_list;
  bool gpu_encoders_found = false;

  const std::vector<std::string>& gpu_encoders() {
    if (!gpu_encoders_found) {
      gpu_encoders_found = true;
      gpu_encoder_list = find_gpu_encoders(fan::graphics::screen_encode_t::get_encoders());
    }
    return gpu_encoder_list;
  }

  // the choices take effect: the encoder and the decoder open again with them
  void apply_encode_choice() {
    if (auto* rt = get_render_thread()) {
      rt->screen_encoder.config_.software_only = !encode_on_gpu;
      {
        std::lock_guard<std::mutex> lock(rt->screen_encoder.mutex);
        rt->screen_encoder.update_flags |= codec_update_e::codec;
      }
      rt->screen_encoder.encode_write_flags |= codec_update_e::force_keyframe;
    }
  }

  void apply_decode_choice() {
    if (auto* rt = get_render_thread()) {
      rt->screen_decoder.decoder_.allow_hardware_ = decode_on_gpu;
      {
        std::lock_guard<std::mutex> lock(rt->screen_decoder.mutex);
        rt->screen_decoder.update_flags |= codec_update_e::codec;
      }
      request_idr_reset();
    }
  }

  // the saved choices, before anything is encoded or decoded (both open their codec on first use)
  void apply_video_choice_once() {
    if (video_choice_applied) {
      return;
    }
    if (auto* rt = get_render_thread()) {
      rt->screen_encoder.config_.software_only = !encode_on_gpu;
      rt->screen_encoder.config_.codec = (codec_config_t::codec_type_e)std::clamp(video_codec, 0, 2);
      rt->screen_encoder.config_.chroma_444 = sharp_text;
      if (lossless) {
        video_codec = 1;
        sharp_text = true;
        rt->screen_encoder.config_.codec = codec_config_t::H265;
        rt->screen_encoder.config_.chroma_444 = true;
        rt->screen_encoder.config_.rate_control = codec_config_t::CRF;
        rt->screen_encoder.config_.crf_value = 0;
        rt->screen_encoder.config_.bitrate = 1000000000;
      }
      rt->screen_decoder.decoder_.allow_hardware_ = decode_on_gpu;
      video_choice_applied = true;
    }
  }

  // choices in one rounded track, the chosen one filled in the accent. The index clicked, -1 when none was.
  // first_usable false: the first one is dim and says why
  static int segmented(const char* id, const char* const* labels, int count, int chosen, const char* const* tips = nullptr,
    bool first_usable = true, const char* first_unusable_reason = "") {
    f32_t width = std::max(gui::get_content_region_avail().x, 40.f * count); // never 0, a button of that width is an assert
    f32_t height = gui::get_frame_height();
    f32_t part = width / count;
    fan::vec2 at = gui::get_cursor_screen_pos();
    auto* list = gui::get_window_draw_list();
    f32_t round = height * 0.5f;
    int clicked = -1;
    list->AddRectFilled(at, at + fan::vec2(width, height), gui::with_style_alpha(0x0affffffu), round);
    list->AddRect(at, at + fan::vec2(width, height), gui::with_style_alpha(0x1cffffffu), round, 0, 1.f);
    gui::push_id(id);
    for (int i = 0; i < count; ++i) {
      bool usable = i != 0 || first_usable;
      fan::vec2 a = at + fan::vec2(part * i, 0.f);
      fan::vec2 b = a + fan::vec2(part, height);
      gui::set_cursor_screen_pos(a);
      gui::push_id(i);
      if (gui::invisible_button("##part", fan::vec2(part, height)) && usable && i != chosen) {
        clicked = i;
      }
      gui::pop_id();
      bool hovered = gui::is_item_hovered();
      if (hovered) {
        if (!usable) {
          gui::set_tooltip(first_unusable_reason);
        }
        else if (tips) {
          gui::set_tooltip(tips[i]);
        }
      }
      fan::vec2 inset(3.f, 3.f);
      if (i == chosen) {
        list->AddRectFilled(a + inset, b - inset, gui::with_style_alpha(theme_pack(accent_fill())), round - 3.f);
      }
      else if (hovered && usable) {
        list->AddRectFilled(a + inset, b - inset, gui::with_style_alpha(0x0cffffffu), round - 3.f);
      }
      std::string text = gui::fit_title(labels[i], part - 8.f);
      fan::vec2 size = gui::calc_text_size(text);
      list->AddText(a + (b - a) * 0.5f - size * 0.5f,
        gui::with_style_alpha(i == chosen ? 0xffffffffu : usable ? 0xffb0b0b0u : 0x60b0b0b0u), text.c_str());
    }
    gui::pop_id();
    gui::set_cursor_screen_pos(at);
    gui::dummy(fan::vec2(width, height));
    return clicked;
  }

  // two choices side by side, the chosen one blue. The first can be unusable: dimmed, with the reason on hover
  bool choice_pair(const char* id, bool* first, const char* first_label, const char* second_label,
    bool first_usable, const char* first_unusable_reason) {
    const char* labels[] = {first_label, second_label};
    int clicked = segmented(id, labels, 2, *first ? 0 : 1, nullptr, first_usable, first_unusable_reason);
    if (clicked < 0) {
      return false;
    }
    *first = clicked == 0;
    return true;
  }

  static std::string join_names(const std::vector<std::string>& names) {
    std::string text;
    for (const auto& name : names) {
      // just the card's make: "NVIDIA", not "NVIDIA (h264_nvenc)"
      std::string make = name.substr(0, name.find(" ("));
      if (text.find(make) != std::string::npos) {
        continue;
      }
      text += (text.empty() ? "" : ", ") + make;
    }
    return text;
  }

  void render_video_choice() {
    auto* rt = get_render_thread();
    if (!rt) {
      return;
    }
    settings_section_icon(icon_e::chip, fan::tr("VIDEO"));
    gui::indent(settings_space(2.f));

    // GPU stays choosable even when none was found: the check can miss a driver, and the encoder falls back to the
    // CPU by itself when no GPU encoder opens. "In use" tells what it got
    const auto& gpus = gpu_encoders();
    bool gpu_encoding_found = !gpus.empty();
    gui::settings_row(fan::tr("Encode"), [&] {
      if (choice_pair("##encode_on", &encode_on_gpu, fan::tr("GPU"), fan::tr("CPU"), true, "")) {
        apply_encode_choice();
        save_ui_config();
      }
    });
    // H.264 plays everywhere. HEVC and AV1 look better for the same bitrate, the viewers' cards have to decode them
    static const char* names[] = {"H.264", "HEVC", "AV1"};
    static const char* tips[] = {
      fan::tr("Plays on every computer"),
      fan::tr("Sharper than H.264; viewers need a recent GPU"),
      fan::tr("Sharpest; viewers need AV1 (RTX 30+), you need RTX 40+ (else H.264)"),
    };
    gui::settings_row(fan::tr("Codec"), [&] {
      gui::begin_disabled(lossless);
      if (int clicked = segmented("##codec", names, 3, video_codec, tips); clicked >= 0) {
        video_codec = clicked;
        apply_codec_choice();
        save_ui_config();
      }
      gui::end_disabled();
    });
    if (lossless) {
      settings_hint(fan::tr("Lossless uses HEVC 4:4:4"));
    }
    else {
      settings_hint(tips[video_codec]);
    }
    gui::begin_disabled(lossless);
    if (video_codec != 2 && gui::settings_switch(fan::tr("Sharp text"), &sharp_text,
      fan::tr("Keeps text sharp. Uses 25% more bitrate; needs HEVC 4:4:4 (RTX 20+)"))) {
      apply_codec_choice();
      save_ui_config();
    }
    gui::end_disabled();
    if (ecps_backend.is_streaming_to_any_channel()) {
      std::string used = rt->screen_encoder.encoder_.get_codec_name();
      std::string codec_name = used.find("av1") != std::string::npos ? "AV1"
        : (used.find("265") != std::string::npos || used.find("hevc") != std::string::npos) ? "HEVC" : "H.264";
      bool used_gpu = used.find("nvenc") != std::string::npos || used.find("amf") != std::string::npos ||
        used.find("qsv") != std::string::npos;
      // the rows above already say both; a line only when the encoder fell back to something else
      if (codec_name != names[video_codec] || used_gpu != encode_on_gpu) {
        const char* where = used.find("nvenc") != std::string::npos ? "NVIDIA GPU"
          : used.find("amf") != std::string::npos ? "AMD GPU"
          : used.find("qsv") != std::string::npos ? "Intel GPU" : fan::tr("CPU");
        settings_hint(fan::trf("Encoding {} on the {}", codec_name, where));
      }
    }
    else {
      settings_hint(gpu_encoding_found ? fan::trf("GPU: {}", join_names(gpus)) : std::string(fan::tr("No GPU encoder, using CPU")));
    }

    auto& decoder = rt->screen_decoder.decoder_;
    bool gpu_decoding_usable = decoder.has_hardware_support();
    gui::settings_row(fan::tr("Decode"), [&] {
      if (choice_pair("##decode_on", &decode_on_gpu, fan::tr("GPU"), fan::tr("CPU"), gpu_decoding_usable, fan::tr("No GPU video decoder opened on this computer"))) {
        apply_decode_choice();
        save_ui_config();
      }
    });
    if (ecps_backend.is_viewing_any_channel()) {
      settings_hint(fan::trf("Decoding on {}", std::string(decoder.using_hardware_ ? decoder.get_hardware_type_string() : fan::tr("CPU"))) +
        (rt->screen_decoder.zero_copy_active() ? fan::tr(" (zero copy)") : ""));
    }
    else if (!gpu_decoding_usable) {
      settings_hint(fan::tr("No GPU decoder, using CPU"));
    }
    gui::unindent(settings_space(2.f));
  }
