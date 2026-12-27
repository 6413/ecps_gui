// Part of ecps_gui_t, included inside the struct by gui.h: names, joining by itself, resuming after an update, saved stream settings, many streamers.

  // ---- name -------------------------------------------------------------------------------------------------

  // the same rule the server applies: 1 to 24 of letters, digits, space, _ . -, no space at either end
  static bool username_is_valid(const std::string& name) {
    if (name.empty() || name.size() > 24 || name.front() == ' ' || name.back() == ' ') {
      return false;
    }
    for (char c : name) {
      bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' || c == '_' || c == '.' || c == '-';
      if (!ok) {
        return false;
      }
    }
    return true;
  }

  std::string username_notice_text() const;


  // looks at what the server answered about names. The answer to a change we asked for goes to the popup,
  // an answer we didn't ask for that says no is the saved name not being free here
  void update_username();


  void render_username_popup();


  // ---- channel passwords ---------------------------------------------------------------------------------------

  // The password prompt: shown when the server asks for a password the saved ones don't answer. What is typed is
  // remembered once the server lets us in, see ecps_backend_t::remember_password
  // the + button: the new channel's name first
  void render_new_channel_popup();


  void render_password_popup();


  // the host's part, in the channel's controls
  void render_channel_password_controls(ecps_backend_t::Protocol_ChannelID_t channel_id);


  // the host's last control: deleting the channel, after a question. A server without this ignores the request
  void render_delete_channel_button(ecps_backend_t::Protocol_ChannelID_t channel_id);


  // the backend runs on its own thread, so it only says that the saved passwords changed
  void save_passwords_if_changed();


  bool password_popup_open = false;
  bool password_popup_wrong = false;
  bool password_popup_too_many = false;
  ecps_backend_t::Protocol_ChannelID_t password_popup_channel{ (uint16_t)-1 };
  std::string password_popup_name;
  std::string password_input;
  std::string channel_password_input;
  std::string channel_rename_input;
  // the Manage tab's own box: the channel can be renamed from another session, so this follows the channel's current
  // name unless it is being typed in. Separate from the new-channel popup's input, which shares channel_rename_input
  std::string channel_manage_rename_input;
  ecps_backend_t::Protocol_ChannelID_t channel_manage_rename_channel{ (uint16_t)-1 };
  std::string channel_manage_rename_shown;
  bool channel_manage_rename_active = false;
  bool new_channel_popup_requested = false;
  bool new_channel_popup_focus = false;
  bool password_prompt_show = false;
  bool channel_password_show = false;
  std::atomic<bool> passwords_dirty { false };
  // the messages this install wrote (ecps_backend.own_chat) changed: saved to the config with the passwords
  std::atomic<bool> own_chat_dirty { false };
  // the stream link (ecps_backend.link) changed, saved the same way
  std::atomic<bool> stream_link_dirty { false };
  // the author key from the config, made the first time; and the messages written before
  void load_author_identity();
  void load_stream_link();
  // the link icon in the channel's header
  void render_stream_link(ecps_backend_t::Protocol_ChannelID_t channel_id, f32_t size);
  // Copy was pressed: the link goes to the clipboard once the server has answered
  bool link_copy_wanted = false;
  std::chrono::steady_clock::time_point link_copy_since {};

  // ---- joining channels by themselves --------------------------------------------------------------------------

  void set_auto_join(const std::string& host_name);
  // "Open automatically" for one of our own channels: on opens that one (its name is what is looked for), off for none
  void set_auto_host(const std::string& channel_name, bool on);
  bool auto_host_is(const std::string& channel_name) const;
  std::string auto_host_target() const;


  // Channels are named after their host, and names are unique. A channel that is ticked "Join automatically",
  // or that we were in before an update, is joined as soon as it exists, and looked for again until then
  void update_auto_join();


  // ---- picking the session up again after an update ----------------------------------------------------------

  std::string channel_name_of(ecps_backend_t::Protocol_ChannelID_t channel_id) const;


  // what the Update button hands to the new process. Not streaming: sharing the screen again is not something to
  // start by itself, and neither is letting others read the logs
  std::string collect_resume_state();


  void load_resume_state();


  // ---- sharing again after an update ---------------------------------------------------------------------------
  // Once the channel shared into before is joined again (our own: joined back, or made again when the server lost
  // it), sharing starts into it. Given up after a minute
  struct resume_share_t {
    bool active = false;
    bool own = false;
    std::string channel;
    std::string token;
    std::chrono::steady_clock::time_point since;
    std::chrono::steady_clock::time_point next_try;
  } resume_share;
  // the window or monitor that was the share's source before the update (Windows: an HWND or HMONITOR, both stay the
  // same while Windows runs), set again on the capture once the render thread is there
  struct resume_capture_t {
    bool pending = false;
    std::uintptr_t window = 0;
    std::uintptr_t monitor = 0;
    std::string title;
  } resume_capture;
  void update_resume_capture();

  void update_resume_share();
  // after a lost connection, before a frame is drawn: goes back to where we were, true while the window keeps its last
  // picture for it. A server update took the channel, the people and the stream off the screen for that moment
  bool wait_for_comeback();
  std::uint32_t comeback_done = 0; // the connection_serial it is over for


  std::string username_input;
  bool username_popup_requested = false;
  bool username_popup_focus = false;
  bool username_pending = false;
  bool username_pending_default = false;
  bool username_close_popup = false;
  std::string username_error;
  std::string username_notice;
  std::chrono::steady_clock::time_point username_notice_until;
  std::uint32_t username_seen_seq = 0;

  std::string auto_join_host;
  // config "last_channel": the channel (not our own) we were in when the program closed, joined first on the next
  // start, before the auto join one. Set when a channel is joined, cleared when it is left by hand
  std::string last_channel;
  bool last_channel_queued = false;
  void remember_last_channel(const std::string& name);
  bool own_channel_waits() const;
  // our own channel opened by itself on connecting: joined back when the server still has it, made again when not
  bool auto_host = false;
  // the one own channel "Open automatically" opens, by name. Empty (a config from before): the new-channel name
  std::string auto_host_name;
  std::chrono::steady_clock::time_point auto_host_next_try;
  std::vector<std::string> resume_join;
  // the channels' ids from before an update: two can have one name, and by the name alone the wrong one was joined.
  // Only a preference, a server that started again may have given them other ids
  std::unordered_map<std::string, std::uint32_t> resume_ids;
  bool was_in(const ecps_backend_t::channel_list_info_t& channel) const {
    auto it = resume_ids.find(channel.name);
    return it != resume_ids.end() && it->second == (std::uint32_t)channel.channel_id.i;
  }
  std::string resume_select;
  // the version before this one is still open and gives its session over (update_swap.h)
  static bool takes_over();
  void take_over();
  // we are back where it was: the window may show
  bool took_over(bool picture_came);
  // The names of who is in the channel and its chat come after the join: opened before them, the new window stood
  // there without those texts for some frames. Empty: all there, else what is missing
  std::string texts_missing();
  std::chrono::steady_clock::time_point texts_waited_since{};
  std::function<void()> connect_first;
  bool resume_watching = false;
  bool resume_picture = true;
  // the old version is still in the channel with us: no sound, no voice, no share and not our name until it is gone
  bool joins_beside = false;
  bool share_told = false;
  // sound devices opened while the window is still hidden, for what goes on after the update
  bool early_share = false, early_play = false, early_voice = false;
  std::uint32_t old_version_session = 0;
  void old_version_left();
  std::chrono::steady_clock::time_point took_over_at;
  std::chrono::steady_clock::time_point resume_wait_until{};
  std::chrono::steady_clock::time_point next_auto_join;
  std::uint32_t auto_join_session = 0;
  std::chrono::steady_clock::time_point next_auto_join_list;
  std::unordered_map<std::string, std::chrono::steady_clock::time_point> auto_join_tried;
  // our own channel from before the connection was lost: gone back into when the server still has it, also without
  // "Open automatically". Not looked for longer than two minutes
  std::string reopen_own;
  std::chrono::steady_clock::time_point reopen_own_until;
  // channels left by hand: nothing joins them by itself again (auto join, Open automatically, an update's rejoin)
  // until they are joined by hand or the program starts again. The settings stay as they are
  std::unordered_set<std::string> left_channels;

  // ---- stream settings that stay -----------------------------------------------------------------------------

  struct stream_snapshot_t {
    int width = 0;
    int height = 0;
    int fps = 0;
    int bitrate_mode = 0;
    f32_t bitrate_mbps = 0;
    int scaling_quality = -1;
    // the preset picked, 0 Custom. These follow it and are compared too: changing one by hand makes it Custom
    int preset = 0;
    int codec = 0;
    bool sharp_text = false;
    bool lossless = false;
    bool valid = false;

    bool same(const stream_snapshot_t& other) const {
      return width == other.width && height == other.height && fps == other.fps &&
        bitrate_mode == other.bitrate_mode && bitrate_mbps == other.bitrate_mbps && scaling_quality == other.scaling_quality &&
        preset == other.preset && codec == other.codec && sharp_text == other.sharp_text && lossless == other.lossless;
    }
  };

  stream_snapshot_t current_stream_settings() {
    stream_snapshot_t now;
    if (auto* rt = get_render_thread(); rt && rt->screen_encoder.user_set_resolution) {
      // landscape either way: a portrait screen swaps them by itself and that is not a choice of yours
      now.width = (int)std::max(rt->screen_encoder.user_width, rt->screen_encoder.user_height);
      now.height = (int)std::min(rt->screen_encoder.user_width, rt->screen_encoder.user_height);
    }
    now.fps = stream_settings.framerate;
    now.bitrate_mode = stream_settings.bitrate_mode;
    now.bitrate_mbps = stream_settings.bitrate_mbps;
    now.scaling_quality = stream_settings.selected_scaling_quality;
    now.preset = stream_settings.preset;
    now.codec = video_codec;
    now.sharp_text = sharp_text;
    now.lossless = lossless;
    now.valid = true;
    return now;
  }

  // Resolution, frame rate, bitrate and scaling belong to this program, not to a channel. What was used last is
  // applied at the start, and a change is written to the config a second after the last touch
  void update_stream_settings_persistence();

  // writes the stream choices now, also used when a preset is picked so the choice is kept even if the program closes
  // in the next second
  void save_stream_settings_now();


  stream_snapshot_t saved_stream;
  stream_snapshot_t seen_stream;
  bool stream_applied = false;
  std::chrono::steady_clock::time_point stream_changed_at;

  // ---- many streamers in one channel -------------------------------------------------------------------------

  // Any member of a channel can share into it, and everyone in the channel can watch any sharing member, one at a
  // time. Sharing goes where the share button says, watching is picked here (the first sharer by default)

  std::string session_label(ecps_backend_t::Protocol_ChannelID_t channel_id, std::uint32_t session) const;


  struct streamer_option_t {
    ecps_backend_t::Protocol_ChannelID_t channel;
    std::uint32_t session;
    std::string name;
    bool named = true; // false: just came and not in the list yet (arrivals.h)
  };

  // the other members that share right now, in every channel this client is in
  std::vector<streamer_option_t> streamer_options(bool unnamed = false) const {
    std::vector<streamer_option_t> options;
    std::uint32_t me = (std::uint32_t)ecps_backend.session_id.i;
    for (const auto& channel : ecps_backend.channel_info) {
      for (std::uint32_t session : ecps_backend.streamers_of(channel.channel_id)) {
        if (session != me && (!old_version_session || session != old_version_session)) {
          bool named = !ecps_backend.username_of(session).empty();
          if (named || unnamed) {
            options.push_back({channel.channel_id, session, session_label(channel.channel_id, session), named});
          }
        }
      }
    }
    return options;
  }

  // by_itself: not picked by the user, so who they picked before is not forgotten
  void set_watch(ecps_backend_t::Protocol_ChannelID_t channel_id, std::uint32_t source, bool by_itself = false);


  // keeps what is watched sensible: still sharing, else the next one (the selected channel's first)
  // The picture goes away when it stops coming: the one watched stopped sharing, or no frame came for 2 s (a
  // sharer sends one at least every 100 ms, also when its screen is still). Otherwise the last frame stayed on
  std::uint64_t picture_frames_seen = 0;
  std::chrono::steady_clock::time_point picture_last_frame_at;
  // no new frame for a moment while the stream is still on: the last picture stays, with a note over it
  bool picture_stalled = false;
  std::chrono::steady_clock::time_point picture_stall_idr_at;

  void update_stale_picture();


  void update_watch();


  // tells the server when this client starts or stops sharing into a channel, and again every 10 s
  void update_stream_state();


  std::string watch_preview(const std::vector<streamer_option_t>& options) const;


  // The top right of the stream area: the Stats tick and whose screen is watched. It fades out like the toolbar and
  // comes back when the mouse goes near the top edge. Without a stream playing it stays
  void render_stream_top_overlay();


  // who to watch
  void render_watch_picker(f32_t width);

  // the corner preview is on: sharing and not watching yourself in the whole view. Watching someone it sits in the
  // corner of their picture; watching nobody (Choose who to watch) in the corner of the empty stream area.
  // Read from the encode and render threads too, like show_own_stream
  bool own_in_corner() const {
    return own_preview_corner && !show_own_stream && ecps_backend.is_streaming_to_any_channel();
  }

  // your own shared screen in the stream view (Preview own stream, and Yourself in the watch picker)
  void set_own_stream_shown(bool shown) {
    if (show_own_stream != shown) {
      show_own_stream = shown;
      save_ui_config();
    }
    auto rt = get_render_thread();
    if (!rt) {
      return;
    }
    if (shown) {
      rt->screen_encoder.encode_write_flags |= fan::graphics::codec_update_e::force_keyframe;
    }
    else {
      ecps_flick("picture cleared: own preview turned off");
      rt->network_frame.set_image(engine.default_texture);
      // the one watched starts again from its next keyframe
      ecps_backend.view_need_keyframe = true;
      request_idr_reset();
    }
  }


  bool watch_active = false;
  bool watch_automatic = false; // picked because someone had to be, not by you or for being watched before
  std::uint32_t watch_channel = 0;
  std::uint32_t watch_source = 0;
  std::uint32_t watch_serial = 0; // the connection it is from
  std::string watch_name; // of the one watched, as last seen
  // The one watched left while watched: an update of theirs, a lost connection. They come back with a new session, so
  // the name says who it is (the server has each once). Back to them when they share again within 5 minutes
  std::string watch_return;
  std::chrono::steady_clock::time_point watch_return_at;
  void remember_watched();
  // Nobody picked: no stream comes. The server is told to send this client its own screen, which it never sends
  // back, so nothing comes and an older server needs no change. The channels it was told in
  bool watch_nobody = false;
  std::unordered_set<std::uint32_t> watch_nobody_sent;
  void set_watch_nobody();
  std::unordered_map<std::uint32_t, bool> stream_state_sent;
  std::chrono::steady_clock::time_point stream_state_sent_at;
