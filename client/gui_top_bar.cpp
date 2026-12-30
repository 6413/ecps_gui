// The bar on top (gui/top_bar_component.h, gui/top_bar_state.h)
#include "gui_std.h" // precompiled, first
#include "ecps_app.h"

// ---- gui/top_bar_state.h

void render_thread_t::ecps_gui_t::save_ui_config() {
    fan::json ui = fan::json::object();
    ui["compact_bar"] = top_bar_compact;
    ui["autohide"] = ui_autohide;
    ui["keep_toolbar"] = keep_stream_toolbar;
    ui["preview_size"] = preview_fraction;
    ui["hdr_light"] = hdr_exposure;
    ui["preview_fps"] = preview_fps;
    ui["encode_on_gpu"] = encode_on_gpu;
    ui["video_codec"] = video_codec;
    ui["sharp_text"] = sharp_text;
    ui["draw_overlay"] = draw_overlay;
    ui["pen_on"] = pen_on;
    ui["pen_color"] = pen_color;
    ui["pen_size"] = pen_size;
    ui["lossless"] = lossless;
    ui["decode_on_gpu"] = decode_on_gpu;
  ui["phone_upload"] = phone_upload_enabled;
    ui["picture_compress"] = picture_compress;
    ui["picture_quality"] = picture_quality;
    ui["picture_compress_asked"] = picture_compress_asked;
    ui["show_own_stream"] = show_own_stream;
    ui["own_preview_corner"] = own_preview_corner;
    ui["own_preview_size"] = own_preview_size;
    ui["own_preview_x"] = own_preview_at.x;
    ui["own_preview_y"] = own_preview_at.y;
    ui["people_on"] = people_on;
    ui["people_shape"] = people_shape;
    ui["people_floating"] = people_floating;
    ui["people_bottom"] = people_bottom;
    ui["people_names"] = people_names;
    ui["people_scale"] = people_scale;
    ui["people_x"] = people_at.x;
    ui["people_y"] = people_at.y;
    ui["animations"] = animations;
    ui["show_stream_stats"] = show_stream_stats;
    ui["preview_own_share"] = preview_own_share;
    ui["share_camera"] = stream_settings.share_camera;
    ui["bar_details"] = top_bar_stats_mode;
    ui["auto_update"] = auto_update;
    ui["mini_width"] = mini_player_size.x;
    ui["mini_height"] = mini_player_size.y;
    ui["language"] = ui_language;
    write_to_config("ui", ui);
  }

void render_thread_t::ecps_gui_t::update_automatically() {
    // The page of a server: loading it again ends a share (the browser asks for the screen anew) and the sound until a
    // click, so only while nothing goes on in it. Not in its first minute: a browser that keeps giving out its old copy
    // would load it over and over
    if (auto_update && updater_t::from_server && updater.state.load() == updater_t::state_e::available &&
      ecps_backend.connected && ecps_backend.channel_list_received && ecps_backend.channel_info.empty() && !ecps_backend.coming_back() && startup_ms() > 60'000) {
      updater.start_update();
      return;
    }
    if (!auto_update || !updater_t::self_updates() || updater.state.load() != updater_t::state_e::available) {
      return;
    }
    updater.start_update();
  }

void render_thread_t::ecps_gui_t::set_ui_autohide(bool on) {
    ui_autohide = on;
    autohide_visible_until = std::chrono::steady_clock::now() + std::chrono::milliseconds(2500);
    if (on) {
      window_handler.main_tab = 1;
      window_handler.current_tab = 1;
    }
    save_ui_config();
  }

void render_thread_t::ecps_gui_t::update_selected_channel() {
    if (ecps_backend.channel_info.empty()) {
      return;
    }
    if (selected_channel_id.i != (uint16_t)-1) {
      bool joined = ecps_backend.is_channel_joined(selected_channel_id);
      bool listed = ecps_backend.is_channel_available(selected_channel_id);
      if (joined || listed || !ecps_backend.channel_list_received) {
        return;
      }
    }
    for (const auto& channel : ecps_backend.channel_info) {
      if (ecps_backend.is_hosting_channel(channel.channel_id)) {
        selected_channel_id = channel.channel_id;
        return;
      }
    }
    selected_channel_id = ecps_backend.channel_info.front().channel_id;
  }

void render_thread_t::ecps_gui_t::update_auto_show() {
    std::string auto_join = auto_join_here();
    if (auto_join.empty()) {
      return;
    }
    std::uint32_t me = (std::uint32_t)ecps_backend.session_id.i;
    for (const auto& channel : ecps_backend.channel_info) {
      if (ecps_backend.is_hosting_channel(channel.channel_id) || channel_name_of(channel.channel_id) != auto_join) {
        continue;
      }
      std::uint32_t key = (std::uint32_t)channel.channel_id.i;
      std::vector<std::uint32_t> others;
      for (std::uint32_t session : ecps_backend.streamers_of(channel.channel_id)) {
        if (session != me) {
          others.push_back(session);
        }
      }
      if (others.empty()) {
        auto_shown.erase(key);
        continue;
      }
      if (!auto_shown.insert(key).second) {
        continue;
      }
      selected_channel_id = channel.channel_id;
      set_watch(channel.channel_id, others.front(), true);
      if (window_handler.current_tab == 0) {
        window_handler.main_tab = 1;
      }
    }
  }

