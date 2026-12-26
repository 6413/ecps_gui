// Part of ecps_gui_t, included inside the struct by gui.h: the logs and MIDI tabs.

  // ---- log sharing on or off, per server ------------------------------------------------------------------------
  // config.json "log_servers": {"ip:port": true}. Set again on each connect, off for a server it was never turned on for
  void save_server_logs(bool allow) {
    if (ecps_backend.ip.empty()) {
      return;
    }
    fan::json servers = config.contains("log_servers") && config["log_servers"].is_object() ? config["log_servers"] : fan::json::object();
    servers[server_voice_key()] = allow;
    write_to_config("log_servers", servers);
  }

  // from the update loop: the first time a server is connected (and after switching servers), its saved choice
  void update_server_logs() {
    if (!ecps_backend.connected || ecps_backend.ip.empty()) {
      return;
    }
    std::string key = server_voice_key();
    if (key == logs_applied_server) {
      return;
    }
    logs_applied_server = key;
    bool allow = false;
    if (config.contains("log_servers") && config["log_servers"].is_object() && config["log_servers"].contains(key) &&
      config["log_servers"][key].is_boolean()) {
      allow = config["log_servers"][key].get<bool>();
    }
    remote_logs.allow = allow;
  }
  std::string logs_applied_server;

  void render_logs_tab() {
    gui::spacing();
    bool allow = remote_logs.allow.load();
    if (gui::settings_switch(fan::tr("Let others in this channel read my logs"), &allow)) {
      remote_logs.allow = allow;
      save_server_logs(allow);
    }
    settings_hint("They see everything this program prints. It passes through the server.");
    gui::dummy(fan::vec2(0.f, 4.f));

    if (remote_logs.local.load()) {
      if (action_row(fan::tr("This computer"), fan::tr("Stop##local_logs"), true)) {
        remote_logs.stop_local();
      }
    }
    else if (action_row(fan::tr("This computer"), fan::tr("Read logs##local_logs"))) {
      remote_logs.start_local([this](const std::function<fan::event::task_t()>& task) { backend_queue(task); });
    }

    bool in_channel = selected_channel_id.i != (uint16_t)-1;
    auto it = ecps_backend.channel_sessions.find(selected_channel_id.i);
    bool any_peer = false;
    if (in_channel && it != ecps_backend.channel_sessions.end()) {
      for (const auto& session : it->second) {
        if (session.session_id.i == ecps_backend.session_id.i) {
          continue;
        }
        any_peer = true;
        bool is_watched = remote_logs.watching.load() &&
          remote_logs.watch_peer.i == session.session_id.i && remote_logs.watch_channel.i == selected_channel_id.i;
        gui::push_id((int)session.session_id.i);
        auto queue = [this](const std::function<fan::event::task_t()>& task) { backend_queue(task); };
        if (is_watched) {
          if (action_row(session.username, fan::tr("Stop"), true)) {
            remote_logs.stop_watch(queue);
          }
        }
        else if (action_row(session.username, fan::tr("Read logs"))) {
          remote_logs.start_watch(queue, selected_channel_id, session.session_id);
        }
        gui::pop_id();
      }
    }
    if (!any_peer) {
      gui::text_wrapped_disabled(fan::tr("Nobody else in this channel"));
    }

    const char* status = "";
    switch (remote_logs.state.load()) {
      case remote_logs_t::state_e::asking: status = fan::tr("Asking for access..."); break;
      case remote_logs_t::state_e::live: status = fan::tr("Live"); break;
      case remote_logs_t::state_e::denied: status = fan::tr("Denied: that user has not allowed log sharing"); break;
      case remote_logs_t::state_e::stopped: status = fan::tr("Stopped by the other side"); break;
      default: break;
    }
    if (*status) {
      gui::text_wrapped(status);
    }

    gui::separator();
    gui::checkbox(fan::tr("stdout"), &logs_show_out);
    gui::same_line();
    gui::checkbox(fan::tr("stderr"), &logs_show_err);
    gui::same_line();
    gui::checkbox(fan::tr("Follow"), &logs_follow);
    // copy and clear at the end of the same line, on the next one when there is no room
    f32_t log_button = gui::get_frame_height();
    gui::same_line();
    if (gui::get_content_region_avail().x < log_button * 2.f + 6.f) {
      gui::new_line();
    }
    gui::set_cursor_pos_x(gui::get_cursor_pos_x() + std::max(gui::get_content_region_avail().x - log_button * 2.f - 6.f, 0.f));
    if (gui::icon_button("##logs_copy", icon_e::copy, "Copy all", log_button)) {
      engine.window.set_clipboard(remote_logs.all_text(logs_show_out, logs_show_err));
      gui::notify(fan::tr("Copied"), gui::notice_e::done);
    }
    gui::same_line(0, 6.f);
    if (gui::icon_button("##logs_clear", icon_e::trash, "Clear", log_button)) {
      remote_logs.clear_lines();
    }
    settings_hint("Click a line to copy it");

    // the whole history stays in memory, only the rows on screen are drawn. It takes the rest of the panel, but at
    // least about 16 lines: in a small panel it was two lines high, the panel scrolls down to it instead
    std::uint64_t revision = remote_logs.current_revision();
    f32_t log_height = std::max(gui::get_content_region_avail().y, gui::get_text_line_height_with_spacing() * 16.f);
    if (gui::begin_child("##remote_log", fan::vec2(0, log_height), false, gui::window_flags_horizontal_scrollbar)) {
      gui::text_scale_t mono(0.85f, gui::font::mono);
      if (gui::is_window_hovered() && gui::get_io().MouseWheel > 0.f) {
        logs_follow = false; // scrolling up means reading, don't pull it back down
      }
      f32_t pitch = gui::get_text_line_height_with_spacing();
      f32_t gap = pitch - gui::get_text_line_height();
      f32_t view_height = gui::get_window_size().y;
      f32_t scroll = gui::get_scroll_y();
      remote_logs.visit(logs_show_out, logs_show_err, [&](std::size_t count, auto line_at) {
        std::size_t first = std::min<std::size_t>(count, (std::size_t)std::max(0.f, scroll / pitch));
        std::size_t last = std::min<std::size_t>(count, first + (std::size_t)(view_height / pitch) + 3);
        if (first > 0) {
          gui::dummy(fan::vec2(0, first * pitch - gap));
        }
        for (std::size_t i = first; i < last; ++i) {
          const auto& line = line_at(i);
          bool is_err = line.stream == 2;
          if (is_err) {
            gui::push_style_color(gui::col_text, fan::vec4(1.f, 0.45f, 0.4f, 1.f));
          }
          gui::push_id((int)i);
          if (gui::selectable(line.text.empty() ? " " : line.text)) {
            engine.window.set_clipboard(line.text);
            gui::notify(fan::tr("Copied"), gui::notice_e::done);
          }
          gui::pop_id();
          if (is_err) {
            gui::pop_style_color();
          }
        }
        if (last < count) {
          gui::dummy(fan::vec2(0, (count - last) * pitch - gap));
        }
        if (logs_follow && revision != logs_seen_revision) {
          gui::set_scroll_y(count * pitch);
        }
      });
      logs_seen_revision = revision;
    }
    gui::end_child();
  }

  // any channel we are in but don't host
  bool is_in_other_channel() const {
    return std::any_of(ecps_backend.channel_info.begin(), ecps_backend.channel_info.end(), [](const auto& channel) {
      return !ecps_backend.is_hosting_channel(channel.channel_id);
    });
  }

  // a host we are connected to lets MIDI in, no stream needed
  bool can_midi_host() const {
    return std::any_of(ecps_backend.channel_info.begin(), ecps_backend.channel_info.end(), [](const auto& channel) {
      return !ecps_backend.is_hosting_channel(channel.channel_id) &&
        (channel.flag & ecps_backend_t::ProtocolChannel::ScreenShare::ChannelFlag::MidiControl);
    });
  }

  // the MIDI tab is shown only when MIDI is in use here: a keyboard on this computer, sending or letting viewers
  // play, or someone in the channel playing. The keyboards are looked for in the background meanwhile
  bool midi_tab_wanted(ecps_backend_t::Protocol_ChannelID_t channel_id) {
    auto now = std::chrono::steady_clock::now();
    if (now >= midi_scan_at) {
      midi_scan_at = now + std::chrono::seconds(3);
      midi_io.request_scan();
    }
    if (send_midi || send_midi_viewers || allow_midi || !midi_io.devices().empty()) {
      return true;
    }
    auto it = ecps_backend.channel_sessions.find(channel_id.i);
    if (it != ecps_backend.channel_sessions.end()) {
      for (const auto& s : it->second) {
        if (ecps_backend.midi_level((std::uint32_t)s.session_id.i) >= 0.f) {
          return true;
        }
      }
    }
    return false;
  }

  void render_midi_tab() {
    // the keyboards are listed and opened on a worker thread, a busy driver must not stop the window
    auto now = std::chrono::steady_clock::now();
    if (now >= midi_scan_at) {
      midi_scan_at = now + std::chrono::seconds(3);
      midi_io.request_scan();
    }

    settings_section_icon(icon_e::speaker, fan::tr("This computer"));
    auto devices = midi_io.devices();
    if (!midi_io.has_scanned()) {
      gui::text_wrapped_disabled(fan::tr("Looking for MIDI keyboards..."));
    }
    else if (devices.empty()) {
      gui::text_wrapped_disabled(fan::tr("No MIDI keyboard found on this computer"));
    }
    for (const auto& name : devices) {
      gui::text_wrapped(name);
    }
    if (midi_to_host.load() || midi_to_viewers.load()) {
      gui::text_wrapped_disabled(midi_io.is_open() ? fan::tr("Keyboard connected") : midi_io.is_busy() ? fan::tr("Connecting to the keyboard...") : fan::tr("Keyboard not connected"));
    }
    else {
      gui::text_wrapped_disabled(fan::tr("The keyboard is opened when you send"));
    }

    settings_section_icon(icon_e::speaker, fan::tr("Hear MIDI on this computer"));
    gui::checkbox(fan::tr("Play MIDI from the host"), &play_host_midi);
    if (gui::checkbox(fan::tr("Let viewers play MIDI here"), &allow_midi)) {
      sent_channel_flags.clear();
    }
    gui::text_wrapped_disabled(fan::tr("Other users' keyboards play through this computer's speakers. No stream needed."));
    if (gui::slider(fan::tr("Volume"), &midi_volume, 0.f, 2.f, gui::slider_flags_always_clamp)) {
      midi_host.player.set_volume(midi_volume);
    }

    settings_section_icon(icon_e::speaker, fan::tr("Send my keyboard"));
    gui::checkbox(fan::tr("To the host"), &send_midi);
    if (send_midi) {
      if (!is_in_other_channel()) {
        gui::text_wrapped_disabled(fan::tr("Join another user's channel first"));
      }
      else if (!can_midi_host()) {
        gui::text_wrapped_disabled(fan::tr("Waiting for the host to tick \"Let viewers play MIDI here\""));
      }
      else {
        gui::text_wrapped_disabled(fan::tr("Sending to the host"));
      }
    }
    gui::checkbox(fan::tr("To everyone in my channel"), &send_midi_viewers);
    if (send_midi_viewers) {
      gui::text_wrapped_disabled(ecps_backend.is_hosting_any_channel()
        ? fan::tr("Sending to the viewers in your channel")
        : fan::tr("You don't have a channel of your own yet"));
    }

    settings_section_icon(icon_e::speaker, fan::tr("Piano"));
    gui::checkbox(fan::tr("Show piano"), &show_midi_piano);
    if (show_midi_piano) {
      render_midi_piano();
    }
  }

  // the host's keyboard goes to everyone in the channels it hosts, streaming or not
  void send_viewers_midi(std::uint8_t status, std::uint8_t data1, std::uint8_t data2) {
    ecps_backend_t::Protocol_C2S_t::Channel_ScreenShare_Share_InformationToViewMidi_t rest;
    rest.Status = status;
    rest.Data1 = data1;
    rest.Data2 = data2;
    backend_queue([rest]() -> fan::event::task_t {
      // our own piano meter in the users list
      ecps_backend.note_midi((std::uint32_t)ecps_backend.session_id.i, rest.Status, rest.Data2);
      for (const auto& channel : ecps_backend.channel_info) {
        if (ecps_backend.is_hosting_channel(channel.channel_id)) {
          auto packet = rest;
          packet.ChannelID = channel.channel_id;
          packet.ChannelSessionID = channel.session_id;
          if (auto sent = co_await ecps_expected(ecps_backend.tcp_write(ecps_backend_t::Protocol_C2S_t::Channel_ScreenShare_Share_InformationToViewMidi, &packet, sizeof(packet))); !sent) {
            co_return;
          }
        }
      }
    });
  }

  // one keyboard feeds both directions: to the host while it allows MIDI, to the viewers of our channel.
  // when a direction ends nothing may keep ringing on the other side
  void update_midi_forward() {
    bool to_host = send_midi && can_midi_host();
    bool to_viewers = send_midi_viewers && ecps_backend.is_hosting_any_channel();
    bool was_to_host = midi_to_host.exchange(to_host);
    bool was_to_viewers = midi_to_viewers.exchange(to_viewers);
    if (!midi_io_started) {
      midi_io_started = true;
      midi_io.start([this](std::uint8_t status, std::uint8_t data1, std::uint8_t data2) {
        track_local_note(status, data1, data2);
        if (midi_to_host.load()) {
          send_host_midi(status, data1, data2);
        }
        if (midi_to_viewers.load()) {
          send_viewers_midi(status, data1, data2);
        }
      });
    }
    bool want = to_host || to_viewers;
    midi_io.set_wanted(want);
    if (!want) {
      for (auto& key : local_down) {
        key = false;
      }
    }
    for (std::uint8_t channel = 0; channel < 16; ++channel) {
      if (was_to_host && !to_host) {
        send_host_midi(0xB0 | channel, 64, 0);
        send_host_midi(0xB0 | channel, 123, 0);
      }
      if (was_to_viewers && !to_viewers) {
        send_viewers_midi(0xB0 | channel, 64, 0);
        send_viewers_midi(0xB0 | channel, 123, 0);
      }
    }
  }
