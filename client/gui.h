#pragma once


struct ecps_gui_t {

#define This this
// the gui owns no engine of its own: it reaches the render thread's one through owner
#define engine (This->owner->engine)

  render_thread_t* owner;


  std::vector<std::function<fan::event::task_t()>> task_queue;

  std::mutex task_queue_mutex;
  void backend_queue(const std::function<fan::event::task_t()>& func);

  #include "gui/widgets.h"
  #include "gui/top_bar_component.h"

  top_bar_t<ecps_gui_t> top_bar;

  ecps_gui_t(render_thread_t& thread) : owner(&thread), top_bar(*this) {

    setup_backdrop();
    // lines are smoothed by their own geometry: the textured way needs the font atlas sampled with filtering,
    // and without it every drawn line and icon came out jagged
    gui::get_style().AntiAliasedLinesUseTex = false;
    gui::get_style().AntiAliasedLines = true;
    gui::get_style().AntiAliasedFill = true;
    // more segments in circles and rounded corners, the default leaves their edges a little stepped
    gui::get_style().CircleTessellationMaxError = 0.12f;
    gui::get_style().CurveTessellationTol = 0.5f;

    // dropping files on the window sends them, the next frame asks to whom if it isn't obvious
    engine.window.while_waiting = [this] { forward_while_waiting(); };
    engine.window.key_while_waiting = [this](int key, bool mouse_button, bool down) { forward_early(key, mouse_button, down); };
    file_drop_handle = engine.window.on_drop([this](const fan::window_t::drop_data_t& d) {
      // a font dropped on its row in the settings panel becomes that font, not a chat file
      auto* settings = fan_settings_menu();
      if (settings && settings->font_drop_type >= 0 && !d.paths.empty()) {
        std::string ext = std::filesystem::path(d.paths.front()).extension().string();
        if (ext == ".ttf" || ext == ".otf") {
          settings->set_font_file(settings->font_drop_type, d.paths.front());
          settings->font_drop_type = -1;
          return;
        }
      }
      // the chat showing: the files go into it, to everyone in the channel
      if (chat_showing()) {
        chat_dropped_files.insert(chat_dropped_files.end(), d.paths.begin(), d.paths.end());
        return;
      }
      dropped_files = d.paths;
      drop_popup_requested = !dropped_files.empty();
    });

    config.load(config_path);

    ecps_backend.passwords_changed = [this] { passwords_dirty.store(true); };
    ecps_backend.own_chat_changed = [this] { own_chat_dirty.store(true); };
    load_author_identity();
    load_stream_link();
    load_own_profile();

    if (config.is_object()) {
      if (config.contains("username") && config["username"].is_string()) {
        ecps_backend.desired_username = config["username"].get<std::string>();
      }
      if (config.contains("channel_passwords") && config["channel_passwords"].is_object()) {
        fan::json saved = config["channel_passwords"];
        for (auto it = saved.begin(); it != saved.end(); ++it) {
          if (it.value().is_string()) {
            ecps_backend.channel_passwords[it.key()] = it.value().get<std::string>();
          }
        }
      }
      if (config.contains("channel_title") && config["channel_title"].is_string()) {
        channel_rename_input = config["channel_title"].get<std::string>();
        ecps_backend.own_channel_title = channel_rename_input;
      }
      if (config.contains("auto_host")) {
        auto_host = config.value("auto_host", false);
      }
      if (config.contains("auto_host_name") && config["auto_host_name"].is_string()) {
        auto_host_name = config["auto_host_name"].get<std::string>();
      }
      if (config.contains("auto_join") && config["auto_join"].is_string()) {
        auto_join_host = config["auto_join"].get<std::string>();
      }
      one_channel::only_one(auto_join_host, auto_host);
      if (config.contains("last_channel") && config["last_channel"].is_string()) {
        last_channel = config["last_channel"].get<std::string>();
      }
      if (config.contains("theme") && config["theme"].is_object()) {
        load_theme(config["theme"]);
      }
      // also without a saved theme: the widgets' palette comes from it
      apply_theme();
      if (config.contains("saved_themes")) {
        load_saved_themes(config["saved_themes"]);
      }
      if (config.contains("ui") && config["ui"].is_object()) {
        fan::json ui = config["ui"];
        top_bar_compact = ui.value("compact_bar", false);
        top_bar_stats_mode = std::clamp((int)ui.value("bar_details", 0.0), 0, 1);
        ui_autohide = ui.value("autohide", false);
        keep_stream_toolbar = ui.value("keep_toolbar", false);
        auto_update = ui.value("auto_update", false);
        ui_language = ui.value("language", std::string());
        mini_player_size = fan::vec2i(std::clamp((int)ui.value("mini_width", 480.0), 160, 8192),
          std::clamp((int)ui.value("mini_height", 270.0), 90, 8192));
        preview_fraction = std::clamp((f32_t)ui.value("preview_size", 1.0), 0.25f, 1.f);
        // a new name: the old one was saved by everyone at 0.8, the old default that made a shared HDR screen dark.
        // 1.0 is the screen as it looks
        hdr_exposure = std::clamp((f32_t)ui.value("hdr_light", 1.0), 0.2f, 2.f);
        preview_fps = std::clamp((int)ui.value("preview_fps", 5.0), 1, 60);
        encode_on_gpu = ui.value("encode_on_gpu", true);
        video_codec = std::clamp(ui.value("video_codec", 2), 0, 2);
        sharp_text = ui.value("sharp_text", false);
        draw_overlay = ui.value("draw_overlay", false);
        pen_on = ui.value("pen_on", pen_on);
        pen_color = std::clamp(ui.value("pen_color", pen_color), 0, (int)std::size(pen_colors) - 1);
        pen_size = std::clamp((f32_t)ui.value("pen_size", (double)pen_size), 1.f, 40.f);
        lossless = ui.value("lossless", false);
        decode_on_gpu = ui.value("decode_on_gpu", true);
        picture_compress = ui.value("picture_compress", false);
        picture_quality = std::clamp(ui.value("picture_quality", 98), 1, 100);
        picture_compress_asked = ui.value("picture_compress_asked", false);
        show_own_stream = ui.value("show_own_stream", show_own_stream);
        own_preview_corner = ui.value("own_preview_corner", own_preview_corner);
        own_preview_size = std::clamp((f32_t)ui.value("own_preview_size", (double)own_preview_size), 0.08f, 0.6f);
        own_preview_at = fan::vec2((f32_t)ui.value("own_preview_x", -1.0), (f32_t)ui.value("own_preview_y", -1.0));
        people_on = ui.value("people_on", people_on);
        people_shape = std::clamp(ui.value("people_shape", people_shape), 0, 2);
        people_floating = std::clamp(ui.value("people_floating", people_floating), 1, 2);
        people_bottom = ui.value("people_bottom", people_bottom);
        people_names = ui.value("people_names", people_names);
        people_scale = std::clamp((f32_t)ui.value("people_scale", (double)people_scale), 0.7f, 2.f);
        people_at = fan::vec2(std::clamp((f32_t)ui.value("people_x", (double)people_at.x), 0.f, 1.f),
          std::clamp((f32_t)ui.value("people_y", (double)people_at.y), 0.f, 1.f));
        animations = std::clamp(ui.value("animations", animations), 0, 3);
        apply_animation_speed();
        show_stream_stats = ui.value("show_stream_stats", show_stream_stats);
        preview_own_share = ui.value("preview_own_share", preview_own_share);
        stream_settings.share_camera = ui.value("share_camera", stream_settings.share_camera);
  // phone upload is out of the window: a saved "on" no longer starts its page
  phone_upload_enabled = false;
      }
      apply_ui_language();
      if (config.contains("stream") && config["stream"].is_object()) {
        fan::json stream = config["stream"];
        saved_stream.width = stream.value("width", 0);
        saved_stream.height = stream.value("height", 0);
        saved_stream.fps = stream.value("fps", 0);
        saved_stream.bitrate_mode = stream.value("bitrate_mode", 0);
        saved_stream.bitrate_mbps = stream.value("bitrate_mbps", 10.f);
        stream_settings.max_bitrate_mbps = std::clamp(stream.value("max_bitrate_mbps", 40.f), 5.f, 100.f);
        // a new name: the old one held Fast (1) for everyone who never picked one, Lanczos is the default now
        saved_stream.scaling_quality = stream.value("scaling", -1);
        saved_stream.preset = stream_preset_from_config(stream);
        saved_stream.valid = true;
      }
    }
    // before an update restart (the old process ends at once): the window's place and size saved now, or the new
    // version opened where it was a while ago
    updater.collect_state = [this]() {
      if (auto* settings = fan_settings_menu()) {
        settings->save();
      }
      return collect_resume_state();
    };
    updater.window_focused = [this]() { return engine.window.is_focused(); };
    updater.minimize_window = [this]() { engine.window.minimize(); };
    updater.keeps_place = [this]() { return engine.window.can_take_place(); };
    updater.hide_window = [this]() { engine.window.hide(); };
    updater.before_restart = []() {
      // the encode and decode threads stop first, nothing may be in the middle of using what is closed below
      stop_worker_threads();
      audio_share.capture.stop();
      audio_share.player.stop();
      voice_chat.capture.stop();
      voice_chat.mixer.stop();
      if (auto* rt = render_thread_ptr.load(std::memory_order_acquire)) {
        close_capture(rt->screen_encoder);
        rt->screen_encoder.encoder_.close();
        rt->screen_decoder.close();
      }
      fan::print("update: closed the video encoder, decoder and audio before restarting");
    };
    updater.save_settings = [] {
      if (auto* settings = fan_settings_menu()) {
        settings->save();
      }
    };
    // Our own channel too: the server makes the new one its host as it joins, both have the same author key.
    // The new one joins without a sound
    updater.can_stay = [this] {
      for (const auto& channel : ecps_backend.available_channels) {
        // the new one would be asked for a password that isn't saved
        if (ecps_backend.is_channel_joined(channel.channel_id) && channel.is_password_protected &&
          ecps_backend.saved_password(channel.channel_id).empty()) {
          return false;
        }
      }
      if (!ecps_backend.connected || ecps_backend.channel_info.empty()) {
        return false;
      }
      notify_sounds.quiet_people(std::chrono::seconds(6));
      return true;
    };
    updater.stop_sound = [] {
      audio_share.player.stop();
      voice_chat.capture.stop();
      voice_chat.mixer.stop();
    };
    updater.leave_server = [this] {
      auto left = std::make_shared<std::atomic<bool>>(false);
      backend_queue([left]() -> fan::event::task_t {
        ecps_backend.leave_for_good();
        left->store(true);
        co_return;
      });
      for (int i = 0; i < 300 && !left->load(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
    };
    if (!takes_over()) {
      load_resume_state();
    }

    if (config.contains("camera")) {
      stream_settings.camera_device = config["camera"].value("device", std::string());
    }
    if (config.contains("voice")) {
      fan::json voice = config["voice"];
      stream_settings.voice_device = voice.value("device", std::string());
      stream_settings.voice_gain = voice.value("gain", stream_settings.voice_gain);
      stream_settings.voice_threshold = voice.value("threshold", stream_settings.voice_threshold);
      stream_settings.voice_volume = voice.value("volume", stream_settings.voice_volume);
      stream_settings.notify_volume = voice.value("notify_volume", stream_settings.notify_volume);
      stream_settings.voice_output = voice.value("output", std::string());
      stream_settings.voice_device_name = voice.value("device_name", std::string());
      stream_settings.voice_output_name = voice.value("output_name", std::string());
      fan::audio::set_page_output(stream_settings.voice_output);
      stream_settings.voice_echo_cancel = voice.value("echo_cancel", stream_settings.voice_echo_cancel);
      stream_settings.voice_noise_suppress = voice.value("noise_suppress", stream_settings.voice_noise_suppress);
      stream_settings.voice_normalize = voice.value("normalize", stream_settings.voice_normalize);
      stream_settings.voice_push_to_talk = voice.value("push_to_talk", stream_settings.voice_push_to_talk);
      stream_settings.voice_bitrate = std::clamp(voice.value("bitrate", stream_settings.voice_bitrate), 16000, 128000);
      if (voice.contains("user_volumes") && voice["user_volumes"].is_object()) {
        fan::json users = voice["user_volumes"];
        for (auto it = users.begin(); it != users.end(); ++it) {
          if (it.value().is_number()) {
            voice_user_volumes[it.key()] = (f32_t)it.value().get<double>();
          }
        }
      }
    }
    if (config.contains("audio")) {
      fan::json audio = config["audio"];
      stream_settings.share_audio = audio.value("share", stream_settings.share_audio);
      stream_settings.share_bitrate = std::clamp(audio.value("bitrate", stream_settings.share_bitrate), 32000, 256000);
      stream_settings.play_audio = audio.value("play", stream_settings.play_audio);
      stream_settings.audio_volume = audio.value("volume", stream_settings.audio_volume);
      stream_settings.audio_level = audio.value("level", stream_settings.audio_level);
      stream_settings.audio_device = audio.value("device", std::string());
      if (audio.contains("devices") && audio["devices"].is_object()) {
        fan::json devices = audio["devices"];
        for (auto it = devices.begin(); it != devices.end(); ++it) {
          auto& settings = stream_settings.audio_devices[it.key()];
          settings.gain = it.value().value("gain", settings.gain);
          settings.exclude_discord = it.value().value("exclude_discord", settings.exclude_discord);
        }
      }
    }

    std::string ip, port;
    if (config.contains("server")) {
      if (config["server"].contains("ip")) {
        ip = config["server"]["ip"];
      }
      if (config["server"].contains("port")) {
        port = config["server"]["port"];
      }
    }
    drop_down_server.load(ip, port);
    // from before there were several: on the only server there was
    auto_join_server = config.contains("auto_join_server") && config["auto_join_server"].is_string() ?
      config["auto_join_server"].get<std::string>() : ip + ":" + port;
    if (std::string_view start = ecps_backend.start_server; start.rfind(':') != std::string_view::npos) {
      ip = start.substr(0, start.rfind(':'));
      port = start.substr(start.rfind(':') + 1);
    }
    if (ip.size() && port.size()) {
      connect_first = [this, ip, port] { backend_queue([=]() -> fan::event::task_t {
        auto connected = co_await ecps_expected(ecps_backend.connect(ip, string_to_number(port)));
        if (!connected || !*connected) {
          co_return;
        }
        if (auto logged = co_await ecps_expected(ecps_backend.login()); !logged) {
          co_return;
        }
        // the link's own channel is asked for once we are in it
        if (ecps_backend.came_by_link()) {
          co_return;
        }
        // no channel is made for you, pick one from the list or make your own with "Add new"
        (void)co_await ecps_expected(ecps_backend.request_channel_list());
        });
      };
      if (!takes_over()) {
        connect_first();
      }
    }
  }
  static uint32_t string_to_number(const std::string& str);

  #include "gui/server_dialog.h"

  #include "gui/main_window.h"

  #include "gui/resolution.h"

  #include "gui/stream_window.h"

  #include "gui/files.h"
  #include "gui/chat.h"

  #include "gui/audio.h"

  #include "gui/remote.h"

  #include "gui/stream_overlay.h"
  #include "gui/pen.h"

  #include "gui/capture_preview.h"
  #include "gui/capture.h"
  #include "gui/capture_linux.h"
  #include "gui/camera.h"
  #include "gui/video_choice.h"

  #include "gui/session.h"

  #include "gui/stream_presets.h"

  #include "gui/theme.h"

  #include "gui/top_bar_state.h"

  #include "gui/logs_midi.h"

  #include "gui/input.h"

  // ---- keys for the panels and full screen, changeable in Settings > Keybinds ---------------------------------
  static constexpr const char* action_toggle_chat = "Chat panel";
  static constexpr const char* action_audio_mixer = "Audio mixer";
  static constexpr const char* action_toggle_settings = "Settings panel";
  static constexpr const char* action_toggle_channels = "Channels panel";
  static constexpr const char* action_toggle_fullscreen = "Full screen stream";
  static constexpr const char* action_shortcuts = "Shortcuts";
  static constexpr const char* action_mini_player = "Mini player";
  bool is_mini_player = false;
  // the mini player's window size, changed by dragging its edges and kept in the config
  fan::vec2i mini_player_size = fan::vec2i(480, 270);
  bool panel_keys_added = false;
  bool show_shortcuts = false;
  bool title_live = false;

  // a finished update says so before it restarts, with Later to keep going (a stream, a call) and restart later
  void render_update_toast();

  // every key set in Keybinds, in one window: F1
  void render_shortcuts();

  void set_fullscreen_stream(bool on);

  // mini player: the window shrinks to the stream alone, kept above other windows in a corner of the screen
  void set_mini_player(bool on);

  void update_panel_keys();

  void render();

  inline static const char* config_path = "config.json";
  void write_to_config(const std::string& key, auto value) {
    config.write(key, std::move(value));
  }

  bool is_fullscreen_stream = false;

  struct input_forward_t {
    bool captured = false;
    // game mode: the mouse is held here and only its movement goes over, a game turns its camera by that
    bool game = false;
    bool leave_fullscreen = false; // game mode turned it on
    fan::vec2d game_mouse = 0;
    fan::vec2si last_position {-1, -1};
    std::vector<int> held_keys;
    std::vector<std::uint8_t> held_buttons;
    f64_t wheel = 0; // what is less than a notch yet
    bool wheel_up = false;
    // went over between two frames already (forward_early), the frame after only looks if they are still held
    std::vector<int> early_keys;
    std::vector<std::uint8_t> early_buttons;
  } input_forward;

  // the gamepad here that plays on the sharer's computer
  struct gamepad_forward_t {
    bool on = false, allowed = false, seen = false, told = false;
    fan::gamepad_state_t sent;
    std::uint64_t sent_at = 0, used_at = 0;
  } gamepad_forward;

  fan::config_store_t config;

  bool show_own_stream = false;
  // sharing and watching someone: your own shared screen small in the corner of the one you watch
  bool own_preview_corner = true;
  // how fast the gui moves: 0 off, 1 slow, 2 normal, 3 fast
  int animations = 2;
  void apply_animation_speed();
  // where the own preview was dragged: 0 to 1 from the left/top edge of the stream area to the right/bottom one
  // (below 0: the bottom right corner of the picture)
  fan::vec2 own_preview_at = fan::vec2(-1.f, -1.f);
  // how big the own preview is, as a part of the stream area (the wheel over it changes it)
  f32_t own_preview_size = 0.25f;
  // the search box over the settings tabs
  std::string settings_search;
  ecps_backend_t::Protocol_ChannelID_t selected_channel_id{ (uint16_t)-1 };
  ecps_backend_t::Protocol_ChannelID_t input_control_channel{ (uint16_t)-1 };
  bool send_midi = false;
  bool send_midi_viewers = false;
  bool play_host_midi = true;
  bool show_midi_piano = true;
  bool logs_show_out = true;
  bool logs_show_err = true;
  bool logs_follow = true;
  std::uint64_t logs_seen_revision = 0;
  f32_t midi_volume = 1.f;
  std::array<std::atomic<bool>, 128> local_down{};
  std::atomic<bool> midi_to_host{false};
  std::atomic<bool> midi_to_viewers{false};
  midi_worker_t midi_io;
  bool midi_io_started = false;
  std::chrono::steady_clock::time_point midi_scan_at;
  // the host lets viewers play MIDI on this computer, off until switched on
  bool allow_midi = false;
  std::unordered_map<std::uint32_t, std::uint8_t> sent_channel_flags;
  std::chrono::steady_clock::time_point flags_sent_at;
  bool show_stream_stats = false;
  bool stats_moved = false;
  fan::vec2 stats_pos = fan::vec2(6.f, 6.f);
  f32_t top_overlay_alpha = 1.f;
  std::chrono::steady_clock::time_point top_overlay_visible_until;
  bool top_bar_compact = false;
  // what the chips show: 0 only the bitrate, 1 the picture size, the frame rate and the bitrate
  int top_bar_stats_mode = 0;
  bool about_popup_requested = false;
  f32_t toolbar_alpha = 1.f;
  // the stream toolbar's width as last drawn, and what of it isn't the share button. 0 until drawn
  f32_t dock_width = 0.f;
  f32_t dock_fixed_width = 0.f;
  std::chrono::steady_clock::time_point toolbar_visible_until;
  // the speaker in the toolbar: its vertical slider stays up while hovered, and goes down when the mouse leaves
  std::chrono::steady_clock::time_point stream_volume_popup_until;
  bool stream_volume_dragging = false;
  // the mixer key was pressed: the stream toolbar opens the mixer over its speaker for a few seconds
  bool mixer_requested = false;
  // on: the stream toolbar stays on screen; off: it fades out unless the mouse is near the bottom
  bool keep_stream_toolbar = false;
  f32_t fullscreen_toolbar_alpha = 1.f;
  std::chrono::steady_clock::time_point fullscreen_toolbar_visible_until;

#undef This
#undef engine
};