void render_thread_t::ecps_gui_t::report_display_sizes() {
    auto& io = gui::get_io();
    auto* viewport = gui::get_main_viewport();
    fan::vec2i window_size = owner->engine.window.get_size();
    std::array<f32_t, 8> now = {
      (f32_t)window_size.x, (f32_t)window_size.y, io.DisplaySize.x, io.DisplaySize.y,
      io.DisplayFramebufferScale.x, io.DisplayFramebufferScale.y, viewport->size.x, viewport->size.y
    };
    if (now == last_display_sizes) {
      return;
    }
    last_display_sizes = now;
  #if ecps_debug_prints >= 1
    fan::print("display: window", window_size.x, "x", window_size.y, "imgui display", io.DisplaySize.x, "x", io.DisplaySize.y,
      "framebuffer scale", io.DisplayFramebufferScale.x, "x", io.DisplayFramebufferScale.y,
      "main viewport", viewport->size.x, viewport->size.y);
  #endif
  }

// ---- gui/top_bar_component.h

template <typename Gui>
void render_thread_t::ecps_gui_t::top_bar_t<Gui>::render_nav_bar(fan::vec2 area_pos, f32_t width, f32_t bar_height, f32_t y_offset, f32_t fade, bool overlay) {
    using state_e = updater_t::state_e;
    auto* list = gui::get_window_draw_list();
    f32_t frame_height = gui::get_frame_height();
    std::uint32_t alpha = (std::uint32_t)(std::clamp(fade, 0.f, 1.f) * 255.f);
    auto faded = [alpha](std::uint32_t color) {
      return (color & 0x00ffffffu) | ((((color >> 24) * alpha) / 255u) << 24);
    };
    // a dark strip with a faint line under it: the accent is kept for what can be pressed
    fan::vec2 top = area_pos + fan::vec2(0, y_offset > 0 ? 0 : 0);
    list->add_rect_filled(top, top + fan::vec2(width, bar_height), faded(Gui::bar_u32));
    list->add_line(top + fan::vec2(0, bar_height), top + fan::vec2(width, bar_height), faded(0x18ffffffu), 1.f);

    f32_t row_y = (bar_height - frame_height) * 0.5f + y_offset;
    f32_t text_y = (bar_height - gui::get_font_size()) * 0.5f + y_offset;

    // no tabs: the main view (the stream with its panels) is all there is, Debug is one of the panels
    // (Settings > Theme > Debug panel). What goes out and comes in is written from the left
    gui::set_cursor_pos(fan::vec2(6.f, row_y));
    gui::dummy(fan::vec2(0, frame_height));
    gui::same_line(0, 6.f);
    fan::vec2 after_tabs = gui::get_cursor_pos();

    // at the right, from the edge in: the pin, your name, the menu, then notes about updates and the name
    f32_t right = width - 10.f;
    f32_t pin_size = frame_height;
    right -= pin_size;
    gui::set_cursor_pos(fan::vec2(right, row_y));
    fan::vec2 pin_at = gui::get_cursor_screen_pos();
    bool pin_clicked = gui::invisible_button("##pin_interface", fan::vec2(pin_size, pin_size));
    bool pin_hovered = gui::is_item_hovered();
    if (pin_hovered) {
      gui::set_tooltip(overlay
        ? fan::tr("Pin the bar")
        : fan::tr("Unpin: hide the bar in Stream View"));
      list->add_circle_filled(pin_at + fan::vec2(pin_size, pin_size) * 0.5f, pin_size * 0.5f, faded(gui::widget_palette.surface_hover));
    }
    {
      // a push pin: round head, short body, needle. Blue while pinned
      fan::vec2 c = pin_at + fan::vec2(pin_size, pin_size) * 0.5f;
      f32_t u = pin_size * 0.11f;
      std::uint32_t color = faded(!overlay ? (pin_hovered ? Gui::accent_hover_u32 : Gui::accent_u32) : (pin_hovered ? 0xffffffffu : 0xff9a9a9au));
      list->add_circle_filled(c + fan::vec2(u * 1.4f, -u * 1.4f), u * 1.5f, color);
      list->add_line(c + fan::vec2(u * 1.4f, -u * 1.4f), c + fan::vec2(-u * 0.6f, u * 0.6f), color, u * 1.3f);
      list->add_line(c + fan::vec2(-u * 1.6f, -u * 0.2f), c + fan::vec2(u * 0.2f, u * 1.6f), color, u * 0.9f);
      list->add_line(c + fan::vec2(-u * 0.6f, u * 0.6f), c + fan::vec2(-u * 3.f, u * 3.f), color, u * 0.5f);
    }
    if (pin_clicked) {
      gui.set_ui_autohide(!overlay);
    }

    std::string name = ecps_backend.get_current_username();
    right -= 14.f + gui::calc_text_size(name).x;
    gui::set_cursor_pos(fan::vec2(right, text_y));
    gui::text(gui::palette_color(gui::widget_palette.accent_text), name);
    if (gui::is_item_clicked()) {
      gui.username_popup_requested = true;
    }
    if (gui::is_item_hovered()) {
      gui::set_mouse_cursor(gui::mouse_cursor_hand);
      gui::set_tooltip(fan::tr("Click to change your name, right-click for your profile"));
      if (fan::window::is_mouse_clicked(1)) {
        gui.open_profile_settings();
      }
    }

    // your picture before your name
    {
      f32_t size = std::round(frame_height * 0.8f);
      right -= 8.f + size;
      gui::set_cursor_pos(fan::vec2(right, (bar_height - size) * 0.5f + y_offset));
      if (gui.render_avatar("##bar_avatar", 0, name, size, true)) {
        gui.open_profile_settings();
      }
      if (gui::is_item_hovered()) {
        gui::set_tooltip(fan::tr("Your profile"));
      }
    }

    // the connection, before the name: a green dot when connected, amber with "Reconnecting..." when it was lost,
    // grey with "Offline" when there is no server. Not connected, a click opens the server dialog. Watching a stream,
    // how it comes in counts too, and a click shows the numbers over the picture
    {
      bool online = ecps_backend.connected && ecps_backend.session_id.i != 0;
      bool has_server = !ecps_backend.ip.empty();
      std::string label = online ? std::string() : has_server ? fan::tr("Reconnecting...") : fan::tr("Offline");
      // connected: signal bars, fewer and warmer as the ping grows (green, amber over 80 ms, red over 150 ms)
      f32_t ping = (f32_t)ecps_backend.ping_ms;
      int bars = ping <= 0.f || ping < 80.f ? 3 : ping < 150.f ? 2 : 1;
      int quality = online ? gui.perf_log.quality : -1; // -1: nothing is watched
      if (quality >= 0) {
        bars = std::min(bars, 3 - quality);
      }
      // the numbers are about a stream: with none there is nothing a click could show
      bool has_stats = quality >= 0 || (online && ecps_backend.is_streaming_to_any_channel());
      std::uint32_t color = !online ? (has_server ? 0xff30b0ffu : 0xff909090u)
        : bars == 3 ? 0xff60d060u : bars == 2 ? 0xff30b0ffu : 0xff5050ffu;
      f32_t dot = 4.f;
      f32_t font = gui::get_font_size();
      f32_t signal = font * 1.15f;
      f32_t box_width = online ? signal : dot * 2.f + 6.f + gui::calc_text_size(label).x;
      right -= 12.f + box_width;
      gui::set_cursor_pos(fan::vec2(right, text_y));
      fan::vec2 at = gui::get_cursor_screen_pos();
      bool clicked = gui::invisible_button("##connection_status", fan::vec2(box_width, font));
      if (gui::is_item_hovered()) {
        std::string where = gui.drop_down_server.current_name();
        if (!online || has_stats) {
          gui::set_mouse_cursor(gui::mouse_cursor_hand);
        }
        std::string info;
        if (online) {
          if (quality >= 0) {
            static constexpr const char* words[] = {"good", "some loss", "bad"};
            info = fan::trf("Connection {}: {} ms ping, {}% packets and {}% frames lost in the last second, {} fps",
              fan::tr(words[quality]), (int)ping, fan::number_text(gui.perf_log.quality_packet_loss, 1),
              fan::number_text(gui.perf_log.quality_frame_loss, 1), fan::number_text(gui.debug_sample.decoded_fps, 0)) + "\n";
          }
          else if (ping > 0.f) {
            info = fan::trf("Ping {} ms", fan::number_text(ping, 0)) + "\n";
          }
          info += fan::trf("Connected to {}", where);
          if (has_stats) {
            info += "\n";
            info += fan::tr(gui.show_stream_stats ? "Click to hide the stats over the stream" : "Click to show the stats over the stream");
          }
        }
        gui::set_tooltip(online ? info
          : has_server ? fan::trf("Lost the connection to {}, trying again. Click to pick a server", where)
          : std::string(fan::tr("Not connected. Click to connect to a server")));
      }
      if (clicked && !online) {
        gui.drop_down_server.toggle_render_server_connect = true;
      }
      else if (clicked && has_stats) {
        gui.show_stream_stats = !gui.show_stream_stats;
        gui.save_ui_config();
      }
      if (online) {
        // a dot and three arcs above it, opening upwards
        fan::vec2 base = at + fan::vec2(signal * 0.5f, font * 0.92f);
        f32_t thickness = std::max(1.5f, font * 0.13f);
        std::uint32_t off = 0x50ffffffu;
        list->add_circle_filled(base, thickness * 0.85f, faded(color), 8);
        for (int i = 0; i < 3; ++i) {
          f32_t r = font * (0.3f + 0.27f * i);
          list->path_arc_to(base, r, -3.14159265f * 0.75f, -3.14159265f * 0.25f, 10);
          list->path_stroke(faded(i < bars ? color : off), 0, thickness);
        }
      }
      else {
        list->add_circle_filled(at + fan::vec2(dot, font * 0.5f), dot, faded(color), 12);
        list->add_text(at + fan::vec2(dot * 2.f + 6.f, 0.f), faded(color), label.c_str());
      }
    }

    // three dots: updates and what the bar shows are in its menu, looked at too rarely for a place here
    right -= 6.f + frame_height;
    gui::set_cursor_pos(fan::vec2(right, row_y));
    {
      fan::vec2 at = gui::get_cursor_screen_pos();
      if (gui::invisible_button("##top_bar_more", fan::vec2(frame_height, frame_height))) {
        gui::open_popup("##top_bar_menu");
      }
      bool hovered = gui::is_item_hovered();
      fan::vec2 c = at + fan::vec2(frame_height * 0.5f, frame_height * 0.5f);
      if (hovered) {
        gui::set_tooltip(fan::tr("Menu"));
        list->add_circle_filled(c, frame_height * 0.5f, faded(gui::widget_palette.surface_hover));
      }
      for (int i = -1; i <= 1; ++i) {
        list->add_circle_filled(c + fan::vec2(0.f, i * frame_height * 0.19f), std::max(1.5f, frame_height * 0.065f),
          faded(hovered ? 0xffffffffu : 0xffb0b0b0u), 10);
      }
      // the About popup drops down from the bar's bottom edge, its right side lined up with the dots
      about_anchor = fan::vec2(at.x + frame_height, top.y + bar_height);
    }

    // the version, dim. A click opens the same dropdown. A narrow window needs the room for what goes out and comes in
    {
      std::string version = std::string("v") + ecps_version + (ecps_update_marker[0] ? std::string(" [") + ecps_update_marker + "]" : std::string());
      fan::vec2 size = gui::calc_text_size(version);
      if (width > gui::get_font_size() * 40.f) {
        right -= 8.f + size.x;
        gui::set_cursor_pos(fan::vec2(right, row_y));
        fan::vec2 at = gui::get_cursor_screen_pos();
        if (gui::invisible_button("##top_bar_version", fan::vec2(size.x, frame_height))) {
          gui.about_popup_requested = true;
        }
        bool hovered = gui::is_item_hovered();
        if (hovered) {
          gui::set_tooltip(fan::tr("About and updates"));
        }
        list->add_text(fan::vec2(at.x, at.y + text_y - row_y), faded(hovered ? 0xffffffffu : 0xff9a9a9au), version.c_str());
      }
    }

    // an update to get: a download icon in the accent colour next to the version, it opens the same dropdown
    if (updater.state.load() == state_e::available) {
      f32_t icon_box = frame_height;
      right -= 6.f + icon_box;
      gui::set_cursor_pos(fan::vec2(right, row_y));
      fan::vec2 at = gui::get_cursor_screen_pos();
      bool clicked = gui::invisible_button("##update_available", fan::vec2(icon_box, icon_box));
      bool hovered = gui::is_item_hovered();
      // a slow bob so it gets noticed without blinking
      f64_t seconds = std::chrono::duration<f64_t>(std::chrono::steady_clock::now().time_since_epoch()).count();
      f32_t bob = hovered ? 0.f : (f32_t)std::sin(std::fmod(seconds, 1000.0) * 3.0) * icon_box * 0.04f;
      gui::draw_icon(list, Gui::icon_e::download, at + fan::vec2(icon_box * 0.5f, icon_box * 0.5f + bob), icon_box * 0.78f,
        faded(hovered ? Gui::accent_hover_u32 : Gui::accent_u32));
      if (hovered) {
        gui::set_tooltip(fan::trf("Update available: {}. Click to update", updater.latest()));
      }
      if (clicked) {
        gui.about_popup_requested = true;
      }
    }

    // something about updates that needs a look, or just happened
    const char* hint = nullptr;
    fan::color hint_color(1.f, 1.f, 1.f, 1.f);
    switch (updater.state.load()) {
      case state_e::building: hint = fan::tr("updating..."); hint_color = gui::palette_color(gui::widget_palette.accent_text); break;
      case state_e::ready: hint = updater.held.load() ? fan::tr("update is ready") : fan::tr("updating..."); hint_color = fan::color(0.15f, 1.f, 0.3f, 1.f); break;
      case state_e::failed:
      case state_e::build_failed: hint = fan::tr("update failed"); hint_color = fan::color(1.f, 0.25f, 0.2f, 1.f); break;
      default: break;
    }
    // while it updates, how far it is: "updating: Downloading 12.3 / 45.6 MB (27%)"
    std::string update_progress;
    if (updater.state.load() == state_e::building) {
      update_progress = updater.progress();
      if (!update_progress.empty()) {
        update_progress = fan::trf("updating: {}", update_progress);
        hint = update_progress.c_str();
      }
    }
    std::string update_notice = updater.update_notice();
    std::string notice = gui.username_notice_text();
    for (const auto& [text, color, opens_about] : {
      std::tuple<std::string, fan::color, bool>{hint ? std::string(hint) : std::string(), hint_color, true},
      std::tuple<std::string, fan::color, bool>{update_notice, fan::color(0.15f, 1.f, 0.3f, 1.f), false},
      std::tuple<std::string, fan::color, bool>{notice, fan::color(1.f, 0.3f, 0.2f, 1.f), false},
    }) {
      if (text.empty()) {
        continue;
      }
      right -= 18.f + gui::calc_text_size(text).x;
      gui::set_cursor_pos(fan::vec2(right, text_y));
      gui::text(color, text);
      if (opens_about && gui::is_item_clicked()) {
        gui.about_popup_requested = true;
      }
    }

    // no share button here: the bar over the stream has it, two of them were on screen at once
    // where you are, first from the left. Not while the channel's own panel is right under it with the same name
    bool named_below = !overlay && gui.panel_shown(Gui::side_channels) && !gui.window_handler.channels_browsing;
    if (!named_below && ecps_backend.is_channel_joined(gui.selected_channel_id)) {
      for (const auto& channel : ecps_backend.available_channels) {
        if (channel.channel_id.i != gui.selected_channel_id.i) {
          continue;
        }
        f32_t room = std::min(right - 20.f - after_tabs.x, gui::get_font_size() * 14.f);
        if (room > gui::get_font_size() * 3.f) {
          std::string channel_name = channel.name;
          std::string shown = gui::fit_title(channel_name, room);
          gui::set_cursor_pos(fan::vec2(after_tabs.x, text_y));
          gui::text(shown);
          if (shown != channel_name && gui::is_item_hovered()) {
            gui::set_tooltip(channel_name);
          }
          after_tabs.x += gui::calc_text_size(shown).x + 18.f;
        }
        break;
      }
    }

    if (!gui.top_bar_compact) {
      gui::set_cursor_pos(fan::vec2(after_tabs.x, text_y));
      this->render_share_chips(right - 20.f - after_tabs.x);
    }

    if (gui::begin_popup("##top_bar_menu")) {
      gui::text_disabled(std::string("ECPS v") + ecps_version);
      if (gui::menu_item(fan::tr("About and updates"))) {
        gui.about_popup_requested = true;
      }
      gui::separator();
      if (gui::menu_item(fan::tr("Show network speed"), {}, !gui.top_bar_compact)) {
        gui.top_bar_compact = !gui.top_bar_compact;
        gui.save_ui_config();
      }
      if (gui::menu_item(fan::tr("Show picture size and fps"), {}, gui.top_bar_stats_mode != 0)) {
        gui.top_bar_stats_mode = gui.top_bar_stats_mode ? 0 : 1;
        gui.save_ui_config();
      }
      gui::end_popup();
    }
  }

template <typename Gui>
void render_thread_t::ecps_gui_t::top_bar_t<Gui>::render_autohide_bar(fan::vec2 area_pos, fan::vec2 area_size, bool always) {
    gui.autohide_bar_bottom = 0.f;
    if (!gui.ui_autohide && !always) {
      return;
    }
    auto& io = gui::get_io();
    f32_t frame_height = gui::get_frame_height();
    f32_t bar_height = frame_height + 18.f;

    // a thin strip brings it back, once it is there the whole bar keeps it
    f32_t reach = gui.autohide_alpha > 0.05f ? bar_height + 16.f : frame_height * 0.9f;
    bool mouse_near = io.MousePos.x >= area_pos.x && io.MousePos.x <= area_pos.x + area_size.x &&
      io.MousePos.y >= area_pos.y && io.MousePos.y <= area_pos.y + reach;
    auto now = std::chrono::steady_clock::now();
    if (mouse_near || gui.autohide_bar_active) {
      gui.autohide_visible_until = now + std::chrono::milliseconds(1200);
    }
    f32_t target = now < gui.autohide_visible_until ? 1.f : 0.f;
    gui.autohide_alpha += (target - gui.autohide_alpha) * std::min(1.f, io.DeltaTime * 14.f);
    if (target == 0.f && gui.autohide_alpha < 0.02f) {
      gui.autohide_alpha = 0.f;
      return; // no window at all, so nothing blocks the stream under it
    }
    gui.autohide_bar_bottom = area_pos.y + (bar_height + 2.f) * gui.autohide_alpha;

    gui::set_next_window_pos(area_pos);
    gui::set_next_window_size(fan::vec2(area_size.x, bar_height + 2.f));
    gui::push_style_var(gui::style_var_window_padding, fan::vec2(0, 0));
    gui::push_style_var(gui::style_var_window_border_size, 0.f);
    gui::push_style_var(gui::style_var_alpha, std::max(gui.autohide_alpha, 0.02f));
    if (gui::begin("##autohide_bar", nullptr,
      gui::window_flags_topmost | gui::window_flags_no_decoration | gui::window_flags_no_background | gui::window_flags_no_move |
      gui::window_flags_no_saved_settings | gui::window_flags_no_docking | gui::window_flags_no_focus_on_appearing |
      gui::window_flags_no_nav | gui::window_flags_no_scroll_with_mouse)) {
      this->render_nav_bar(gui::get_window_pos(), area_size.x, bar_height, 0.f, gui.autohide_alpha, true);
      gui.autohide_bar_active = gui::is_any_item_active() || gui::is_popup_open("##top_bar_menu");
    }
    gui::end();
    gui::pop_style_var(3);
  }

template <typename Gui>
void render_thread_t::ecps_gui_t::top_bar_t<Gui>::render_top_bar() {
    gui.report_display_sizes();
    f32_t bar_height = gui::get_frame_height() + 18.f;
    this->render_nav_bar(gui::get_window_pos(), gui::get_window_size().x, bar_height, 0.f, 1.f, false);
    gui::set_cursor_pos(fan::vec2(gui::get_style().WindowPadding.x, bar_height + 10.f));
    this->render_about_popup();
    // the password and new channel popups are drawn by the main window once a frame (it ran here too: every
    // popup came out twice, with clashing ids)
  }

template <typename Gui>
void render_thread_t::ecps_gui_t::top_bar_t<Gui>::render_release_notes(const std::vector<updater_t::release_notes_t>& changes, f32_t max_height) {
    f32_t width = std::max(gui::get_content_region_avail().x, gui::get_font_size() * 21.f);
    f32_t spacing = gui::get_style().ItemSpacing.y;
    f32_t indent = gui::get_font_size() * 0.9f;
    // the height the wrapped lines take, the list scrolls only past max_height
    f32_t height = 0.f;
    for (const auto& release : changes) {
      height += gui::get_text_line_height_with_spacing();
      for (const auto& text : release.lines) {
        height += gui::calc_text_size(text, nullptr, false, width - indent - 16.f).y + spacing;
      }
    }
    height = std::min(max_height, height + 4.f);
    if (gui::begin_child("##release_notes", fan::vec2(width, height), false)) {
      auto* list = gui::get_window_draw_list();
      f32_t dot = std::max(2.f, gui::get_font_size() * 0.12f);
      for (const auto& release : changes) {
        gui::text_disabled(release.version);
        for (const auto& text : release.lines) {
          // a drawn dot: the font has no bullet character, it showed as "?"
          fan::vec2 at = gui::get_cursor_screen_pos();
          list->add_circle_filled(fan::vec2(at.x + indent * 0.4f, at.y + gui::get_font_size() * 0.55f), dot, gui::get_color_u32(gui::col_text_disabled));
          gui::set_cursor_pos_x(gui::get_cursor_pos_x() + indent);
          gui::push_text_wrap_pos(width - 16.f);
          gui::text(text);
          gui::pop_text_wrap_pos();
        }
      }
    }
    gui::end_child();
  }

template <typename Gui>
void render_thread_t::ecps_gui_t::top_bar_t<Gui>::render_about_popup() {
    if (gui.about_popup_requested) {
      gui.about_popup_requested = false;
      gui::open_popup(fan::tr("About ECPS###about_ecps"));
    }
    // a dropdown under the version, inside the app window: placed every frame and not movable, so it can't be
    // dragged out of the window into an OS window of its own that falls behind the app
    if (about_anchor.y >= 0.f) {
      gui::set_next_window_pos(about_anchor + fan::vec2(0, 4.f), gui::cond_always, fan::vec2(1.f, 0.f));
    }
    // nearly solid: the theme's see-through popups let the stream behind show through the text
    gui::set_next_window_bg_alpha(0.97f);
    if (!gui::begin_popup(fan::tr("About ECPS###about_ecps"),gui::window_flags_no_move | gui::window_flags_no_docking | gui::window_flags_no_saved_settings)) {
      return;
    }
    using state_e = updater_t::state_e;
    gui::text(std::string("ECPS v") + ecps_version + (ecps_update_marker[0] ? std::string(" [") + ecps_update_marker + "]" : std::string()));
    std::string build = updater.build_short();
    gui::text_wrapped_disabled(build.empty() ? updater.build_label() : build);
    // what this version changed, from the GitHub releases' notes: since the old version after an update
    updater.load_changes();
    {
      std::string from;
      auto changes = updater.brought(from);
      if (!changes.empty()) {
        gui::spacing();
        gui::text(from.empty() ? std::string(fan::tr("Recent changes")) : fan::trf("Changes from v{} to v{}", from, std::string(ecps_version)));
        gui::push_id("current_changes");
        render_release_notes(changes, gui::get_font_size() * 11.f);
        gui::pop_id();
      }
      else if (!updater.changes_loaded.load()) {
        gui::text_disabled(fan::tr("Loading changes..."));
      }
    }
    gui::separator();

    switch (updater.state.load()) {
      case state_e::idle:
        if (gui::button(fan::tr("Check for updates"))) {
          updater.check();
        }
        break;
      case state_e::checking:
        gui::text(fan::tr("Checking for updates..."));
        break;
      case state_e::up_to_date:
        gui::text(fan::tr("Up to date"));
        gui::text_wrapped_disabled(updater.build_label());
        if (gui::button(fan::tr("Check again"))) {
          updater.check();
        }
        break;
      case state_e::failed:
        gui::text_wrapped(updater.error());
        if (gui::button(fan::tr("Retry"))) {
          updater.check();
        }
        render_copy_update_error();
        break;
      case state_e::available:
        {
          std::string size = updater.download_size();
          gui::text_wrapped(fan::trf("Update available: {}", updater.latest()) + (size.empty() ? std::string() : " (" + size + ")"));
          auto changes = updater.upcoming();
          if (!changes.empty()) {
            render_release_notes(changes, gui::get_font_size() * 9.f);
          }
        }
        if (updater_t::self_updates()) {
          if (gui::primary_button(fan::tr("Update now"))) {
            updater.start_update();
          }
          if (updater_t::windows) {
            gui::text_wrapped_disabled(fan::tr("Downloads it from GitHub and replaces the files next to this exe. Your settings are kept"));
          }
        }
        else if (updater_t::from_server) {
          if (gui::primary_button(fan::tr("Update now"))) {
            updater.start_update();
          }
          gui::text_wrapped_disabled(fan::tr("Loads the page again. A stream you share ends, the voice chat is cut off for a moment"));
        }
        else if (updater_t::installer() == "pacman") {
          gui::text_wrapped_disabled(fan::tr("Update it the way it was installed: in the ecps_gui/arch folder run makepkg -si"));
        }
        else {
          gui::text_wrapped_disabled(fan::tr("Download it from github.com/6413/ecps_gui"));
        }
        break;
      case state_e::building:
        if (updater_t::windows) {
          gui::text(updater.progress() + "...");
        }
        else {
          std::string progress = updater.progress();
          gui::text(progress.empty() ? std::string(fan::tr("Building the update...")) : progress);
          gui::text_wrapped_disabled(fan::tr("This can take a while. What it does is in ecps_update.log"));
        }
        break;
      case state_e::ready:
        gui::text(updater.held.load() ? fan::trf("Update {} is ready", updater.latest()) : fan::trf("Updating to {}...", updater.latest()));
        if (gui::primary_button(fan::tr("Update now"))) {
          updater.restart();
        }
        break;
      case state_e::build_failed:
        gui::text_wrapped(updater.error());
        if (gui::button(fan::tr("Check again"))) {
          updater.check();
        }
        render_copy_update_error();
        break;
    }
    if (updater_t::self_updates()) {
      gui::separator();
      // the switch takes the width it is given: in a child of a set width, not the popup's, which is 0 on the frame
      // the popup opens (a button 0 wide is an ImGui assert, the crash on opening this)
      f32_t switch_width = std::max(gui::calc_text_size(fan::tr("Update automatically")).x + gui::get_frame_height() * 2.f + 24.f,
        gui::get_content_region_avail().x);
      if (gui::begin_child("##auto_update_row", fan::vec2(switch_width, gui::get_frame_height()), false)) {
        if (gui::settings_switch(fan::tr("Update automatically"), &gui.auto_update,
          fan::tr("Installs updates by itself, even while sharing"))) {
          gui.save_ui_config();
        }
      }
      gui::end_child();
    }
    gui::end_popup();
  }

template <typename Gui>
void render_thread_t::ecps_gui_t::top_bar_t<Gui>::render_copy_update_error() {
    gui::same_line();
    bool copied = std::chrono::steady_clock::now() - update_error_copied_at < std::chrono::milliseconds(1500);
    if (gui::button(copied ? fan::tr("Copied##copy_update_error") : fan::tr("Copy error##copy_update_error"))) {
      std::string text = std::string("ECPS v") + ecps_version + "\n" + updater.build_label() + "\n" + updater.error() + "\n";
      std::ifstream log(updater_t::log_file, std::ios::binary);
      if (log) {
        std::string content((std::istreambuf_iterator<char>(log)), std::istreambuf_iterator<char>());
        // the last 80 lines are where the error is
        std::size_t at = content.size();
        for (int lines = 0; lines < 81 && at > 0; ) {
          if (content[--at] == '\n') {
            ++lines;
          }
        }
        text += std::string("\n--- ") + updater_t::log_file + " ---\n" + content.substr(at == 0 ? 0 : at + 1);
      }
      gloco()->window.set_clipboard(text);
      update_error_copied_at = std::chrono::steady_clock::now();
    }
    if (gui::is_item_hovered()) {
      gui::set_tooltip(fan::tr("Copy the error and update log"));
    }
  }

template <typename Gui>
void render_thread_t::ecps_gui_t::top_bar_t<Gui>::render_share_chips(f32_t room) {
    auto* rt = gui.gui_rt();
    if (!rt) {
      return;
    }
    bool first = true;

    // short: an arrow, and either the bitrate alone or the picture size, the frame rate and the bitrate. Clicking
    // switches between the two. The tooltip always has all of it
    auto chip = [&](bool up, fan::color color, f32_t fps, f32_t kbps, const std::string& size) {
      std::string bitrate = fan::bitrate_text(kbps);
      std::string details = (size.empty() ? std::string() : size + "  ") + fan::number_text(fps, 0) + " fps  " + bitrate;
      std::string text = gui.top_bar_stats_mode ? details : bitrate;
      f32_t arrow = gui::get_font_size() * 0.55f;
      f32_t width = arrow + 6.f + gui::calc_text_size(text).x;
      if (width + (first ? 0.f : 20.f) > room) {
        return;
      }
      if (!first) {
        gui::same_line(0, 20.f);
      }
      fan::vec2 at = gui::get_cursor_screen_pos();
      bool clicked = gui::invisible_button(up ? "##stats_out" : "##stats_in", fan::vec2(width, gui::get_font_size()));
      bool hovered = gui::is_item_hovered();
      fan::vec2 c = at + fan::vec2(arrow * 0.5f, gui::get_font_size() * 0.5f);
      f32_t h = arrow * 0.5f;
      // the bar fades out: the chips are drawn by hand, so they follow its alpha themselves
      auto col = gui::with_style_alpha(color.get_gui_color());
      if (up) {
        gui::get_window_draw_list()->add_triangle_filled(c + fan::vec2(0, -h), c + fan::vec2(h, h * 0.7f), c + fan::vec2(-h, h * 0.7f), col);
      }
      else {
        gui::get_window_draw_list()->add_triangle_filled(c + fan::vec2(-h, -h * 0.7f), c + fan::vec2(h, -h * 0.7f), c + fan::vec2(0, h), col);
      }
      // only the arrow has the colour: whole lines of blue and green were the loudest thing in the window
      gui::get_window_draw_list()->add_text(at + fan::vec2(arrow + 6.f, 0.f), gui::with_style_alpha(hovered ? 0xffffffffu : 0xffa0a0a0u), text.c_str());
      if (clicked) {
        gui.top_bar_stats_mode = gui.top_bar_stats_mode ? 0 : 1;
        gui.save_ui_config();
      }
      if (hovered) {
        gui::set_tooltip((up ? fan::trf("Sending {}", details) : fan::trf("Receiving {}", details)) + "\n" +
          (gui.top_bar_stats_mode ? fan::tr("Click to show only Mb/s") : fan::tr("Click to show the picture size and frame rate")));
      }
      room -= width + (first ? 0.f : 20.f);
      first = false;
    };
    if (ecps_backend.is_streaming_to_any_channel()) {
      chip(true, fan::color(0.3f, 0.6f, 1.f, 1.f), gui.debug_sample.share_fps, gui.debug_sample.share_kbps,
        fan::size_text(rt->screen_encoder.config_.width, rt->screen_encoder.config_.height));
    }
    if (gui.debug_sample.view_pps > 0.5f) {
      chip(false, fan::color(0.2f, 0.85f, 0.4f, 1.f), gui.debug_sample.decoded_fps, gui.debug_sample.view_kbps,
        fan::size_text(rt->screen_decoder.decoded_size.x, rt->screen_decoder.decoded_size.y));
    }
  }

template <typename Gui>
void render_thread_t::ecps_gui_t::top_bar_t<Gui>::render_stream_stats_overlay() {
    if (!gui.show_stream_stats) {
      return;
    }
    auto* rt = gui.gui_rt();
    if (!rt) {
      return;
    }
    struct line_t {
      std::string text;
      fan::color color;
    };
    std::vector<line_t> lines;
    fan::color header(1.f, 1.f, 1.f, 1.f);
    fan::color normal(0.82f, 0.82f, 0.82f, 1.f);
    if (ecps_backend.is_streaming_to_any_channel()) {
      lines.push_back({fan::tr("SENDING"), fan::color(0.55f, 0.8f, 1.f, 1.f)});
      lines.push_back({fan::trf("Encoded as  {} @ {} fps", fan::size_text(rt->screen_encoder.config_.width, rt->screen_encoder.config_.height),
        fan::number_text(gui.debug_sample.share_fps, 0)), normal});
      lines.push_back({fan::trf("Bitrate  {}", fan::bitrate_text(gui.debug_sample.share_kbps)), normal});
      lines.push_back({fan::trf("Capture {} ms, encode {} ms", fan::number_text(stage_times.capture.ms.load(), 1),
        fan::number_text(stage_times.encode.ms.load(), 1)), normal});
    }
    if (gui.debug_sample.view_pps > 0.5f) {
      lines.push_back({fan::tr("RECEIVING"), fan::color(0.55f, 1.f, 0.7f, 1.f)});
      lines.push_back({fan::trf("Picture  {} @ {} fps", fan::size_text(rt->screen_decoder.decoded_size.x, rt->screen_decoder.decoded_size.y),
        fan::number_text(gui.debug_sample.decoded_fps, 0)), normal});
      lines.push_back({fan::trf("Bitrate  {}", fan::bitrate_text(gui.debug_sample.view_kbps)), normal});
      lines.push_back({fan::trf("Decode {} ms, lost packets {}", fan::number_text(stage_times.decode.ms.load(), 1),
        (unsigned long long)(ecps_backend.view.m_stats.Packet_HeadDrop + ecps_backend.view.m_stats.Packet_BodyDrop)), normal});
    }
    if (lines.empty()) {
      lines.push_back({fan::tr("Not sending, not receiving"), normal});
    }

    f32_t width = 0;
    for (const auto& line : lines) {
      width = std::max(width, gui::calc_text_size(line.text).x);
    }
    f32_t line_height = gui::get_text_line_height_with_spacing();
    // The box can be dragged anywhere inside the stream area. Until it is moved it sits at the top left
    fan::vec2 box_size(width + 16.f, lines.size() * line_height + 10.f);
    fan::vec2 area_size = gui::get_window_size();
    fan::vec2 pos = gui.stats_moved ? gui.stats_pos : fan::vec2(6.f, 6.f + gui.stream_top_offset());
    pos.x = std::max(0.f, std::min(pos.x, area_size.x - box_size.x));
    pos.y = std::max(0.f, std::min(pos.y, area_size.y - box_size.y));
    gui::set_cursor_pos(pos);
    gui::invisible_button("##stats_drag", box_size);
    if (gui::is_item_active()) {
      auto delta = gui::get_io().MouseDelta;
      pos.x = std::max(0.f, std::min(pos.x + delta.x, area_size.x - box_size.x));
      pos.y = std::max(0.f, std::min(pos.y + delta.y, area_size.y - box_size.y));
      gui.stats_moved = true;
    }
    if (gui.stats_moved) {
      gui.stats_pos = pos;
    }
    if (gui::is_item_hovered()) {
      gui::set_tooltip(fan::tr("Drag to move"));
    }
    gui::set_cursor_pos(pos);
    fan::vec2 at = gui::get_cursor_screen_pos();
    gui::get_window_draw_list()->add_rect_filled(at, at + box_size, 0xb4000000u, 6.f);
    for (std::size_t i = 0; i < lines.size(); ++i) {
      gui::set_cursor_pos(pos + fan::vec2(8.f, 6.f + i * line_height));
      gui::text(lines[i].color, lines[i].text);
    }
  }

template struct render_thread_t::ecps_gui_t::top_bar_t<render_thread_t::ecps_gui_t>;