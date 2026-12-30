// Main window implementation, out of line.
#include "gui_std.h" // precompiled, first
#include "ecps_app.h"


void render_thread_t::ecps_gui_t::channel_list_window_t::render() {
  auto& gui = *OFFSETLESS(this, ecps_gui_t, window_handler);
  auto& engine = gui.owner->engine;

      if (!p_open) return;

      auto* viewport = gui::get_main_viewport();
      fan::vec2 window_pos = fan::vec2(viewport->work_pos.x, viewport->work_pos.y);
      fan::vec2 window_size = fan::vec2(viewport->work_size.x, viewport->work_size.y);
      gui::set_next_window_pos(window_pos);
      gui::set_next_window_size(window_size);
      gui::set_next_window_bg_alpha(0.99);
      // the chat's field gets the keyboard while its panel still slides in from outside: the window went after it
      gui::set_next_window_scroll(0);
      gui.push_theme();
      if (gui::begin(fan::tr("Channel Browser###channel_browser"), &p_open,
        gui::window_flags_no_docking |
        gui::window_flags_no_saved_settings |
        gui::window_flags_no_move |
        gui::window_flags_no_collapse |
        gui::window_flags_no_background |
        gui::window_flags_no_resize |
        // the side panels reach past the window's padding to its edges, that is nothing to scroll to
        gui::window_flags_no_scrollbar |
        gui::window_flags_no_scroll_with_mouse |
        gui::window_flags_no_title_bar)
        ) {

        // Stream View with the interface hidden: the stream gets the whole window, the bar and the tabs come back
        // near the top edge (drawn over the stream by render_autohide_bar)
        // a tab change that was asked for but not done yet (main_tab is 0 or 2) keeps the tabs on screen until it is
        // done: the tab bar needs a frame or two to switch, and without it the Stream View would hide the tabs again
        // a tab asked for elsewhere (main_tab) takes effect here
        if (main_tab != -1) {
          // 0 was the Channels tab: now the channels panel of the main view
          if (main_tab == 0) {
            gui.open_side_panel(side_channels);
            main_tab = 1;
          }
          // 2 was the Debug tab: now the Debug panel
          if (main_tab == 2) {
            gui.open_side_panel(side_debug);
            main_tab = 1;
          }
          current_tab = main_tab;
          main_tab = -1;
        }
        if (gui.ui_autohide && current_tab == 1) {
          gui.report_display_sizes();
          render_stream_view_content();
          gui.top_bar.render_about_popup();
        }
        else {
        gui.autohide_bar_bottom = 0.f;
        gui.top_bar.render_top_bar();

        static bool first_open = true;
        // not before there is a connection: connecting waits in the same line, behind it
        if (first_open && p_open && ecps_backend.connected) {
          first_open = false;
          gui.backend_queue([&]() -> fan::event::task_t {
            if (auto listed = co_await ecps_expected(ecps_backend.request_channel_list()); !listed) {
              fan::print("Failed to auto-refresh channel list: " + listed.error());
              co_return;
            }
            if (gui.selected_channel_id.i != (uint16_t)-1) {
              (void)co_await ecps_expected(ecps_backend.request_channel_session_list(gui.selected_channel_id));
            }
            });
        }

        if (!p_open) {
          first_open = true;
        }

        // the bar above holds the tabs, the one chosen fills the rest. The channels are a panel of the main view
        switch (current_tab) {
          case 1: render_stream_view_content(); break;
          default: current_tab = 1; break;
        }
        }
        gui.render_password_popup();
      }
      gui::end();
      if (gui.ui_autohide && current_tab == 1) {
        gui.top_bar.render_autohide_bar(window_pos, window_size);
      }
      gui.pop_theme();
    
}

void render_thread_t::ecps_gui_t::channel_list_window_t::render_channel_row(const ecps_backend_t::channel_list_info_t& channel, f32_t width) {
  auto* gui_ptr = &*OFFSETLESS(this, ecps_gui_t, window_handler);
  auto& engine = gui_ptr->owner->engine;

      bool is_selected = gui_ptr->selected_channel_id.i == channel.channel_id.i;
      bool mine = ecps_backend.is_current_user_host_of_channel(channel.channel_id);
      bool joined = ecps_backend.is_channel_joined(channel.channel_id);
      std::uint64_t live_ns = ecps_backend.get_channel_stream_time(channel.channel_id);
      bool host_here = channel.host_session_id.i != decltype(channel.host_session_id.i)(-1);
      int viewers = (int)channel.user_count - (host_here && channel.user_count > 0 ? 1 : 0);

      f32_t row_height = gui::get_frame_height() + 10.f;
      fan::vec2 at = gui::get_cursor_screen_pos();
      gui::push_id((int)channel.channel_id.i);
      bool clicked = gui::invisible_button("##channel_row", fan::vec2(width, row_height));
      bool hovered = gui::is_item_hovered();
      bool right_clicked = gui::is_item_clicked(1);
      if (hovered && gui::is_mouse_double_clicked(0) && !joined) {
        join_channel(channel.channel_id);
      }
      if (hovered && !gui::is_popup_open("##channel_menu")) {
        // a password channel shows nobody's count until its password is entered (joined) or it is your own
        std::string tip = joined ? fan::tr("Click to open, right-click for more") : fan::tr("Double click to join, right-click for more");
        if (!channel.is_password_protected || joined || mine) {
          tip = (viewers == 1 ? fan::trf("{} viewer", 1) : fan::trf("{} viewers", std::max(viewers, 0))) + "\n" + tip;
        }
        gui::set_tooltip(tip);
      }
      f32_t hot = gui::slide_to("##row_hot", hovered ? 1.f : 0.f);
      f32_t chosen = gui::slide_to("##row_chosen", is_selected ? 1.f : 0.f);
      if (right_clicked) {
        gui::open_popup("##channel_menu");
      }
      render_channel_menu(channel);
      gui::pop_id();
      if (clicked) {
        gui_ptr->selected_channel_id = channel.channel_id;
        // a joined channel opens its own view, the users in it
        if (joined) {
          channels_browsing = false;
        }
        gui_ptr->backend_queue([channel_id = channel.channel_id]() -> fan::event::task_t {
          if (auto sessions = co_await ecps_expected(ecps_backend.request_channel_session_list(channel_id)); !sessions) {
            fan::print("Failed to request session list: " + sessions.error());
          }
        });
      }
      auto* list = gui::get_window_draw_list();
      if (f32_t lit = std::max(hot * 0.6f, chosen); lit > 0.f) {
        list->add_rect_filled(at, at + fan::vec2(width, row_height), gui::faded(0x0effffffu, lit), 8.f);
      }
      if (chosen > 0.f) {
        // grows from its middle
        f32_t half = (row_height * 0.5f - 6.f) * chosen;
        list->add_rect_filled(at + fan::vec2(0, row_height * 0.5f - half), at + fan::vec2(3.f, row_height * 0.5f + half),
          gui::faded(gui::widget_palette.accent_hover, chosen), 1.5f);
      }
      f32_t text_y = at.y + (row_height - gui::get_font_size()) * 0.5f;
      // a red dot while someone shares, grey otherwise
      f32_t dot = 4.f;
      fan::vec2 dot_at(at.x + 14.f, at.y + row_height * 0.5f);
      if (live_ns) {
        gui::draw_live_dot(list, dot_at, dot, 0xff4040ffu);
      }
      else {
        list->add_circle_filled(dot_at, dot, 0x40ffffffu, 12);
      }

      // at the right: for how long it has been live, and an eye with how many watch. In words in the tooltip
      bool locked = channel.is_password_protected && !joined && !mine;
      std::string count = locked ? std::string() : std::to_string(std::max(viewers, 0));
      std::string live_time = live_ns ? channel_live_time(live_ns) : std::string();
      f32_t eye = std::round(gui::get_font_size() * 0.9f);
      f32_t count_width = count.empty() ? 0.f : eye + 6.f + gui::calc_text_size(count).x;
      f32_t time_width = live_time.empty() ? 0.f : gui::calc_text_size(live_time).x;
      f32_t right_width = count_width + time_width + (count_width > 0.f && time_width > 0.f ? 14.f : 0.f);
      f32_t name_x = at.x + 28.f;
      f32_t room = std::max(width - (name_x - at.x) - right_width - 18.f, 30.f);
      std::string name = gui::fit_title(channel.name, room);
      std::uint32_t name_ink = is_selected || joined ? 0xffffffffu : 0xffd0d0d0u;
      list->add_text(fan::vec2(name_x, text_y), name_ink, name.c_str());
      f32_t after_name = name_x + gui::calc_text_size(name).x + 8.f;
      // small tags after the name: yours, joined, a password
      auto tag = [&](const char* text, std::uint32_t fill, std::uint32_t ink) {
        fan::vec2 size = gui::calc_text_size(text);
        if (after_name + size.x + 12.f > at.x + width - right_width - 12.f) {
          return;
        }
        fan::vec2 a(after_name, text_y - 1.f);
        list->add_rect_filled(a, a + size + fan::vec2(12.f, 2.f), fill, (size.y + 2.f) * 0.5f);
        list->add_text(a + fan::vec2(6.f, 1.f), ink, text);
        after_name += size.x + 18.f;
      };
      if (mine) {
        const char* text = fan::tr("yours");
        f32_t text_width = gui::calc_text_size(text).x;
        if (after_name + text_width <= at.x + width - right_width - 12.f) {
          list->add_text(fan::vec2(after_name, text_y), gui::get_color_u32(gui::col_text_disabled), text);
          after_name += text_width + 10.f;
        }
      }
      else if (joined) {
        tag(fan::tr("joined"), 0x5040a040u, 0xff90ff90u);
      }
      if (channel.is_password_protected) {
        // a lock says it without a word, and takes less room than a tag
        f32_t lock = gui::get_font_size() * 0.82f;
        if (after_name + lock + 10.f <= at.x + width - right_width - 12.f) {
          gui::draw_icon(list, icon_e::lock, fan::vec2(after_name + lock * 0.5f, at.y + row_height * 0.5f), lock, 0xff40b8f0u);
          after_name += lock + 10.f;
        }
      }
      if (voice_chat.is_wanted(channel.channel_id)) {
        // voice and the microphone's state stay visible even with the member list closed
        bool muted = voice_chat.muted.load();
        f32_t mic = gui::get_font_size() * 0.8f;
        if (after_name + mic + 10.f <= at.x + width - right_width - 12.f) {
          gui::draw_icon(list, muted ? icon_e::mic_muted : icon_e::mic, fan::vec2(after_name + mic * 0.5f, at.y + row_height * 0.5f),
            mic, muted ? 0xff8080ffu : 0xff90ff90u);
          after_name += mic + 10.f;
        }
        // Mute others on: a crossed speaker beside the mic, else the quiet looks like nobody talking
        if (voice_chat.deafened.load() && after_name + mic + 10.f <= at.x + width - right_width - 12.f) {
          gui::draw_icon(list, icon_e::speaker_muted, fan::vec2(after_name + mic * 0.5f, at.y + row_height * 0.5f), mic, 0xff8080ffu);
        }
      }
      f32_t right_x = at.x + width - right_width - 10.f;
      if (!live_time.empty()) {
        list->add_text(fan::vec2(right_x, text_y), gui::pack_color(gui::screen_color(0xff8a8a)), live_time.c_str());
      }
      if (!count.empty()) {
        // nobody there: fainter, the busy ones stand out
        std::uint32_t ink = viewers > 0 ? 0xffb0b0b0u : 0xff505050u;
        f32_t x = at.x + width - count_width - 10.f;
        gui::draw_icon(list, icon_e::eye, fan::vec2(x + eye * 0.5f, at.y + row_height * 0.5f), eye, ink);
        list->add_text(fan::vec2(x + eye + 6.f, text_y), ink, count.c_str());
      }
    
}

bool render_thread_t::ecps_gui_t::channel_list_window_t::render_back_button(f32_t height) {
  auto* gui_ptr = &*OFFSETLESS(this, ecps_gui_t, window_handler);
  auto& engine = gui_ptr->owner->engine;

      // just the arrow: the panel's tab says Channels already
      f32_t chevron = height * 0.22f;
      fan::vec2 size(height, height);
      fan::vec2 at = gui::get_cursor_screen_pos();
      bool clicked = gui::invisible_button("##channels_back", size);
      bool hovered = gui::is_item_hovered();
      if (hovered) {
        gui::set_tooltip(fan::tr("All channels"));
      }
      auto* list = gui::get_window_draw_list();
      if (hovered) {
        list->add_rect_filled(at, at + size, gui::tone::button_hover, height * 0.28f);
      }
      std::uint32_t ink = hovered ? 0xffffffffu : 0xffc8c8c8u;
      fan::vec2 c = at + fan::vec2(height * 0.5f, height * 0.5f);
      list->add_line(c + fan::vec2(chevron * 0.5f, -chevron), c + fan::vec2(-chevron * 0.5f, 0), ink, 2.f);
      list->add_line(c + fan::vec2(-chevron * 0.5f, 0), c + fan::vec2(chevron * 0.5f, chevron), ink, 2.f);
      return clicked;
    
}

void render_thread_t::ecps_gui_t::channel_list_window_t::leave_channel(ecps_backend_t::Protocol_ChannelID_t channel_id) {
  auto* gui_ptr = &*OFFSETLESS(this, ecps_gui_t, window_handler);
  auto& engine = gui_ptr->owner->engine;

      // a channel joined by itself would be joined again at once: left by hand, it stays left
      for (const auto& channel : ecps_backend.available_channels) {
        if (channel.channel_id.i == channel_id.i) {
          gui_ptr->left_channels.insert(channel.name);
          auto& rejoin = gui_ptr->resume_join;
          rejoin.erase(std::remove(rejoin.begin(), rejoin.end(), channel.name), rejoin.end());
          if (gui_ptr->last_channel == channel.name) {
            gui_ptr->remember_last_channel(std::string());
          }
          fan::print("left channel " + channel.name + ", not joined again by itself");
        }
      }
      gui_ptr->backend_queue([channel_id]() -> fan::event::task_t {
        if (auto quit = co_await ecps_expected(ecps_backend.channel_quit(channel_id)); !quit) {
          fan::print("Failed to leave channel: " + quit.error());
          co_return;
        }
        (void)co_await ecps_expected(ecps_backend.request_channel_list());
      });
    
}

void render_thread_t::ecps_gui_t::channel_list_window_t::join_channel(ecps_backend_t::Protocol_ChannelID_t channel_id) {
  auto* gui_ptr = &*OFFSETLESS(this, ecps_gui_t, window_handler);
  gui_ptr->selected_channel_id = channel_id;
  ecps_backend.forget_opened_link(); // another channel picked: a reconnect comes back to that one
  // one channel at a time, ours too: the one we were in is left first
  std::vector<ecps_backend_t::Protocol_ChannelID_t> others;
  for (const auto& channel : ecps_backend.available_channels) {
    if (channel.channel_id.i == channel_id.i) {
      gui_ptr->left_channels.erase(channel.name);
    }
    else if (ecps_backend.is_channel_joined(channel.channel_id)) {
      others.push_back(channel.channel_id);
    }
  }
  for (auto other : others) {
    leave_channel(other);
  }
  gui_ptr->backend_queue([channel_id]() -> fan::event::task_t {
    // asked for here: a password it needs is asked for
    ecps_backend.quiet_joins.erase((std::uint32_t)channel_id.i);
    if (auto joined = co_await ecps_expected(ecps_backend.channel_join(channel_id)); !joined) {
      fan::print("Failed to join channel: " + joined.error());
      gui::notify("Could not join the channel", gui::notice_e::problem, joined.error());
      co_return;
    }
    if (auto listed = co_await ecps_expected(ecps_backend.request_channel_list()); !listed) {
      co_return;
    }
    (void)co_await ecps_expected(ecps_backend.request_channel_session_list(channel_id));
  });
}

void render_thread_t::ecps_gui_t::channel_list_window_t::render_channel_menu(const ecps_backend_t::channel_list_info_t& channel) {
  auto* gui_ptr = &*OFFSETLESS(this, ecps_gui_t, window_handler);
  if (!gui::begin_popup("##channel_menu")) {
    return;
  }
  bool joined = ecps_backend.is_channel_joined(channel.channel_id);
  bool mine = ecps_backend.is_current_user_host_of_channel(channel.channel_id);
  gui::text_disabled(channel.name);
  gui::separator();
  if (joined) {
    if (gui::menu_item(fan::tr("Open"))) {
      gui_ptr->selected_channel_id = channel.channel_id;
      channels_browsing = false;
    }
    if (gui::menu_item(fan::tr("Leave"))) {
      leave_channel(channel.channel_id);
    }
  }
  else if (gui::menu_item(fan::tr("Join"))) {
    join_channel(channel.channel_id);
  }
  if (!mine) {
    bool auto_join_on = gui_ptr->auto_join_here() == channel.name;
    if (gui::menu_item(fan::tr("Join automatically"), {}, auto_join_on)) {
      gui_ptr->set_auto_join(auto_join_on ? std::string() : channel.name);
    }
  }
  else if (bool on = gui_ptr->auto_host_is(channel.name); gui::menu_item(fan::tr("Open automatically"), {}, on)) {
    gui_ptr->set_auto_host(channel.name, !on);
  }
  gui::end_popup();
}

void render_thread_t::ecps_gui_t::channel_list_window_t::render_joined_channel_view() {
  auto* gui_ptr = &*OFFSETLESS(this, ecps_gui_t, window_handler);
  auto& engine = gui_ptr->owner->engine;

      // the back and leave buttons are on the channel's title line
      fan::vec2 at = gui::get_cursor_screen_pos();
      fan::vec2 size = gui::get_content_region_avail();
      f32_t footer = gui::get_frame_height() + 16.f;
      if (size.y < footer * 3.f) {
        footer = 0.f; // hardly any room: the people first
      }
      render_channel_details(fan::vec2(size.x, size.y - (footer > 0.f ? footer + 8.f : 0.f)), true);
      if (footer > 0.f) {
        gui::set_cursor_screen_pos(at + fan::vec2(0.f, size.y - footer));
        render_channel_footer(fan::vec2(size.x, footer));
      }
    
}

void render_thread_t::ecps_gui_t::channel_list_window_t::render_channel_footer(fan::vec2 size) {
  auto* gui_ptr = &*OFFSETLESS(this, ecps_gui_t, window_handler);

      auto channel_id = gui_ptr->selected_channel_id;
      if (channel_id.i == (uint16_t)-1 || !ecps_backend.is_channel_joined(channel_id)) {
        return; // left just now
      }
      fan::vec2 at = gui::get_cursor_screen_pos();
      f32_t button = gui::get_frame_height();
      auto* list = gui::get_window_draw_list();
      // a line over it, no box: the buttons' own fill melted into one
      list->add_line(at, at + fan::vec2(size.x, 0.f), gui::tone::line, 1.f);
      gui::set_cursor_screen_pos(at + fan::vec2(4.f, 12.f));
      if (ecps_backend.voice_known(channel_id) && gui_ptr->voice_shown_on(channel_id)) {
        bool muted = voice_chat.muted.load();
        if (gui::icon_button("##mic_footer", muted ? icon_e::mic_muted : icon_e::mic,
          muted ? fan::tr("Your microphone is muted. Click to unmute it") : fan::tr("Click to mute your microphone"),
          button, muted ? icon_style_e::danger : icon_style_e::plain)) {
          gui_ptr->toggle_mic_mute();
        }
        gui::same_line(0, 6.f);
      }
      gui_ptr->render_voice_buttons(channel_id, button);
      gui::set_cursor_screen_pos(at + fan::vec2(size.x - 4.f - button, 12.f));
      // your own channel too: the server keeps it for the others, and you are its host again when you come back
      bool own = ecps_backend.is_current_user_host_of_channel(channel_id);
      if (gui::icon_button("##leave_joined_channel", icon_e::leave,
        own ? fan::tr("Leave your channel. It stays for the others, join it again to host") : fan::tr("Leave this channel"),
        button, icon_style_e::danger)) {
        leave_channel(channel_id);
        channels_browsing = true;
      }
}

void render_thread_t::ecps_gui_t::channel_list_window_t::render_channels_content() {
  auto* gui_ptr = &*OFFSETLESS(this, ecps_gui_t, window_handler);
  auto& engine = gui_ptr->owner->engine;

      fan::vec2 avail_size = gui::get_content_region_avail();
      if (avail_size.x <= 0 || avail_size.y <= 0) {
        return;
      }
      // a channel joined since the last frame (here, by itself or from elsewhere): its view
      // Our own channel opened by itself while we are in another one: that one keeps the view
      if (ecps_backend.channel_info.size() > joined_seen &&
        !(ecps_backend.is_hosting_channel(ecps_backend.channel_info.back().channel_id) && gui_ptr->own_channel_waits())) {
        gui_ptr->selected_channel_id = ecps_backend.channel_info.back().channel_id;
        channels_browsing = false;
      }
      joined_seen = ecps_backend.channel_info.size();
      // one that was deleted meanwhile, or a server that is gone, is no selection
      bool has_selection = ecps_backend.is_channel_available(gui_ptr->selected_channel_id) || ecps_backend.is_channel_joined(gui_ptr->selected_channel_id);
      bool already_in_selected = has_selection && ecps_backend.is_channel_joined(gui_ptr->selected_channel_id);
      if (already_in_selected && !channels_browsing) {
        render_joined_channel_view();
        return;
      }

      // ---- the top row: the search over the width, the buttons at its right
      f32_t button = gui::get_frame_height();
      int buttons = 2 + (has_selection ? 1 : 0);
      f32_t buttons_width = buttons * (button + gui::get_style().ItemSpacing.x);
      gui::push_item_width(std::max(avail_size.x - buttons_width, 80.f));
      gui::search_field("##channel_search", &search_filter, fan::tr("Search channels"));
      gui::pop_item_width();
      if (has_selection) {
        gui::same_line();
        if (already_in_selected) {
          if (gui::icon_button("##leave_channel", icon_e::leave, fan::tr("Leave the selected channel"), button, icon_style_e::danger)) {
            leave_channel(gui_ptr->selected_channel_id);
          }
        }
        else if (gui::icon_button("##join_channel", icon_e::join, fan::tr("Join the selected channel"), button, icon_style_e::accent)) {
          join_channel(gui_ptr->selected_channel_id);
        }
      }
      gui::same_line();
      if (gui::icon_button("##add_channel", icon_e::plus, fan::tr("New channel"), button)) {
        gui_ptr->new_channel_popup_requested = true;
      }
      // a page has the one server it came from
      if constexpr (!updater_t::from_server) {
        gui::same_line();
        if (gui::icon_button("##connect_server", icon_e::server, fan::tr("Servers"), button)) {
          gui_ptr->drop_down_server.toggle_render_server_connect = true;
        }
      }
      gui::spacing();

      // ---- the channels
      std::vector<const ecps_backend_t::channel_list_info_t*> shown;
      for (const auto& channel : ecps_backend.available_channels) {
        if (!search_filter.empty()) {
          std::string name_lower = channel.name;
          std::string filter_lower = search_filter;
          std::transform(name_lower.begin(), name_lower.end(), name_lower.begin(), ::tolower);
          std::transform(filter_lower.begin(), filter_lower.end(), filter_lower.begin(), ::tolower);
          if (name_lower.find(filter_lower) == std::string::npos) {
            continue;
          }
        }
        shown.push_back(&channel);
      }
      f32_t rest = gui::get_content_region_avail().y;
      f32_t row_height = gui::get_frame_height() + 10.f + 2.f;
      f32_t padding = gui::get_style().WindowPadding.y * 2.f;
      f32_t fitted = std::max<std::size_t>(shown.size(), 1) * row_height + padding + 4.f;
      if (ecps_backend.available_channels.empty()) {
        fitted = gui::get_font_size() * 13.f; // the words for an empty list, see empty_state
      }
      f32_t list_height = channels_list_height > 0.f ? channels_list_height : fitted;
      list_height = std::clamp(list_height, std::min(row_height * 2.f + padding, rest * 0.3f), rest * 0.6f);
      f32_t handle = 12.f;

      gui::push_style_var(gui::style_var_item_spacing, fan::vec2(gui::get_style().ItemSpacing.x, 2.f));
      if (gui::begin_child("##channel_list_panel", fan::vec2(avail_size.x, list_height), false)) {
        f32_t width = gui::get_content_region_avail().x;
        for (const auto* channel : shown) {
          render_channel_row(*channel, width);
        }
        if (ecps_backend.available_channels.empty()) {
          if (!ecps_backend.connected) {
            if (gui::empty_state(icon_e::server, fan::tr("Not connected"), fan::tr("Connect to a server to see its channels"), updater_t::from_server ? nullptr : fan::tr("Connect to a server"))) {
              gui_ptr->drop_down_server.toggle_render_server_connect = true;
            }
          }
          else if (ecps_backend.channel_list_received) {
            if (gui::empty_state(icon_e::chat, fan::tr("No channels yet"), fan::tr("Make the first one and share your screen in it"), fan::tr("Create a channel"))) {
              gui_ptr->new_channel_popup_requested = true;
            }
          }
          else {
            gui::empty_state(icon_e::refresh, fan::tr("Loading the channels..."));
          }
        }
        else if (shown.empty()) {
          gui::text_centered_disabled(fan::tr("No channel matches the search"));
        }
      }
      gui::end_child();
      gui::pop_style_var();

      // the line between the list and the details: dragged, the list gets taller or shorter
      {
        fan::vec2 at = gui::get_cursor_screen_pos();
        gui::invisible_button("##channel_stack_handle", fan::vec2(avail_size.x, handle));
        bool hot = gui::is_item_hovered() || gui::is_item_active();
        if (hot) {
          gui::set_mouse_cursor(gui::mouse_cursor_resize_ns);
          gui::set_tooltip(fan::tr("Drag to resize, double-click to fit"));
        }
        if (gui::is_item_active()) {
          channels_list_height = list_height + gui::get_io().MouseDelta.y;
          channels_list_resizing = true;
        }
        else if (channels_list_resizing) {
          channels_list_resizing = false;
          gui_ptr->save_side_panel_layout();
        }
        if (hot && gui::is_mouse_double_clicked(0)) {
          channels_list_height = 0.f;
          gui_ptr->save_side_panel_layout();
        }
        fan::vec2 c = at + fan::vec2(avail_size.x * 0.5f, handle * 0.5f);
        gui::get_window_draw_list()->add_line(fan::vec2(c.x - 24.f, c.y), fan::vec2(c.x + 24.f, c.y), hot ? accent_hover_u32 : 0x30ffffffu, 3.f);
      }

      render_channel_details(fan::vec2(avail_size.x, std::max(gui::get_content_region_avail().y, 60.f)));
    
}

void render_thread_t::ecps_gui_t::channel_list_window_t::render_channel_details(fan::vec2 size, bool joined_header) {
  auto* gui_ptr = &*OFFSETLESS(this, ecps_gui_t, window_handler);
  auto& engine = gui_ptr->owner->engine;

      // one that was deleted meanwhile, or a server that is gone, is no selection
      bool has_selection = ecps_backend.is_channel_available(gui_ptr->selected_channel_id) || ecps_backend.is_channel_joined(gui_ptr->selected_channel_id);
      bool already_in_selected = has_selection && ecps_backend.is_channel_joined(gui_ptr->selected_channel_id);
      bool is_host_of_selected = already_in_selected && ecps_backend.is_current_user_host_of_channel(gui_ptr->selected_channel_id);
      // alone in the panel it needs no frame of its own, it was a box in a box
      gui::begin_child("##channel_details_panel", size, !joined_header);

      gui::dummy(fan::vec2(6, 0));
      gui::same_line(0, 0);
      gui::begin_group();

        if (has_selection) {
          std::string channel_name = "Channel " + std::to_string(gui_ptr->selected_channel_id.i);
          for (const auto& channel : ecps_backend.available_channels) {
            if (channel.channel_id.i == gui_ptr->selected_channel_id.i) {
              channel_name = channel.name;
              break;
            }
          }
          // one line: back, the name (and yours), and the panel's collapse arrows. Voice and leave are at the bottom
          f32_t header_button = gui::get_frame_height();
          f32_t header_y = gui::get_cursor_pos_y();
          if (joined_header) {
            if (render_back_button(header_button)) {
              channels_browsing = true;
            }
            gui::same_line(0, 6.f);
            gui::set_cursor_pos_y(header_y + (header_button - gui::get_font_size() * 1.15f) * 0.5f);
          }
          bool collapse_here = joined_header && title_is_header && gui_ptr->side_can_collapse(side_channels);
          f32_t link_width = already_in_selected ? header_button + 2.f : 0.f;
          f32_t right_width = (collapse_here ? gui_ptr->side_buttons_width(gui_ptr->side_of[side_channels], header_button) + 4.f : 0.f) + link_width;
          fan::vec2 link_at(gui::get_cursor_screen_pos().x + gui::get_content_region_avail().x - right_width, 0.f);
          f32_t name_room = gui::get_content_region_avail().x - right_width - 8.f;
          bool yours = ecps_backend.is_hosting_channel(gui_ptr->selected_channel_id);
          // the badge only where the whole name fits beside it: the name matters more, its tooltip says yours then
          f32_t yours_room = gui::calc_text_size(fan::tr("yours")).x + 10.f;
          bool yours_badge = yours;
          {
            gui::text_scale_t title(1.15f, gui::font::bold);
            yours_badge = yours && gui::calc_text_size(channel_name).x <= name_room - yours_room;
            if (yours_badge) {
              name_room -= yours_room;
            }
            std::string shown_name = gui::fit_title(channel_name, std::max(name_room, 20.f));
            gui::text(shown_name);
            if ((shown_name != channel_name || yours != yours_badge) && gui::is_item_hovered()) {
              gui::set_tooltip(yours != yours_badge ? channel_name + " (" + fan::tr("yours") + ")" : channel_name);
            }
          }
          if (yours_badge) {
            gui::same_line(0, 10.f);
            // centred on the row like the name, the pill is smaller text than the title
            if (joined_header) {
              gui::set_cursor_pos_y(header_y + (header_button - gui::get_font_size()) * 0.5f);
            }
            gui::text_disabled(fan::tr("yours"));
          }
          if (joined_header) {
            if (title_is_header) {
              // dragged by its name the panel moves to another side, as by a tab
              gui::same_line(0, 0);
              f32_t line_x = gui::get_window_pos().x - gui::get_scroll_x() + header_button + 12.f;
              f32_t line_end = gui::get_cursor_screen_pos().x + gui::get_content_region_avail().x - right_width;
              gui::set_cursor_pos_y(header_y);
              f32_t line_y = gui::get_cursor_screen_pos().y;
              if (line_end > line_x + 1.f) {
                gui::set_cursor_screen_pos(fan::vec2(line_x, line_y));
                gui::invisible_button("##channel_title_drag", fan::vec2(line_end - line_x, header_button));
                if (gui::is_item_active() && gui::is_mouse_dragging(0, 6.f)) {
                  gui_ptr->side_panel_moving = side_channels;
                }
              }
              if (collapse_here) {
                gui::set_cursor_screen_pos(fan::vec2(line_end + link_width + 4.f, line_y));
                gui_ptr->render_side_collapse_button(gui_ptr->side_of[side_channels], header_button);
              }
            }
          }
          if (link_width > 0.f) {
            gui::same_line(0, 0);
            gui::set_cursor_pos_y(header_y);
            link_at.y = gui::get_cursor_screen_pos().y;
            gui::set_cursor_screen_pos(link_at);
            gui_ptr->render_stream_link(gui_ptr->selected_channel_id, header_button);
          }
          if (joined_header) {
            // the title line's own height, then a little room before what follows
            gui::set_cursor_pos_y(header_y + header_button + gui::get_font_size() * 0.1f);
          }
          if (!ecps_backend.is_hosting_channel(gui_ptr->selected_channel_id) && !channel_name.empty()) {
            bool auto_join_on = gui_ptr->auto_join_here() == channel_name;
            if (gui::settings_switch(fan::tr("Join automatically"), &auto_join_on,
              fan::tr("Joins this channel by itself whenever its host is online, also after a restart"))) {
              gui_ptr->set_auto_join(auto_join_on ? channel_name : std::string());
            }
          }

          if (already_in_selected) {
            gui_ptr->render_voice_switch(gui_ptr->selected_channel_id);
          }
          gui::spacing();

          // the panel is narrow: the tabs' side padding a little under the usual, so all four names fit whole at a
          // larger text size instead of "Use..", "Ma.."
          static std::string open_tab;
          auto detail_tab_item = [](const char* label, int flags) {
            int flat = gui::push_flat_tab(open_tab == label);
            gui::push_style_var(gui::style_var_frame_padding, fan::vec2(gui::get_font_size() * 0.45f, gui::get_style().FramePadding.y));
            bool open = gui::begin_tab_item(label, nullptr, flags);
            gui::pop_style_var();
            gui::pop_style_color(flat);
            if (open) {
              open_tab = label;
              gui::tab_underline(gui::get_item_rect_min(), gui::get_item_rect_max());
            }
            return open;
          };
          // the bar keeps the padding it began with and lays the names out with it: begun with the usual one, the tabs
          // were made narrower than their names needed and cut them ("User..") with room to spare
          gui::push_style_var(gui::style_var_frame_padding, fan::vec2(gui::get_font_size() * 0.45f, gui::get_style().FramePadding.y));
          int flat_bar = gui::push_flat_tab(true);
          bool detail_tabs_open = gui::begin_tab_bar("ChannelDetailTabs");
          gui::pop_style_color(flat_bar);
          gui::pop_style_var();
          if (detail_tabs_open) {
            if (detail_tab_item(fan::tr("Users"), detail_tab == 0 ? gui::tab_item_flags_set_selected : 0)) {
              if (detail_tab == 0) detail_tab = -1;

              gui::dummy(fan::vec2(0, gui::get_font_size() * 0.3f));

              // no border of its own: it sits in the channel's box already, two lines around it looked crowded
              if (gui::begin_child("SessionList", fan::vec2(0, 0), false)) {
                bool open_user_volume = false;
                auto watched_row_id = gui::get_id("##watched_row");
                auto it = ecps_backend.channel_sessions.find(gui_ptr->selected_channel_id.i);
                if (it != ecps_backend.channel_sessions.end()) {
                  auto sharing_now = ecps_backend.streamers_of(gui_ptr->selected_channel_id);
                  auto in_voice = ecps_backend.voice_members_of(gui_ptr->selected_channel_id);
                  // the room the widest buttons of any row take: the live and voice columns end there on every row,
                  // also on rows without buttons (your own), so they line up
                  f32_t list_button_size = gui::get_frame_height() * 0.8f;
                  f32_t list_buttons_width = 0.f;
                  for (const auto& s : it->second) {
                    if (!already_in_selected || s.session_id.i == ecps_backend.session_id.i) {
                      continue;
                    }
                    bool s_sharing = std::find(sharing_now.begin(), sharing_now.end(), (std::uint32_t)s.session_id.i) != sharing_now.end();
                    list_buttons_width = std::max(list_buttons_width, s_sharing ? list_button_size + 12.f : 0.f);
                  }
                  // the widest name with its host badge: the columns go under
                  // the name only when these would not fit beside them. (you) is left out of a narrow row instead
                  f32_t list_name_width = 0.f;
                  for (const auto& s : it->second) {
                    f32_t w = gui::calc_text_size(s.username).x;
                    if (s.is_host && !is_host_of_selected) {
                      w += 8.f + gui::badge_width(fan::tr("host"));
                    }
                    list_name_width = std::max(list_name_width, w);
                  }
                  // a piano meter column while someone in the list played MIDI in the last few seconds
                  bool any_midi = false;
                  for (const auto& s : it->second) {
                    any_midi |= ecps_backend.midi_level((std::uint32_t)s.session_id.i) >= 0.f;
                  }
                  for (const auto& session : it->second) {
                    bool is_sharing = std::find(sharing_now.begin(), sharing_now.end(), (std::uint32_t)session.session_id.i) != sharing_now.end();
                    bool is_me = session.session_id.i == ecps_backend.session_id.i;
                    bool has_buttons = already_in_selected && !is_me;
                    gui::push_id((int)session.session_id.i);

                    f32_t button_size = gui::get_frame_height() * 0.8f;
                    // some air above and below the name, the rows don't touch
                    f32_t row_pad = std::round(gui::get_font_size() * 0.3f); // above and below the picture
                    f32_t line_height = std::round(button_size + gui::get_font_size() * 0.4f) + row_pad * 2.f;
                    f32_t row_height = line_height;
                    f32_t row_width = gui::get_content_region_avail().x;
                    fan::vec2 row_at = gui::get_cursor_screen_pos();
                    // live and voice sit in columns at the right, voice last, each as wide as its widest text, so
                    // they line up on every row. A column is there only when someone in the list needs it
                    f32_t column_gap = std::max(6.f, std::round(gui::get_font_size() * 0.45f));
                    // voice: a microphone that lights up while they speak, crossed out when muted. live: a red LIVE
                    // badge, only a red dot where a badge would push the columns under the name
                    f32_t voice_width = gui::get_font_size() * 1.5f;
                    f32_t live_dot_width = gui::get_font_size() * 0.75f;
                    f32_t live_badge_width = gui::calc_text_size(fan::tr("LIVE")).x + std::max(14.f, gui::get_font_size() * 0.7f);
                    f32_t live_width = live_badge_width;
                    f32_t midi_width = gui::get_font_size() * 1.6f;
                    f32_t midi_gap = sharing_now.empty() && in_voice.empty() ? 0.f : column_gap;
                    auto columns_width = [&] { return (sharing_now.empty() ? 0.f : live_width) + (in_voice.empty() ? 0.f : voice_width)
                      + (sharing_now.empty() || in_voice.empty() ? 0.f : column_gap) + (any_midi ? midi_width + midi_gap : 0.f); };
                    // the name's place: the dot for someone back, the picture (about as wide as the row is tall)
                    f32_t name_start = 9.f + line_height + 6.f;
                    f32_t columns_room = std::max(row_width - list_buttons_width, 0.f) - 8.f - name_start;
                    // a narrow list: the badge turns into a dot, and when that doesn't fit either the columns go on a
                    // line of their own under the name, with the badge again
                    f32_t name_need = std::min(list_name_width + column_gap, gui::get_font_size() * 7.f);
                    if (!sharing_now.empty() && columns_room - columns_width() < name_need) {
                      live_width = live_dot_width;
                    }
                    bool two_lines = columns_width() > 0.f && columns_room - columns_width() < name_need;
                    if (two_lines) {
                      live_width = live_badge_width;
                      row_height += gui::get_font_size() + 6.f;
                    }
                    // the voice mixer has one gain per speaker id, keep it in step with the name it is saved under
                    if (!is_me) {
                      voice_chat.set_user_volume((std::uint32_t)session.session_id.i, gui_ptr->user_volume(session.username));
                    }
                    f32_t hit_width = row_width - (has_buttons && is_sharing ? button_size + 12.f : 0.f);
                    fan::vec2 hit_end = row_at + fan::vec2(std::max(hit_width, 0.f), row_height);
                    // whose stream is on: their row is lit, with an accent line at its edge
                    bool watched = is_sharing && gui_ptr->watch_active && !gui_ptr->watch_nobody && !gui_ptr->own_in_view() &&
                      gui_ptr->watch_channel == (std::uint32_t)gui_ptr->selected_channel_id.i && gui_ptr->watch_source == (std::uint32_t)session.session_id.i;
                    if (watched) {
                      auto* list = gui::get_window_draw_list();
                      // it glides over from the row watched before (from the top of the list: scrolling takes it along)
                      f32_t top = gui::get_window_pos().y - gui::get_scroll_y();
                      fan::vec2 lit(row_at.x, top + gui::slide_to(watched_row_id, row_at.y - top));
                      list->add_rect_filled(lit, lit + fan::vec2(row_width, row_height), accent_alpha(gui::widget_palette.accent_hover, 0x1c), 8.f);
                      list->add_rect_filled(lit + fan::vec2(0.f, row_height * 0.25f), lit + fan::vec2(3.f, row_height * 0.75f),
                        gui::widget_palette.accent_hover, 1.5f);
                    }
                    bool row_hovered = gui::is_mouse_hovering_rect(row_at, hit_end);
                    if (f32_t hot = gui::slide_to("##row_hot", row_hovered ? 1.f : 0.f); hot > 0.f) {
                      gui::get_window_draw_list()->add_rect_filled(row_at, hit_end, gui::faded(gui::tone::hover, hot), 8.f);
                    }
                    if (row_hovered) {
                      if (!gui::is_any_item_hovered() && gui::is_window_hovered()) {
                        gui::set_tooltip(std::string(is_me ? fan::tr("Click for your profile") : fan::tr("Click: profile. Right-click: volume, mute, send a file"))
                          + "\n#" + std::to_string(session.session_id.i));
                        if (fan::window::is_mouse_clicked(0)) {
                          gui_ptr->open_profile(0, (std::uint32_t)session.session_id.i, true, session.username, is_me);
                        }
                      }
                      if (!is_me && fan::window::is_mouse_clicked(1)) {
                        gui_ptr->volume_user_session = (std::uint32_t)session.session_id.i;
                        gui_ptr->volume_user_name = session.username;
                        gui_ptr->volume_user_value = gui_ptr->user_volume(session.username);
                        // open after pop_id(): a popup's id includes the id stack, and begin_popup runs outside it
                        open_user_volume = true;
                      }
                    }

                    // in a narrow panel the name and badges stop where the buttons start, they don't run under them
                    gui::push_clip_rect(row_at, fan::vec2(row_at.x + std::max(hit_width - 4.f, 0.f), row_at.y + row_height), true);
                    f32_t name_x = 9.f;
                    {
                      // their picture, clicked like the row
                      f32_t avatar_size = line_height - row_pad * 2.f;
                      gui::set_cursor_screen_pos(row_at + fan::vec2(name_x, row_pad));
                      std::uint32_t profile_id = ecps_backend.profile_of_session((std::uint32_t)session.session_id.i);
                      if (gui_ptr->render_avatar("##user_avatar", profile_id, session.username, avatar_size, is_me)) {
                        gui_ptr->open_profile(0, (std::uint32_t)session.session_id.i, true, session.username, is_me);
                      }
                      // a green ring while they speak
                      if (auto level = gui_ptr->voice_meter_levels.find((std::uint32_t)session.session_id.i);
                        level != gui_ptr->voice_meter_levels.end() && level->second > 0.02f &&
                        std::find(in_voice.begin(), in_voice.end(), (std::uint32_t)session.session_id.i) != in_voice.end()) {
                        std::uint32_t alpha = (std::uint32_t)(255.f * std::min(1.f, 0.6f + level->second * 1.3f));
                        gui::get_window_draw_list()->add_circle(row_at + fan::vec2(name_x + avatar_size * 0.5f, row_pad + avatar_size * 0.5f),
                          avatar_size * 0.5f + 3.f, (alpha << 24) | 0x0050e060u, 0, 2.5f); // a gap to the picture, a green one hid the ring
                      }
                      // a blue dot on the picture's corner for someone who just came back (an update, a lost connection):
                      // full for 20 s, then it fades out over 10 s
                      if (auto back = ecps_backend.came_back_ns.find(session.username); back != ecps_backend.came_back_ns.end()) {
                        f64_t since = (f64_t)(fan::event::now() - back->second) / 1e9;
                        if (since < 30.0) {
                          std::uint32_t alpha = (std::uint32_t)((since < 20.0 ? 1.0 : 1.0 - (since - 20.0) / 10.0) * 255.0);
                          f32_t radius = gui::get_font_size() * 0.22f;
                          fan::vec2 center = row_at + fan::vec2(name_x + avatar_size - radius, row_pad + avatar_size - radius);
                          gui::get_window_draw_list()->add_circle_filled(center, radius + 2.f, (alpha << 24) | 0x00040404u, 0);
                          gui::get_window_draw_list()->add_circle_filled(center, radius, (alpha << 24) | 0x00ffa050u, 0);
                          if (gui::is_mouse_hovering_rect(center - radius * 2.f, center + radius * 2.f)) {
                            gui::set_tooltip(fan::tr("Came back just now: an update or a lost connection"));
                          }
                        }
                        else {
                          ecps_backend.came_back_ns.erase(back);
                        }
                      }
                      name_x += avatar_size + 10.f;
                    }
                    // the name on the first line; the columns beside it, or on the second line
                    f32_t text_y = row_at.y + (line_height - gui::get_font_size()) * 0.5f;
                    f32_t columns_y = two_lines ? row_at.y + line_height : text_y;
                    f32_t columns_end = row_at.x + std::max(row_width - list_buttons_width, 0.f) - 8.f;
                    f32_t voice_x = columns_end - (in_voice.empty() ? 0.f : voice_width);
                    f32_t live_x = voice_x - (sharing_now.empty() ? 0.f : live_width + (in_voice.empty() ? 0.f : column_gap));
                    f32_t midi_x = live_x - (any_midi ? midi_width + midi_gap : 0.f);
                    // the name, you and host stop before the columns (with the columns below, before the buttons)
                    f32_t name_end = two_lines ? row_at.x + std::max(hit_width - 4.f, 0.f) : std::max(midi_x - column_gap, row_at.x);
                    gui::push_clip_rect(row_at, fan::vec2(name_end, row_at.y + row_height), true);
                    gui::set_cursor_screen_pos(fan::vec2(row_at.x + name_x, text_y));
                    gui::text(fan::color(0.9f, 0.9f, 0.9f, 1.f), session.username);
                    if (is_me && row_at.x + name_x + gui::calc_text_size(session.username).x + 6.f + gui::calc_text_size(fan::tr("(you)")).x <= name_end) {
                      gui::same_line(0, 6.f);
                      gui::text(fan::color(0.4f, 0.4f, 0.45f, 1.f), fan::tr("(you)"));
                    }
                    // in your own channel "yours" at the top says it already
                    if (session.is_host && !is_host_of_selected) {
                      gui::same_line(0, 8.f);
                      gui::text(gui::palette_color(gui::widget_palette.accent_hover), fan::tr("host"));
                    }
                    gui::pop_clip_rect();
                    // playing MIDI: a green meter like the voice one, jumping with each note, with a small piano on it
                    if (f32_t midi_target = ecps_backend.midi_level((std::uint32_t)session.session_id.i); midi_target >= 0.f) {
                      f32_t& shown = gui_ptr->midi_meter_levels[(std::uint32_t)session.session_id.i];
                      f32_t dt = std::min(gui::get_io().DeltaTime, 0.1f);
                      shown = midi_target > shown ? shown + (midi_target - shown) * std::min(dt * 30.f, 1.f) : std::max(midi_target, shown - dt * 2.5f);
                      gui::set_cursor_screen_pos(fan::vec2(midi_x, columns_y));
                      fan::vec2 box_at = gui::get_cursor_screen_pos() + fan::vec2(0, -1.f);
                      gui::level_badge("", shown, lantern_style ? 0xe0161616u : 0x40909090u, 0xa030c040u, 0, midi_width);
                      f32_t box_h = gui::get_font_size() + 2.f;
                      fan::vec2 size(gui::get_font_size() * 0.95f, gui::get_font_size() * 0.7f);
                      fan::vec2 p = box_at + fan::vec2((midi_width - size.x) * 0.5f, (box_h - size.y) * 0.5f);
                      auto* list = gui::get_window_draw_list();
                      std::uint32_t ink = shown > 0.01f ? 0xffe8ffe8u : 0xffc0c0c0u;
                      f32_t key = size.x / 3.f;
                      list->add_rect_filled(p, p + size, ink, 1.5f);
                      for (int k = 1; k < 3; ++k) {
                        list->add_line(p + fan::vec2(key * k, 0), p + fan::vec2(key * k, size.y), 0xff303030u, 1.f);
                      }
                      for (int k = 1; k < 3; ++k) {
                        f32_t cx = p.x + key * k;
                        list->add_rect_filled(fan::vec2(cx - key * 0.3f, p.y), fan::vec2(cx + key * 0.3f, p.y + size.y * 0.6f), 0xff202020u);
                      }
                      if (gui::is_mouse_hovering_rect(box_at, box_at + fan::vec2(midi_width, box_h))) {
                        gui::set_tooltip(fan::tr("Playing MIDI"));
                      }
                    }
                    if (is_sharing) {
                      fan::vec2 half(live_width * 0.5f, gui::get_font_size() * 0.5f);
                      fan::vec2 center(live_x + half.x, columns_y + half.y);
                      if (live_width == live_badge_width) {
                        gui::set_cursor_screen_pos(fan::vec2(live_x, columns_y));
                        gui::badge(fan::tr("LIVE"), 0xff0c0ca0u, 0xffffffffu, live_width);
                      }
                      else {
                        gui::get_window_draw_list()->add_circle_filled(center, live_width * 0.4f, 0xff5050ffu, 16);
                      }
                      if (gui::is_mouse_hovering_rect(center - half, center + half)) {
                        gui::set_tooltip(fan::tr("Sharing their screen"));
                      }
                    }
                    if (std::find(in_voice.begin(), in_voice.end(), (std::uint32_t)session.session_id.i) != in_voice.end()) {
                      std::uint32_t speaker = (std::uint32_t)session.session_id.i;
                      // fast up, slow down, so the meter doesn't flicker between packets
                      f32_t target = voice_chat.talk_level(speaker);
                      f32_t& shown = gui_ptr->voice_meter_levels[speaker];
                      f32_t dt = std::min(gui::get_io().DeltaTime, 0.1f);
                      shown = target > shown ? shown + (target - shown) * std::min(dt * 30.f, 1.f) : std::max(target, shown - dt * 2.5f);
                      gui::set_cursor_screen_pos(fan::vec2(voice_x, columns_y));
                      // a click mutes: yourself for the others, someone else just for you
                      // "mic off": they muted their own microphone, the server says so. "muted": you muted them
                      bool self_muted = is_me ? voice_chat.muted.load() : ecps_backend.voice_muted_by_self(gui_ptr->selected_channel_id, speaker);
                      bool locally_muted = !is_me && gui_ptr->user_volume(session.username) <= 0.f;
                      // Mute others drops everyone's voice before it is even measured: their meters would just stay grey
                      bool all_muted = !is_me && voice_chat.deafened.load();
                      bool badge_muted = self_muted || locally_muted || all_muted;
                      {
                        f32_t box = voice_width;
                        fan::vec2 at = fan::vec2(voice_x, columns_y + (gui::get_font_size() - box) * 0.5f);
                        gui::set_cursor_screen_pos(at);
                        gui::invisible_button("##voice", fan::vec2(box, box));
                        auto* list = gui::get_window_draw_list();
                        fan::vec2 c = gui::icon_center(at + fan::vec2(box * 0.5f), box * 0.62f); // the circles right behind the icon
                        if (badge_muted) {
                          list->add_circle_filled(c, box * 0.5f, 0x500a0affu, 0);
                          gui::draw_icon(list, icon_e::mic_muted, c, box * 0.62f, 0xff8080ffu);
                        }
                        else {
                          // a circle only under the mouse, and a green one that grows with how loud they are
                          if (gui::is_item_hovered()) {
                            list->add_circle_filled(c, box * 0.5f, gui::tone::button_hover, 0);
                          }
                          if (shown > 0.01f) {
                            list->add_circle_filled(c, box * 0.5f * (0.45f + 0.55f * std::min(shown, 1.f)), 0xa030c040u, 0);
                          }
                          gui::draw_icon(list, icon_e::mic, c, box * 0.62f, shown > 0.01f ? 0xffe0ffe0u : 0xffb0b0b0u);
                        }
                      }
                      if (gui::is_item_hovered()) {
                        gui::set_mouse_cursor(gui::mouse_cursor_hand);
                        gui::set_tooltip(is_me
                          ? std::string(badge_muted ? fan::tr("Your microphone is muted. Click to unmute it") : fan::tr("Click to mute your microphone"))
                          : all_muted ? std::string(fan::tr("Mute others is on: you hear no one. Click to hear everyone again"))
                          : (locally_muted ? fan::trf("Click to hear {} again", session.username)
                            : self_muted ? fan::trf("{} muted their microphone. Click to mute them for you too", session.username)
                            : fan::trf("Click to mute {} for you", session.username)));
                      }
                      if (gui::is_item_clicked()) {
                        if (is_me) {
                          gui_ptr->toggle_mic_mute();
                        }
                        else if (all_muted) {
                          gui_ptr->toggle_deafen();
                        }
                        else {
                          gui_ptr->toggle_user_mute(speaker, session.username);
                        }
                      }
                    }
                    gui::pop_clip_rect();

                    // watch, on the name's line. Sending a file is in the right-click menu: its button showed only under
                    // the mouse, its empty place pushed the columns under the name
                    if (has_buttons && is_sharing) {
                      gui::set_cursor_screen_pos(fan::vec2(row_at.x + row_width - 8.f - button_size, row_at.y + (line_height - button_size) * 0.5f));
                      if (gui::icon_button("##watch", icon_e::eye, watched ? fan::tr("You are watching this") : fan::tr("Watch in Stream View"), button_size,
                        watched ? icon_style_e::accent : icon_style_e::plain)) {
                        gui_ptr->set_watch(gui_ptr->selected_channel_id, (std::uint32_t)session.session_id.i);
                        // to the picture, watching from here would otherwise change nothing you can see
                        main_tab = 1;
                      }
                    }
                    gui::set_cursor_screen_pos(row_at + fan::vec2(0, row_height + gui::get_font_size() * 0.2f));
                    gui::dummy(fan::vec2(0, 0));
                    gui::pop_id();
                  }
                }
                else {
                  gui::text_disabled(fan::tr("Loading the users..."));
                }
                if (open_user_volume) {
                  gui_ptr->remove_user_asked = false;
                  gui::open_popup("##user_volume");
                }
                gui_ptr->render_user_volume_popup();
              }
              gui::end_child();

              gui::end_tab_item();
            }

            if (is_host_of_selected && detail_tab_item(fan::tr("Manage"), 0)) {
              gui::spacing();
              if (gui::begin_child("HostControls", fan::vec2(0, 0), gui::child_flags_always_use_window_padding)) {
                gui::push_style_var(gui::style_var_item_spacing, fan::vec2(8.f, 10.f));
                // your own channel: opened by itself whenever you connect. Set once, so here and not at the top
                {
                  bool auto_host_on = gui_ptr->auto_host_is(channel_name);
                  if (gui::settings_switch(fan::tr("Open automatically"), &auto_host_on,
                    fan::tr("Opens your channel by itself whenever you connect, also after a restart: joined back if the server "
                    "still has it, made again if not"))) {
                    gui_ptr->set_auto_host(channel_name, auto_host_on);
                  }
                }
                if (gui::settings_switch(fan::tr("Preview own stream"), &gui_ptr->show_own_stream, fan::tr("Shows your own shared screen here"))) {
                  gui_ptr->set_own_stream_shown(gui_ptr->show_own_stream);
                  gui_ptr->save_ui_config();
                }
                gui_ptr->render_share_audio_checkbox();
                gui_ptr->render_channel_password_controls(gui_ptr->selected_channel_id);
                gui::dummy(fan::vec2(0, 8.f));
                gui_ptr->render_delete_channel_button(gui_ptr->selected_channel_id);
                gui::pop_style_var();
              }
              gui::end_child();
              gui::end_tab_item();
            }

            if (gui_ptr->midi_tab_wanted(gui_ptr->selected_channel_id) && detail_tab_item(fan::tr("MIDI"), 0)) {
              gui_ptr->render_midi_tab();
              gui::end_tab_item();
            }

            if (detail_tab_item(fan::tr("Logs"), 0)) {
              gui_ptr->render_logs_tab();
              gui::end_tab_item();
            }

            gui::end_tab_bar();
          }
        }
        else {
          gui::spacing();
          gui::text_wrapped_disabled(fan::tr("Pick a channel above to see who is in it. Double click one to join it."));
        }

      gui::end_group();
      gui::end_child();
    
}

void render_thread_t::ecps_gui_t::channel_list_window_t::render_stream_settings_content_compact() {
  auto* gui_ptr = &*OFFSETLESS(this, ecps_gui_t, window_handler);
  auto& engine = gui_ptr->owner->engine;

      gui::push_style_var(gui::style_var_item_spacing, fan::vec2(8.f, settings_space(2.f)));
      gui::push_style_var(gui::style_var_frame_padding, fan::vec2(gui::get_style().FramePadding.x,
        std::max(gui::get_style().FramePadding.y, gui::get_font_size() * 0.22f)));
      gui::push_style_var(gui::style_var_frame_rounding, 5.f);
      bool streaming = ecps_backend.is_streaming_to_any_channel();
      bool viewing = ecps_backend.is_viewing_any_channel();
      auto* rt = get_render_thread();

      // ---- what you share
      settings_section_icon(icon_e::monitor, fan::tr("SHARING"));
      settings_group_begin();
      gui_ptr->render_capture_source();
      if (rt) {
        gui_ptr->render_stream_preset_row();
      }
      if (streaming && rt) {
        gui_ptr->resolution_controls.render_resolution_controls(false);

        gui::settings_row(fan::tr("Framerate"), [&] {
          static constexpr f32_t common[] = {15, 24, 30, 60, 90, 120, 144, 165, 240};
          gui::slider("##framerate_compact", &gui_ptr->stream_settings.framerate, 3.f, 244.f, common);
          if (gui::is_item_deactivated_after_edit()) {
            rt->screen_encoder.config_.frame_rate = gui_ptr->stream_settings.framerate;
            std::lock_guard<std::mutex> lock(rt->screen_encoder.mutex);
            rt->screen_encoder.update_flags |= codec_update_e::frame_rate;
            // Automatic: the bitrate follows the framerate too, not only the resolution
            if (!gui_ptr->lossless && gui_ptr->stream_settings.bitrate_mode == 0) {
              rt->screen_encoder.config_.bitrate = dynamic_config_t::get_adaptive_bitrate();
              rt->screen_encoder.update_flags |= codec_update_e::rate_control;
            }
          }
        });

        gui_ptr->render_share_audio_checkbox();
      }
      settings_group_end();

      // ---- what you watch
      if (viewing) {
        settings_section_icon(icon_e::speaker, fan::tr("WATCHING"));
        settings_group_begin();
        gui_ptr->render_play_audio_controls();
        settings_group_end();
      }

      // ---- on the graphics card or on the processor
      gui_ptr->render_video_choice();

      // ---- how it shows
      settings_section_icon(icon_e::eye, fan::tr("DISPLAY"));
      settings_group_begin();
      if (gui::settings_switch(fan::tr("Stats over the picture"), &gui_ptr->show_stream_stats,
        fan::tr("Drag the box to move it"))) {
        gui_ptr->save_ui_config();
      }
      if (gui_ptr->show_stream_stats) {
        settings_hint(fan::tr("FPS and bitrate are drawn over the picture"));
      }
      if (gui::settings_switch(fan::tr("Always show the bottom bar"), &gui_ptr->keep_stream_toolbar,
        fan::tr("Off: it hides unless the mouse is near the bottom"))) {
        gui_ptr->save_ui_config();
      }
      if (gui::settings_switch(fan::tr("Own preview in the corner"), &gui_ptr->own_preview_corner,
        fan::tr("While you share and watch someone, your own screen shows small in the corner of theirs. Right click it to hide it"))) {
        gui_ptr->save_ui_config();
      }
      gui::settings_row(fan::tr("People at the stream"), [&] {
        const char* names[] = {fan::tr("Off"), fan::tr("Bar"), fan::tr("List"), fan::tr("Row")};
        if (int clicked = gui::segmented("##people_shape", names, 4, gui_ptr->people_on ? gui_ptr->people_shape + 1 : 0); clicked >= 0) {
          gui_ptr->set_people_shape(clicked - 1);
        }
      });
      bool remote_control = gui_ptr->stream_settings.input_control != 0;
      if (gui::settings_switch(fan::tr("Remote control"), &remote_control,
        fan::tr("Viewers can use your mouse and keyboard"))) {
        if (remote_control) {
          // turning it on hands the PC to others, so it waits for a yes
          gui::open_dialog("##remote_control_confirm");
        }
        else {
          gui_ptr->stream_settings.input_control = 0;
          gui_ptr->send_input_control_flag();
        }
      }
      if (gui::begin_dialog("##remote_control_confirm", icon_e::monitor, fan::tr("Let other people control your PC?"),
        fan::tr("Viewers can move your mouse and type on your keyboard until you turn it off."), true)) {
        auto answer = gui::dialog_buttons(fan::tr("Allow"), fan::tr("Cancel"), true, true);
        if (answer == gui::dialog_answer_e::yes) {
          gui_ptr->stream_settings.input_control = 1;
          gui_ptr->send_input_control_flag();
        }
        if (answer != gui::dialog_answer_e::none) {
          gui::close_current_popup();
        }
        gui::end_dialog();
      }
      if (remote_control) {
        settings_warning(gui_ptr->stop_key_name.empty() ? fan::tr("Viewers can use your mouse and keyboard") :
          fan::trf("Viewers can use your mouse and keyboard. {} stops it at any time", gui_ptr->stop_key_name));
      }
      settings_group_end();

      // ---- the details, folded away
      gui::dummy(fan::vec2(0, 6.f));
      if (settings_fold(fan::tr("Advanced"), &advanced_open)) {
        if (streaming && rt) {
          gui_ptr->resolution_controls.render_aspect_control();
          gui_ptr->render_hdr_light();
          if (gui::settings_switch(fan::tr("Lossless"), &gui_ptr->lossless,
            fan::tr("HEVC 4:4:4 at QP 0. Very fast link, 1440p or lower, HEVC 4:4:4 viewers"))) {
            gui_ptr->apply_lossless();
            gui_ptr->save_ui_config();
          }
          if (gui_ptr->lossless) {
            settings_warning(fan::tr("Very high bitrate; 1440p or lower and a very fast link"));
          }
          else {
            gui::settings_row(fan::tr("Bitrate"), [&] {
              const char* bitrate_modes[] = { fan::tr("Automatic"), fan::tr("Manual") };
              if (gui::combo("##bitrate_mode", &gui_ptr->stream_settings.bitrate_mode, bitrate_modes, 2)) {
                gui_ptr->stream_settings.use_adaptive_bitrate = gui_ptr->stream_settings.bitrate_mode == 0;
                // the encoder kept the other choice's bitrate until something else changed it
                rt->screen_encoder.config_.bitrate = (int)dynamic_config_t::get_adaptive_bitrate();
                std::lock_guard<std::mutex> lock(rt->screen_encoder.mutex);
                rt->screen_encoder.update_flags |= codec_update_e::rate_control;
              }
              if (gui::is_item_hovered()) {
                gui::set_tooltip(fan::tr("Automatic sends more when the picture is hard, like grass and leaves in a game, and less when it is easy or viewers lose packets"));
              }
            });
            if (gui_ptr->stream_settings.bitrate_mode == 0) {
              gui::settings_row(fan::tr("Max Mbit/s"), [&] {
                static constexpr f32_t common[] = {10, 20, 30, 40, 50, 60, 80, 100};
                gui::slider("##max_bitrate", &gui_ptr->stream_settings.max_bitrate_mbps, 5.f, 100.f, common, gui::slider_flags_always_clamp);
                if (gui::is_item_hovered()) {
                  gui::set_tooltip(fan::tr("The most Automatic sends. Keep it under your upload speed"));
                }
                if (gui::is_item_deactivated_after_edit()) {
                  gui_ptr->save_stream_settings_now();
                }
              });
            }
            if (ecps_backend.share_needs_bitrate.load(std::memory_order_relaxed)) {
              settings_warning(gui_ptr->stream_settings.bitrate_mode == 1 ?
                fan::tr("The picture loses detail at this bitrate. Raise it or pick Automatic") :
                gui_ptr->video_codec == 0 ? fan::tr("The picture loses detail even at the most it may send. HEVC or AV1 look better") :
                fan::tr("The picture loses detail even at the most it may send"));
            }
            if (gui_ptr->stream_settings.bitrate_mode == 1) {
              gui::settings_row(fan::tr("Mbit/s"), [&] {
                static constexpr f32_t common[] = {2.5f, 5, 10, 15, 20, 25, 30, 40, 50};
                if (gui::slider("##bitrate_compact", &gui_ptr->stream_settings.bitrate_mbps, 0.5f, 50.0f, common, gui::slider_flags_always_clamp)) {
                  // the encode thread takes it from there, not at every step of the drag
                  rt->screen_encoder.config_.bitrate = gui_ptr->stream_settings.bitrate_mbps * 1000000;
                }
              });
            }
          }
          render_encoder_row(rt);
          render_scaling_row(rt);
        }
        if (viewing) {
          render_decoder_row();
        }
        if (streaming) {
          if (gui::button(fan::tr("Reset quality settings"))) {
            gui_ptr->stream_settings.preset = 0;
            gui_ptr->stream_settings.selected_resolution = 0;
            gui_ptr->stream_settings.framerate = 30;
            gui_ptr->stream_settings.bitrate_mbps = 5;
            gui_ptr->stream_settings.input_control = 0;
            gui_ptr->send_input_control_flag();
            if (gui_ptr->lossless) {
              gui_ptr->lossless = false;
              gui_ptr->apply_lossless();
              gui_ptr->save_ui_config();
            }
          }
          if (gui::is_item_hovered()) {
            gui::set_tooltip(fan::tr("30 fps, 5 Mbit/s, remote control off"));
          }
        }
      }
      if (settings_fold(fan::tr("Network"), &network_open)) {
        render_network_details();
      }
      gui::pop_style_var(3);
    
}

void render_thread_t::ecps_gui_t::channel_list_window_t::render_encoder_row(render_thread_t* rt) {
  auto* gui_ptr = &*OFFSETLESS(this, ecps_gui_t, window_handler);
  auto& engine = gui_ptr->owner->engine;

      static auto encoder_names = [] {
        auto* rt = render_thread_ptr.load(std::memory_order_acquire);
        if (!rt) {
          return std::vector<std::string>{"libx264"};
        }
        return rt->screen_encoder.get_encoders();
      }();
      static auto encoder_options = [] {
        std::vector<const char*> names;
        for (const auto& name : encoder_names) {
          names.push_back(name.c_str());
        }
        return names;
      }();

      auto codec_of = [](const std::string& name) {
        return name.find("265") != std::string::npos || name.find("hevc") != std::string::npos ? codec_config_t::H265 :
          name.find("av1") != std::string::npos ? codec_config_t::AV1 : codec_config_t::H264;
      };
      // the encoder in use is the one shown: the Codec choice (VIDEO) changes it too, and a saved pick from before
      // stayed in this list while another one encoded. None open before the first share: the first of the chosen codec
      {
        std::string in_use = rt->screen_encoder.encoder_.get_codec_name();
        const auto& config = rt->screen_encoder.config_;
        for (int i = 0; i < (int)encoder_names.size(); ++i) {
          const std::string& name = encoder_names[i];
          if (in_use.empty() ? codec_of(name) == config.codec && name.starts_with("lib") == config.software_only :
            name == in_use || name + "_gpu" == in_use) {
            gui_ptr->stream_settings.selected_encoder = i;
            break;
          }
        }
      }
      gui::settings_row(fan::tr("Encoder"), [&] {
        if (!gui::combo("##encoder_compact", &gui_ptr->stream_settings.selected_encoder, encoder_options.data(), encoder_options.size())) {
          return;
        }
        auto codec_type = codec_of(encoder_names[gui_ptr->stream_settings.selected_encoder]);
        rt->screen_encoder.config_.codec = codec_type;
        // the Codec choice in VIDEO follows, and is saved
        gui_ptr->video_codec = (int)codec_type;
        gui_ptr->save_ui_config();
        rt->screen_encoder.new_codec = gui_ptr->stream_settings.selected_encoder;
        rt->screen_encoder.update_flags |= codec_update_e::codec;
        rt->screen_encoder.encode_write_flags |= codec_update_e::force_keyframe;
      });
    
}

void render_thread_t::ecps_gui_t::channel_list_window_t::render_scaling_row(render_thread_t* rt) {
  auto* gui_ptr = &*OFFSETLESS(this, ecps_gui_t, window_handler);
  auto& engine = gui_ptr->owner->engine;

      static auto quality_options = []() {
        std::vector<const char*> options;
        for (int i = 0; i < 5; ++i) {
          options.push_back(fan::graphics::get_scaling_quality_name(static_cast<codec_config_t::scaling_quality_e>(i)));
        }
        return options;
      }();
      gui::settings_row(fan::tr("Scaling"), [&] {
        if (gui::combo("##scaling_quality", &gui_ptr->stream_settings.selected_scaling_quality, quality_options.data(), quality_options.size())) {
          rt->screen_encoder.update_scaling_quality(static_cast<codec_config_t::scaling_quality_e>(gui_ptr->stream_settings.selected_scaling_quality));
        }
      });
    
}

void render_thread_t::ecps_gui_t::channel_list_window_t::render_decoder_row() {
  auto* gui_ptr = &*OFFSETLESS(this, ecps_gui_t, window_handler);
  auto& engine = gui_ptr->owner->engine;

      static auto decoder_names = [] {
        auto* rt = render_thread_ptr.load(std::memory_order_acquire);
        if (!rt) {
          return std::vector<std::string>{"h264_cuvid", "auto-detect", "libx264", "libx265", "libaom-av1"};
        }
        return rt->screen_decoder.get_decoders();
      }();
      static bool decoder_inited = false;
      if (!decoder_inited) {
        decoder_inited = true;
        if (auto* rt = render_thread_ptr.load(std::memory_order_acquire)) {
          for (int i = 0; i < decoder_names.size(); i++) {
            if (decoder_names[i] == rt->screen_decoder.name) {
              gui_ptr->stream_settings.selected_decoder = i;
              break;
            }
          }
          if (gui_ptr->stream_settings.selected_decoder >= decoder_names.size()) {
            for (int i = 0; i < decoder_names.size(); i++) {
              if (decoder_names[i] == "auto-detect") {
                gui_ptr->stream_settings.selected_decoder = i;
                break;
              }
            }
          }
        }
      }
      static auto decoder_options = [] {
        std::vector<const char*> names;
        for (const auto& name : decoder_names) {
          names.push_back(name.c_str());
        }
        return names;
      }();

      gui::settings_row(fan::tr("Decoder"), [&] {
        if (!gui::combo("##decoder_compact", &gui_ptr->stream_settings.selected_decoder, decoder_options.data(), decoder_options.size())) {
          return;
        }
        auto* rt = render_thread_ptr.load(std::memory_order_acquire);
        if (!rt) {
          return;
        }
        std::string decoder_name = decoder_names[gui_ptr->stream_settings.selected_decoder];
        std::string codec_type = "h264";
        if (decoder_name.find("hevc") != std::string::npos) {
          codec_type = "hevc";
        }
        else if (decoder_name.find("av1") != std::string::npos) {
          codec_type = "av1";
        }
        rt->screen_decoder.new_codec = gui_ptr->stream_settings.selected_decoder;
        rt->screen_decoder.update_flags |= codec_update_e::codec;
        rt->screen_decoder.name = codec_type;
        gui_ptr->request_idr_reset();
      });
    
}

void render_thread_t::ecps_gui_t::channel_list_window_t::render_network_details() {
  auto* gui_ptr = &*OFFSETLESS(this, ecps_gui_t, window_handler);
  auto& engine = gui_ptr->owner->engine;

      auto& stats = ecps_backend.view.m_stats;
      fan::color good(0.5f, 1.f, 0.6f, 1.f);
      fan::color bad(1.f, 0.5f, 0.5f, 1.f);

      stat_row(fan::tr("Ping"), fan::to_string(ecps_backend.ping_ms, 1) + " ms");
      if (auto* rt = get_render_thread(); rt && ecps_backend.is_streaming_to_any_channel()) {
        stat_row(fan::tr("Encode path"), rt->screen_encoder.encoder_.uses_gpu_frames() ? fan::tr("GPU") : fan::tr("CPU"));
      }
      stat_row(fan::tr("Capture"), fan::to_string(stage_times.capture.ms.load(), 2) + " ms");
      stat_row(fan::tr("Encode"), fan::to_string(stage_times.encode.ms.load(), 2) + " ms");
      stat_row(fan::tr("Decode"), fan::to_string(stage_times.decode.ms.load(), 2) + " ms");
      stat_row(fan::tr("Upload"), fan::to_string(stage_times.upload.ms.load(), 2) + " ms");

      gui::separator();
      stat_row(fan::tr("Frames"), std::to_string(stats.Frame_Total));
      stat_row(fan::tr("Frames dropped"), std::to_string(stats.Frame_Drop));
      if (stats.Frame_Total > 0) {
        double rate = (double)stats.Frame_Drop * 100.0 / stats.Frame_Total;
        stat_row(fan::tr("Frame drop rate"), fan::to_string(rate, 2) + " %", rate > 5.0 ? bad : good);
      }
      std::uint64_t packet_drops = stats.Packet_HeadDrop + stats.Packet_BodyDrop;
      stat_row(fan::tr("Packets"), std::to_string(stats.Packet_Total));
      stat_row(fan::tr("Packets lost"), std::to_string(packet_drops));
      if (gui::is_item_hovered()) {
        gui::set_tooltip(fan::trf("{} first parts, {} other parts", stats.Packet_HeadDrop, stats.Packet_BodyDrop));
      }
      if (stats.Packet_Total > 0) {
        double rate = (double)packet_drops * 100.0 / stats.Packet_Total;
        stat_row(fan::tr("Packet loss"), fan::to_string(rate, 2) + " %", rate > 2.0 ? bad : good);
      }

      if (ecps_backend.is_streaming_to_any_channel()) {
        gui::separator();
        auto& flow = ecps_backend.share.m_NetworkFlow;
        double fill = flow.BucketSize ? (double)flow.Bucket * 100.0 / flow.BucketSize : 0.0;
        stat_row(fan::tr("Send budget"), fan::to_string(fill, 0) + " %", fill < 20.0 ? bad : good);
        if (gui::is_item_hovered()) {
          gui::set_tooltip(fan::tr("Low: the stream is held back"));
        }
      }

      if (gui::button(fan::tr("Reset counters"))) {
        stats.Frame_Drop = 0;
        stats.Frame_Total = 0;
        stats.Packet_Total = 0;
        stats.Packet_HeadDrop = 0;
        stats.Packet_BodyDrop = 0;
      }
    
}

void render_thread_t::ecps_gui_t::channel_list_window_t::process_stream_settings() {
  auto* gui_ptr = &*OFFSETLESS(this, ecps_gui_t, window_handler);
  auto& engine = gui_ptr->owner->engine;

      gui_ptr->load_side_panel_layout();
      fan::vec2 avail = gui::get_content_region_avail();
      f32_t left_padding = 8.f;
      f32_t right_padding = 12.f;
      f32_t handle = 8.f;
      fan::vec2 origin = gui::get_cursor_screen_pos() + fan::vec2(left_padding, 0);
      fan::vec2 area(avail.x - left_padding - right_padding, avail.y - gui::get_style().ItemSpacing.y);
      if (area.x < 100.f || area.y < 100.f) {
        return;
      }
      // the side panels and the stream are attached to the window's edges, from the top bar down
      fan::vec2 view_min = gui::get_window_pos();
      fan::vec2 view_max = view_min + gui::get_window_size();
      if (!gui_ptr->ui_autohide) {
        view_min.y += gui::get_frame_height() + 19.f; // the bar (render_top_bar) and its line
      }
      gui_ptr->side_view_min = view_min;
      gui_ptr->side_view_max = view_max;
      // no strip left above and under the stream: your own preview and the user list could not go to the very edge
      origin.y = view_min.y;
      area.y = view_max.y - view_min.y;
      bool right = !gui_ptr->panels_on(0).empty();
      bool bottom = !gui_ptr->panels_on(1).empty();
      bool left = !gui_ptr->panels_on(2).empty();
      // a side pushed against its edge: a grip there brings it back
      f32_t grip = gui_ptr->side_grip_size;
      f32_t strip = gui_ptr->side_strip_width();
      bool right_grip = gui_ptr->side_hidden[0] && !gui_ptr->panels_docked(0).empty();
      bool bottom_grip = gui_ptr->side_hidden[1] && !gui_ptr->panels_docked(1).empty();
      bool left_grip = gui_ptr->side_hidden[2] && !gui_ptr->panels_docked(2).empty();
      f32_t height = 0.f;
      // each side slides in and out: what shows of it now. Shut, its glass gets narrower with the strip at the edge
      auto slide = [&](int side, bool open) {
        f32_t& value = gui_ptr->side_slide[side];
        if (value < 0.f) {
          value = open ? 1.f : 0.f;
        }
        return gui::approach(value, open ? 1.f : 0.f, 16.f, 0.004f);
      };
      f32_t right_slide = slide(0, right), bottom_slide = slide(1, bottom), left_slide = slide(2, left);
      height = std::round(std::clamp(gui_ptr->side_panel_height, 150.f, area.y * 0.7f));
      f32_t height_shown = std::round(height * bottom_slide);
      f32_t side_height = view_max.y - view_min.y - height_shown;
      f32_t top_height = std::min(height_shown > 0.f ? view_max.y - height_shown - handle - origin.y : area.y,
        area.y - (bottom_grip ? grip : 0.f));
      // the left one starts wide, the channels in it want room
      if (gui_ptr->side_left_width <= 0.f) {
        gui_ptr->side_left_width = std::max(area.x * 0.42f, 420.f);
      }
      f32_t share = left && right ? 0.4f : 0.7f;
      f32_t right_width = std::clamp(gui_ptr->stream_settings.settings_panel_width, 250.f, std::max(250.f, area.x * share));
      f32_t left_width = std::clamp(gui_ptr->side_left_width, 250.f, std::max(250.f, area.x * share));
      right_width = std::round(right_width);
      left_width = std::round(left_width);
      f32_t right_shut = right_grip ? strip : 0.f, left_shut = left_grip ? strip : 0.f;
      // Room a little wider than the stream: it is shown at its own size there, for sharp text (setup_network_frame), and
      // left a gap at both sides. A side panel takes that. What it was dragged to stays as it is, so past the few
      // pixels it follows the mouse again
      // a side dragged away lies over the stream and takes no room
      bool right_over = gui_ptr->update_side_peek(0, right ? right_width : right_shut);
      bool left_over = gui_ptr->update_side_peek(2, left ? left_width : left_shut);
      bool right_fits = right && !right_over, left_fits = left && !left_over;
      if (auto* rt = get_render_thread(); rt && (left_fits || right_fits) && gui_ptr->network_frame_helper.zoom <= 1.f &&
        rt->network_frame.get_image() != engine.default_texture) {
        fan::vec2 native = fan::vec2(rt->screen_decoder.decoded_size);
        f32_t room = view_max.x - view_min.x - (left_over ? 0.f : left ? left_width : left_shut) - (right_over ? 0.f : right ? right_width : right_shut);
        if (native.x > 0.f && room > native.x && room <= native.x * network_frame_helper_t::native_up_to && native.y <= top_height + 1.f) {
          bool to_right = right_fits && (!left_fits || gui_ptr->side_resizing_side == 0);
          (to_right ? right_width : left_width) += std::floor(room - native.x);
        }
      }
      f32_t right_shown = std::round((right_shut + (right_width - right_shut) * right_slide) * gui_ptr->side_peek[0]);
      f32_t left_shown = std::round((left_shut + (left_width - left_shut) * left_slide) * gui_ptr->side_peek[2]);
      f32_t right_taken = std::round(right_shown * gui_ptr->side_room[0]), left_taken = std::round(left_shown * gui_ptr->side_room[2]);
      // the auto-hide bar comes down over the top: the side panels move under it, the stream stays (its overlays move)
      f32_t under_bar = std::clamp(gui_ptr->autohide_bar_bottom - view_min.y, 0.f, side_height * 0.5f);
      auto panel = [&](int side, fan::vec2 at, fan::vec2 size) {
        if (side != 1) {
          at.y += under_bar;
          size.y -= under_bar;
        }
        bool upper = !gui_ptr->panels_on(side, 0).empty();
        bool lower = side != 1 && !gui_ptr->panels_on(side, 1).empty();
        if (upper && lower) {
          gui_ptr->render_side_split(side, at, size);
          return;
        }
        gui::set_cursor_screen_pos(at);
        begin_docked_panel(("##side_panel_" + std::to_string(side)).c_str(), size, side);
        gui_ptr->render_side_panel_content(side, upper ? 0 : 1);
        gui::end_child();
      };
      // the window's own clip stops at half its padding
      gui::push_clip_rect(gui::get_window_pos(), view_max, false);
      // the stream reaches the panels, or the window's edges. What a panel is dragged by lies over the stream's edge
      f32_t x = view_min.x + left_taken;
      auto edge = [&](int side, fan::vec2 at) {
        gui::set_cursor_screen_pos(at);
        gui::push_style_var(gui::style_var_window_padding, fan::vec2(0, 0));
        gui::set_next_window_bg_alpha(0);
        gui::begin_child(("##side_edge_" + std::to_string(side)).c_str(), fan::vec2(handle, side_height), false,
          gui::window_flags_no_scrollbar | gui::window_flags_no_scroll_with_mouse);
        gui_ptr->render_side_panel_handle(fan::vec2(handle, side_height), side);
        gui::end_child();
        gui::pop_style_var();
      };
      // the left and right sides, each in a window of its own so it can lie over the stream: a panel, or the strip of icons
      auto side_part = [&](int side, bool open, bool shut, f32_t shown, f32_t width) {
        if (shown <= 0.f) {
          return;
        }
        fan::vec2 at(side == 2 ? view_min.x : view_max.x - shown, view_min.y + under_bar);
        fan::vec2 size(shown, side_height - under_bar);
        gui::set_cursor_screen_pos(at);
        gui::push_style_var(gui::style_var_window_padding, fan::vec2(0, 0));
        gui::set_next_window_bg_alpha(0);
        gui::begin_child(("##side_part_" + std::to_string(side)).c_str(), size, false, gui::window_flags_no_scrollbar | gui::window_flags_no_scroll_with_mouse);
        gui::pop_style_var();
        if (gui_ptr->side_room[side] < 1.f) {
          // the stream would shine through the glass
          gui::get_window_draw_list()->add_rect_filled(at, at + size, (gui::get_color_u32(gui::col_window_bg) & 0x00ffffffu) | 0xf4000000u);
        }
        if (open) {
          panel(side, fan::vec2(side == 2 ? at.x + shown - width : at.x, view_min.y), fan::vec2(width, side_height));
        }
        else if (shut) {
          f32_t glass = std::max(shown, strip);
          gui::set_cursor_screen_pos(fan::vec2(side == 2 ? at.x + std::min(0.f, shown - strip) : at.x + glass - strip, at.y));
          gui_ptr->render_side_strip(fan::vec2(strip, size.y), side, glass);
        }
        else {
          docked_glass(gui::get_window_draw_list(), at, at + size, side, true);
        }
        gui_ptr->side_in_use[side] = gui::is_window_focused(gui::focused_flags_child_windows) && gui::is_any_item_active();
        gui::end_child();
      };
      f32_t stream_end = view_max.x - right_taken;
      f32_t stream_width = std::max(stream_end - x, 50.f);
      gui::set_cursor_screen_pos(fan::vec2(x, origin.y));
      gui_ptr->side_cover_left = std::max(left_shown - left_taken, 0.f);
      gui_ptr->side_cover_right = std::max(right_shown - right_taken, 0.f);
      render_stream_area("##stream_display_split", fan::vec2(stream_width, std::max(top_height, 50.f)));
      gui_ptr->side_cover_left = gui_ptr->side_cover_right = 0.f;
      side_part(2, left, left_grip, left_shown, left_width);
      if (left && left_shown > 0.f) {
        edge(2, fan::vec2(view_min.x + left_shown, view_min.y));
      }
      if (right && right_shown > 0.f) {
        edge(0, fan::vec2(view_max.x - right_shown - handle, view_min.y));
      }
      side_part(0, right, right_grip, right_shown, right_width);
      if (bottom) {
        gui::set_cursor_screen_pos(fan::vec2(x, view_max.y - height_shown - handle));
        gui_ptr->render_side_panel_handle(fan::vec2(stream_width, handle), 1);
        panel(1, fan::vec2(view_min.x, view_max.y - height_shown), fan::vec2(view_max.x - view_min.x, height));
      }
      else if (height_shown > 0.f) {
        docked_glass(gui::get_window_draw_list(), fan::vec2(view_min.x, view_max.y - height_shown), view_max, 1, true);
      }
      else if (bottom_grip) {
        gui::set_cursor_screen_pos(fan::vec2(x, origin.y + top_height));
        gui_ptr->render_side_grip(fan::vec2(stream_width, grip), 1);
      }
      gui::pop_clip_rect();
      gui_ptr->render_side_panel_drop();
    
}

void render_thread_t::ecps_gui_t::channel_list_window_t::process_no_stream_settings() {
  auto* gui_ptr = &*OFFSETLESS(this, ecps_gui_t, window_handler);
  auto& engine = gui_ptr->owner->engine;

      // the stream gets all of the window under the top bar, as with side panels (process_stream_settings)
      fan::vec2 view_min = gui::get_window_pos();
      fan::vec2 view_max = view_min + gui::get_window_size();
      if (!gui_ptr->ui_autohide) {
        view_min.y += gui::get_frame_height() + 19.f;
      }

      if (ecps_backend.channel_info.empty() && !ecps_backend.coming_back()) {
        if (auto rt = get_render_thread(); rt) {
          if (rt->network_frame.get_image() != engine.default_texture) {
            ecps_flick("picture cleared: in no channel");
          }
          gui_ptr->clear_picture();
        }
      }
      // the window's own clip stops at half its padding
      gui::push_clip_rect(view_min, view_max, false);
      gui::set_cursor_screen_pos(view_min);
      render_stream_area("##stream_display", view_max - view_min);
      gui::pop_clip_rect();
    
}

void render_thread_t::ecps_gui_t::channel_list_window_t::render_stream_area(const char* id, fan::vec2 size) {
  auto* gui_ptr = &*OFFSETLESS(this, ecps_gui_t, window_handler);
  auto& engine = gui_ptr->owner->engine;

      // the people as a bar take their place from the stream, at its top or bottom
      if (f32_t bar = gui_ptr->people_bar_height(); bar > 0.f && size.y > bar * 3.f) {
        fan::vec2 at = gui::get_cursor_screen_pos();
        size.y -= bar;
        fan::vec2 bar_at = at + fan::vec2(0.f, gui_ptr->people_bottom ? size.y : 0.f);
        gui_ptr->render_people(bar_at, bar_at + fan::vec2(size.x, bar), true);
        gui::set_cursor_screen_pos(at + fan::vec2(0.f, gui_ptr->people_bottom ? 0.f : bar));
      }
      gui::set_next_window_bg_alpha(0);
      gui::begin_child(id, size, false);
      gui::set_viewport(engine.orthographic_render_view);
      gui_ptr->stream_area_min = gui::get_window_pos();
      gui_ptr->stream_area_max = gui_ptr->stream_area_min + size;
      gui_ptr->stream_area_shown = true;

      if (auto rt = get_render_thread(); rt) {
        fan::vec2 stream_area = gui::get_content_region_avail();
        gui_ptr->network_frame_helper.setup_network_frame(stream_area);
        // Black bars beside the picture, not over it: the picture is drawn by the engine under the whole gui, a
        // black rectangle over the stream area hid it. With no picture the whole area is black
        {
          auto* list = gui::get_window_draw_list();
          fan::vec2 area_min = gui::get_window_pos();
          fan::vec2 area_max = area_min + size;
          if (rt->network_frame.get_image() == engine.default_texture) {
            // nothing to show: no black box, the background shows through under a panel's tint like the rest of the
            // window. The theme then draws its background over this area too (it leaves out only a shown picture).
            // Your own preview in the corner (watching nobody) is drawn under the gui like a picture: the theme and
            // the tint leave its place out
            fan::vec2 o0 = area_min + gui_ptr->network_frame_helper.own_min;
            fan::vec2 o1 = area_min + gui_ptr->network_frame_helper.own_max;
            std::uint32_t tint = gui::get_color_u32(gui::col_child_bg);
            if (o1.x > o0.x && o1.y > o0.y) {
              gui_ptr->stream_area_min = o0;
              gui_ptr->stream_area_max = o1;
              auto fill = [&](fan::vec2 a, fan::vec2 b) {
                if (b.x > a.x && b.y > a.y) {
                  list->add_rect_filled(a, b, tint);
                }
              };
              fan::vec2 c0(std::clamp(o0.x, area_min.x, area_max.x), std::clamp(o0.y, area_min.y, area_max.y));
              fan::vec2 c1(std::clamp(o1.x, area_min.x, area_max.x), std::clamp(o1.y, area_min.y, area_max.y));
              fill(area_min, fan::vec2(area_max.x, c0.y));
              fill(fan::vec2(area_min.x, c1.y), area_max);
              fill(fan::vec2(area_min.x, c0.y), fan::vec2(c0.x, c1.y));
              fill(fan::vec2(c1.x, c0.y), fan::vec2(area_max.x, c1.y));
            }
            else {
              gui_ptr->stream_area_shown = false;
              list->add_rect_filled(area_min, area_max, tint);
            }
          }
          else {
            fan::vec2 center = area_min + gui_ptr->network_frame_helper.shown_position;
            fan::vec2 half = gui_ptr->network_frame_helper.shown_half;
            fan::vec2 p_min(std::clamp(center.x - half.x, area_min.x, area_max.x), std::clamp(center.y - half.y, area_min.y, area_max.y));
            fan::vec2 p_max(std::clamp(center.x + half.x, area_min.x, area_max.x), std::clamp(center.y + half.y, area_min.y, area_max.y));
            // the own preview can be dragged onto a bar: the bar leaves its place out, it is drawn under the gui
            fan::vec2 o0 = area_min + gui_ptr->network_frame_helper.own_min;
            fan::vec2 o1 = area_min + gui_ptr->network_frame_helper.own_max;
            auto fill = [&](fan::vec2 a, fan::vec2 b) {
              if (b.x > a.x && b.y > a.y) {
                list->add_rect_filled(a, b, 0xff000000u);
              }
            };
            auto bar = [&](fan::vec2 a, fan::vec2 b) {
              fan::vec2 c0(std::max(a.x, o0.x), std::max(a.y, o0.y));
              fan::vec2 c1(std::min(b.x, o1.x), std::min(b.y, o1.y));
              if (c1.x <= c0.x || c1.y <= c0.y) {
                fill(a, b);
                return;
              }
              fill(a, fan::vec2(b.x, c0.y));
              fill(fan::vec2(a.x, c1.y), b);
              fill(fan::vec2(a.x, c0.y), fan::vec2(c0.x, c1.y));
              fill(fan::vec2(c1.x, c0.y), fan::vec2(b.x, c1.y));
            };
            if (gui_ptr->stream_bars_backdrop) {
              // the background beside the picture, no bars: the theme leaves out only the picture and the preview
              gui_ptr->stream_area_min = p_min;
              gui_ptr->stream_area_max = p_max;
              if (o1.x > o0.x && o1.y > o0.y) {
                gui_ptr->stream_hole2_shown = true;
                gui_ptr->stream_hole2_min = o0;
                gui_ptr->stream_hole2_max = o1;
              }
            }
            else {
              bar(area_min, fan::vec2(area_max.x, p_min.y));
              bar(fan::vec2(area_min.x, p_max.y), area_max);
              bar(fan::vec2(area_min.x, p_min.y), fan::vec2(p_min.x, p_max.y));
              bar(fan::vec2(p_max.x, p_min.y), fan::vec2(area_max.x, p_max.y));
            }
          }
        }
        // the frame rate is in the "Watching" box at the top, a number of its own lay on the picture
        {
          // a faint frame around your own preview, it melted into the picture under it
          fan::vec2 own_a = gui::get_window_pos() + gui_ptr->network_frame_helper.own_min;
          fan::vec2 own_b = gui::get_window_pos() + gui_ptr->network_frame_helper.own_max;
          if (own_b.x > own_a.x && own_b.y > own_a.y) {
            gui::get_window_draw_list()->add_rect(own_a - fan::vec2(1.f), own_b + fan::vec2(1.f), 0x50ffffffu, 0.f, 0, 1.f);
          }
        }
        gui_ptr->draw_host_cursor();
        gui_ptr->draw_pen();
        gui_ptr->draw_own_corner_strokes();

        // sharing at a smaller size because the graphics card's memory is full: a small note at the top of the stream
        // view (the toolbar is at the bottom). It fades out after 8 s and its X hides it; a new size shows it again.
        // The longer explanation is its tooltip
        {
          static int note_percent = 100;
          static std::chrono::steady_clock::time_point note_since;
          static bool note_closed = false;
          int percent = ecps_backend.share_gpu_memory_percent.load(std::memory_order_relaxed);
          if (!ecps_backend.is_streaming_to_any_channel()) {
            percent = 100;
          }
          if (percent != note_percent) {
            note_percent = percent;
            note_since = std::chrono::steady_clock::now();
            note_closed = false;
          }
          f32_t age = std::chrono::duration<f32_t>(std::chrono::steady_clock::now() - note_since).count();
          f32_t alpha = std::clamp(9.f - age, 0.f, 1.f); // 8 s, then a second of fading
          if (percent < 100 && !note_closed && alpha > 0.f) {
            std::string note = fan::trf("GPU memory almost full: stream at {}% size", percent);
            fan::vec2 text = gui::calc_text_size(note);
            f32_t pad = 10.f, close = text.y;
            fan::vec2 size(text.x + close + pad * 3.f, text.y + pad);
            fan::vec2 base = gui::get_window_pos();
            fan::vec2 at(base.x + std::max(8.f, (stream_area.x - size.x) * 0.5f), base.y + 10.f);
            auto* list = gui::get_window_draw_list();
            auto faded = [alpha](std::uint32_t color) {
              return (color & 0x00ffffffu) | ((std::uint32_t)(((color >> 24) & 0xff) * alpha) << 24);
            };
            list->add_rect_filled(at, at + size, faded(0xc8101418u), size.y * 0.5f);
            list->add_text(at + fan::vec2(pad, pad * 0.5f), faded(0xff9fd8ffu), note.c_str());
            gui::set_cursor_screen_pos(at);
            gui::invisible_button("##gpu_memory_note", fan::vec2(text.x + pad * 1.5f, size.y));
            if (gui::is_item_hovered()) {
              note_since = std::chrono::steady_clock::now(); // stays while the mouse is on it
              gui::set_tooltip(fan::tr("The game uses almost all of the graphics card's memory, so your stream is sent smaller. Lower the game's settings and it goes back up by itself"));
            }
            fan::vec2 x_at(at.x + text.x + pad * 2.f, at.y + pad * 0.5f);
            gui::set_cursor_screen_pos(x_at);
            if (gui::invisible_button("##gpu_memory_note_close", fan::vec2(close, close))) {
              note_closed = true;
            }
            std::uint32_t x_color = faded(gui::is_item_hovered() ? 0xffffffffu : 0xa0ffffffu);
            f32_t inset = close * 0.28f;
            list->add_line(x_at + fan::vec2(inset, inset), x_at + fan::vec2(close - inset, close - inset), x_color, 1.5f);
            list->add_line(x_at + fan::vec2(close - inset, inset), x_at + fan::vec2(inset, close - inset), x_color, 1.5f);
          }
        }

        if (rt->network_frame.get_image() == engine.default_texture) {
          gui_ptr->render_stream_empty_hint(stream_area);
        }
        else {
          // the place setup_network_frame gave it (pixel for pixel near its own size, on whole pixels)
          fan::vec2 half = gui_ptr->network_frame_helper.shown_half;
          fan::vec2 center = gui::get_window_pos() + gui_ptr->network_frame_helper.shown_position;
          gui_ptr->picture_min = center - half;
          gui_ptr->picture_max = center + half;
          gui_ptr->picture_shown = true;
          // frames stopped coming for a moment: the picture stays, a note at its top says it is waiting
          if (gui_ptr->picture_stalled) {
            const char* note = fan::tr("Connection is slow, waiting for the stream...");
            fan::vec2 text = gui::calc_text_size(note);
            fan::vec2 at(std::max(center.x - half.x, gui::get_window_pos().x) + 0.f, std::max(center.y - half.y, gui::get_window_pos().y) + 12.f);
            at.x = center.x - text.x * 0.5f;
            auto* list = gui::get_window_draw_list();
            list->add_rect_filled(at - fan::vec2(12.f, 6.f), at + text + fan::vec2(12.f, 6.f), 0xc0000000u, (text.y + 12.f) * 0.5f);
            list->add_text(at, 0xffd0d0d0u, note);
          }
        }
#if ecps_debug_prints >= 3
        static int debug_counter = 0;
        if (++debug_counter % 300 == 1) {
          fan::vec2 fitted_size = gui::fit_size(stream_area, rt->screen_decoder.decoded_size);
          f32_t frame_aspect = 16.0f / 9.0f;
          if (rt->screen_decoder.decoded_size.x > 0 && rt->screen_decoder.decoded_size.y > 0) {
            frame_aspect = static_cast<f32_t>(rt->screen_decoder.decoded_size.x) / static_cast<f32_t>(rt->screen_decoder.decoded_size.y);
          }
          fan::printf("VIEWER: stream_area={}x{}, decoded={}x{}, aspect={:.3f}, display_size={}x{}",
            stream_area.x, stream_area.y,
            rt->screen_decoder.decoded_size.x, rt->screen_decoder.decoded_size.y,
            frame_aspect, fitted_size.x * 2, fitted_size.y * 2);
        }
#endif
      }

      gui_ptr->render_stream_toolbar();
      gui::end_child();
    
}

void render_thread_t::ecps_gui_t::channel_list_window_t::render_stream_view_content() {
  auto* gui_ptr = &*OFFSETLESS(this, ecps_gui_t, window_handler);
  auto& engine = gui_ptr->owner->engine;

      gui::spacing();
      gui::spacing();

      fan::vec2 avail_size = gui::get_content_region_avail();

      // the toolbar floats over the picture now, the stream gets the whole height
      f32_t content_height = avail_size.y - gui::get_style().ItemSpacing.y;

      if (avail_size.x > 0 && content_height > 0) {
        if (gui_ptr->any_side_panel_open() || gui_ptr->side_sliding()) {
          process_stream_settings();
        }
        else {
          std::fill(std::begin(gui_ptr->side_slide), std::end(gui_ptr->side_slide), 0.f); // the next one opened slides in
          process_no_stream_settings();
        }
      }

      gui::spacing();
    
}

// ---- gui.h

void render_thread_t::ecps_gui_t::backend_queue(const std::function<fan::event::task_t()>& func) {
    std::lock_guard<std::mutex> lock(task_queue_mutex);
    task_queue.emplace_back(func);
  }

uint32_t render_thread_t::ecps_gui_t::string_to_number(const std::string& str) {
    uint32_t v = 0;
    auto [end, error] = std::from_chars(str.data(), str.data() + str.size(), v);
    if (error == std::errc::invalid_argument || error == std::errc::result_out_of_range || end != str.data() + str.size()) {
      fan::print(error == std::errc::result_out_of_range ? "The input was too large for unsigned long" : "The input couldn't be converted to a number");
      return (uint32_t)-1;
    }
    return v;
  }

void render_thread_t::ecps_gui_t::render_update_toast() {
    if (updater.state.load() != updater_t::state_e::ready || updater.held.load()) {
      return;
    }
    int seconds = updater.seconds_to_restart();
    // Linux: once due, the restart waits for the window to be in front (updater_t::waits_for_focus)
    bool waits = seconds == 0 && updater.waits_for_focus();
    // above the panels and the stream, it ended up behind them and the restart came unannounced
    if (!gui::begin_corner_card("##update_toast", icon_e::download, fan::trf("Update {}", updater.latest()),
      waits ? std::string(fan::tr("when you come back to this window")) : fan::trf("in {} s", seconds),
      waits ? -1.f : updater.restart_time_left(), {fan::tr("Now##update_toast"), fan::tr("Later##update_toast")})) {
      return;
    }
    if (gui::primary_button(fan::tr("Now##update_toast"))) {
      updater.restart();
    }
    gui::same_line();
    if (gui::button(fan::tr("Later##update_toast"))) {
      updater.held.store(true);
      fan::print("update: ready, later from About");
    }
    gui::end_corner_card();
  }

void render_thread_t::ecps_gui_t::render_shortcuts() {
    bool open = gui::is_popup_open("##ecps_shortcuts");
    if (!show_shortcuts && !open) {
      return;
    }
    if (!open) {
      gui::open_dialog("##ecps_shortcuts");
    }
    if (!gui::begin_dialog("##ecps_shortcuts", icon_e::gear, fan::tr("Shortcuts"), fan::tr("Change them in Settings > Keybinds"))) {
      show_shortcuts = false;
      return;
    }
    auto& actions = owner->engine.get_input_action();
    std::vector<std::pair<std::string, std::string>> rows;
    for (const auto& [name, data] : actions.input_actions) {
      for (const auto& chord : data.keybinds) {
        if (!chord.empty() && !chord[0].empty()) {
          rows.emplace_back(fan::tr(std::string(std::string_view(name))), actions.combo_to_string(chord[0]));
          break;
        }
      }
    }
    std::sort(rows.begin(), rows.end());
    // a line for each, what it does at the left and its keys at the right. Longer than the window: it scrolls
    f32_t row_height = std::round(gui::get_font_size() * 2.2f);
    f32_t height = std::min((f32_t)rows.size() * row_height, gui::get_io().DisplaySize.y * 0.55f);
    gui::push_style_var(gui::style_var_item_spacing, fan::vec2(0.f, 0.f));
    if (gui::begin_child("##shortcut_rows", fan::vec2(0.f, height), false)) {
      f32_t width = gui::get_content_region_avail().x;
      for (const auto& [name, keys] : rows) {
        fan::vec2 at = gui::get_cursor_screen_pos();
        auto* list = gui::get_window_draw_list();
        list->add_text(at + fan::vec2(0.f, std::round((row_height - gui::get_text_line_height()) * 0.5f)), gui::get_color_u32(gui::col_text), name.c_str());
        gui::set_cursor_screen_pos(at + fan::vec2(width - gui::key_caps_width(keys), std::round((row_height - gui::get_font_size() * 1.5f) * 0.5f)));
        gui::key_caps(keys);
        list->add_line(at + fan::vec2(0.f, row_height - 1.f), at + fan::vec2(width, row_height - 1.f), gui::tone::line, 1.f);
        gui::set_cursor_screen_pos(at + fan::vec2(0.f, row_height));
      }
      gui::dummy(fan::vec2(0.f, 0.f));
    }
    gui::end_child();
    gui::pop_style_var();
    if (gui::dialog_buttons(fan::tr("Close"), nullptr) != gui::dialog_answer_e::none) {
      show_shortcuts = false;
    }
    if (!show_shortcuts) {
      gui::close_current_popup();
    }
    gui::end_dialog();
  }

void render_thread_t::ecps_gui_t::set_fullscreen_stream(bool on) {
    if (on == is_fullscreen_stream) {
      return;
    }
    is_fullscreen_stream = on;
    // full screen is all stream: black behind the picture and its bars. The normal view keeps the backdrop and
    // draws black only inside the stream area
    backdrop_black = on;
    apply_backdrop_color();
    if (on) {
      fullscreen_toolbar_alpha = 1.f;
      fullscreen_toolbar_visible_until = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
      // a panel tucked away at its side stays tucked away in full screen, it only shows its tab
      int shown = side_shown(-1);
      fullscreen_panel_hidden = shown >= 0 && side_hidden[side_of[shown]];
      owner->engine.window.set_borderless();
    }
    else {
      owner->engine.window.set_windowed();
    }
  }

void render_thread_t::ecps_gui_t::set_mini_player(bool on) {
    if (on && !fan::window_t::moves_itself) {
      return;
    }
    if (on == is_mini_player) {
      return;
    }
    if (on && is_fullscreen_stream) {
      set_fullscreen_stream(false);
    }
    if (on) {
      release_host_input(); // nothing is forwarded from there
    }
    is_mini_player = on;
    backdrop_black = on;
    apply_backdrop_color();
    owner->engine.window.set_compact(on, mini_player_size);
  }

void render_thread_t::ecps_gui_t::update_panel_keys() {
    auto& actions = owner->engine.get_input_action();
    if (!panel_keys_added) {
      panel_keys_added = true;
      // the engine's game keys (movement, attacks, debug) mean nothing here: out of the keybinds menu, and Ctrl+4 or
      // Ctrl+Shift+R no longer fire
      owner->engine.input.remove_game_actions();
      // a saved binding, even an emptied one, wins over the default
      if (!actions.exists(action_toggle_chat)) {
        actions.add_keycombo({fan::key_left_control, fan::key_left_shift, fan::key_c}, action_toggle_chat);
      }
      if (!actions.exists(action_toggle_settings)) {
        actions.add_keycombo({fan::key_left_control, fan::key_left_shift, fan::key_s}, action_toggle_settings);
        actions.add_keycombo({fan::key_left_control, fan::key_comma}, action_toggle_settings);
      }
      if (!actions.exists(action_toggle_channels)) {
        actions.add_keycombo({fan::key_left_control, fan::key_left_shift, fan::key_l}, action_toggle_channels);
      }
      if (!actions.exists(action_toggle_fullscreen)) {
        actions.add_keycombo({fan::key_f11}, action_toggle_fullscreen);
      }
      if (!actions.exists(action_audio_mixer)) {
        actions.add_keycombo({fan::key_left_control, fan::key_left_shift, fan::key_a}, action_audio_mixer);
      }
      if (!actions.exists(action_shortcuts)) {
        actions.add_keycombo({fan::key_f1}, action_shortcuts);
      }
      if (!actions.exists(action_mini_player)) {
        actions.add_keycombo({fan::key_left_control, fan::key_left_shift, fan::key_p}, action_mini_player);
      }
    }
    if (auto* settings = fan_settings_menu(); settings && settings->keybind_menu.is_capturing()) {
      return;
    }
    // start opens the settings otherwise
    if (gamepad_forward.on && owner->engine.window.is_key_clicked(fan::gamepad_start)) {
      owner->engine.use_settings_key();
    }
    // every key is the game's, Esc too
    if (input_forward.game) {
      if (owner->engine.window.is_key_clicked(fan::key_escape)) {
        owner->engine.use_settings_key();
      }
      return;
    }
    // Ctrl+Shift combos type nothing, they work while typing too (Ctrl+Shift+C closes the chat from its box)
    if (owner->engine.is_active(action_toggle_chat)) {
      toggle_side_panel(side_chat);
    }
    if (owner->engine.is_active(action_toggle_settings)) {
      toggle_side_panel(side_settings);
    }
    if (owner->engine.is_active(action_toggle_channels)) {
      toggle_side_panel(side_channels);
    }
    if (owner->engine.is_active(action_audio_mixer)) {
      mixer_requested = true;
    }
    if (owner->engine.is_active(action_toggle_fullscreen)) {
      set_mini_player(false);
      set_fullscreen_stream(!is_fullscreen_stream);
    }
    if (owner->engine.is_active(action_mini_player)) {
      set_mini_player(!is_mini_player);
    }
    if (is_mini_player && !gui::get_io().WantTextInput && owner->engine.window.is_key_clicked(fan::key_escape)) {
      set_mini_player(false);
      owner->engine.use_settings_key();
    }
    if (!gui::get_io().WantTextInput && owner->engine.is_active(action_shortcuts)) {
      show_shortcuts = !show_shortcuts;
    }
    // Esc leaves full screen, unless it is closing something being typed in
    // the same Esc does not also open the settings menu once the window is back
    if (is_fullscreen_stream && !gui::get_io().WantTextInput && owner->engine.window.is_key_clicked(fan::key_escape)) {
      set_fullscreen_stream(false);
      owner->engine.use_settings_key();
    }
    type_into_chat();
  }

void render_thread_t::ecps_gui_t::type_into_chat() {
    auto& io = gui::get_io();
    if (io.InputQueueCharacters.empty() || io.WantTextInput || io.KeyCtrl || io.KeyAlt || io.KeySuper ||
      is_mini_player || gui::is_any_item_active() || gui::is_any_popup_open()) {
      return;
    }
    // called before the frame takes it: the network thread changes the channel lists
    std::lock_guard<std::recursive_timed_mutex> lists(ecps_backend.lists_mutex);
    // without a chat there is no box to type in
    if (ecps_backend.channel_info.empty() || !ecps_backend.chat_known(selected_channel_id)) {
      return;
    }
    // the keys are the host's while its computer is steered
    if (can_control_host() && !pen_in_use()) {
      return;
    }
    // a letter that is a key for something else, like push to talk
    auto& actions = owner->engine.get_input_action();
    for (const char* action : {action_push_to_talk, action_toggle_mute, action_toggle_deafen, action_toggle_chat, action_audio_mixer,
      action_toggle_settings, action_toggle_channels, action_toggle_fullscreen, action_shortcuts, action_mini_player}) {
      if (actions.exists(action) && actions.is_down(action)) {
        return;
      }
    }
    std::string typed;
    bool letter = !chat_input.empty() && chat_focus_input; // the box is on its way: what follows the first letter too
    for (auto c : io.InputQueueCharacters) {
      std::uint32_t code = (std::uint32_t)c;
      letter |= (code >= 'a' && code <= 'z') || (code >= 'A' && code <= 'Z') || (code >= 0xc0 && code != 0xd7 && code != 0xf7);
      if (!letter || code < 0x20) {
        continue;
      }
      if (code < 0x80) {
        typed += (char)code;
      }
      else if (code < 0x800) {
        typed += (char)(0xc0 | (code >> 6));
        typed += (char)(0x80 | (code & 0x3f));
      }
      else if (code < 0x10000) {
        typed += (char)(0xe0 | (code >> 12));
        typed += (char)(0x80 | ((code >> 6) & 0x3f));
        typed += (char)(0x80 | (code & 0x3f));
      }
    }
    if (typed.empty()) {
      return;
    }
    io.InputQueueCharacters.resize(0);
    chat_input += typed;
    if (chat_showing()) {
      chat_focus_input = true;
    }
    else {
      open_side_panel(side_chat);
    }
  }

void render_thread_t::ecps_gui_t::render() {
#if defined(_WIN32)
    updater.refocus_after_update((std::uintptr_t)owner->engine.window.get_win32_handle());
    // back on the monitor it was on when that monitor turns on again (window_monitor.h)
    static window_monitor_keeper_t monitor_keeper;
    monitor_keeper.tick((HWND)owner->engine.window.get_win32_handle());
#else
    updater.refocus_after_update(0);
#endif
    // global, not tied to the channel panel being open or to the full-screen stream view
    update_voice_keys();
    update_panel_keys();
    update_stop_key();
    // the update check, the build and the restart into it: every frame, not only while the top bar is drawn. The
    // full-screen stream view and the auto-hidden bar skipped them, so an update never came while watching
    updater.tick();
    updater.tick_restart();
    update_automatically();
    apply_video_choice_once();
    audio_share.leveling.store(stream_settings.audio_level, std::memory_order_relaxed);
    audio_share.bitrate.store(stream_settings.share_bitrate, std::memory_order_relaxed);
    if (!updater.only_shares) {
      audio_share.update(stream_settings.share_audio, stream_settings.play_audio && !joins_beside, stream_settings.audio_volume, get_capture_options(),
        early_share && takes_over(), early_play && stream_settings.play_audio && takes_over());
      voice_chat.update(get_voice_settings(), early_voice && takes_over() && voice_was_on());
    }
    if (auto* rt = get_render_thread()) {
      rt->screen_encoder.set_camera(stream_settings.share_camera, stream_settings.camera_device);
    }
    // what is drawn from here on doesn't change under it
    std::lock_guard<std::recursive_timed_mutex> lists(ecps_backend.lists_mutex);
    push_theme();
    render_shortcuts();
    render_update_toast();
    pop_theme();
    // sharing shows in the window's title too, so it's seen from the taskbar
    if (bool live = ecps_backend.is_streaming_to_any_channel(); live != title_live) {
      title_live = live;
      owner->engine.set_window_name(std::string(live ? "\xE2\x97\x8F" " LIVE - " : "") + "ECPS - Every Communication Program Sucks");
    }
    if (is_mini_player) {
      render_mini_player();
      return;
    }
    if (is_fullscreen_stream) {
      render_fullscreen_stream();
      // the top bar comes down when the mouse goes to the top edge
      push_theme();
      auto* viewport = gui::get_main_viewport();
      top_bar.render_autohide_bar(fan::vec2(viewport->pos.x, viewport->pos.y), fan::vec2(viewport->size.x, viewport->size.y), true);
      pop_theme();
      render_chat_viewer();
      update_input_control();
      return;
    }

    // these popups are drawn outside the panels' theme scope: without it they came out in the plain grey default
    push_theme();
    drop_down_server.render();
    render_file_offers();
    render_file_drop();
    render_username_popup();
    render_profile_window();
    pop_theme();

    gui::set_next_window_pos(0);
    gui::set_next_window_size(gui::get_io().DisplaySize);
    gui::begin("A", 0, gui::window_flags_no_docking |
      gui::window_flags_no_saved_settings |
      gui::window_flags_no_focus_on_appearing |
      gui::window_flags_no_move |
      gui::window_flags_no_collapse |
      gui::window_flags_no_background |
      gui::window_flags_no_resize |
      gui::window_flags_no_title_bar |
      gui::window_flags_no_bring_to_front_on_focus |
      gui::window_flags_no_inputs |
      gui::window_flags_no_scrollbar |
      gui::window_flags_no_scroll_with_mouse);
    render_backdrop();
    picture_shown = false; // the stream view sets it again when it draws the picture
    stream_area_shown = false;
    stream_hole2_shown = false;

    if (window_handler.p_open) {
      window_handler.render();
    }


    gui::end();
    render_chat_viewer();

    update_input_control();
  }

void render_thread_t::ecps_gui_t::apply_animation_speed() {
    constexpr f32_t times[] = {0.f, 0.5f, 1.f, 2.f};
    gui::set_animation_speed(times[animations]);
  }

// ---- gui/widgets.h

auto render_thread_t::ecps_gui_t::stream_button_renderer_t::own_channel() -> ecps_backend_t::Protocol_ChannelID_t {
      for (const auto& channel : ecps_backend.channel_info) {
        if (ecps_backend.is_hosting_channel(channel.channel_id)) {
          return channel.channel_id;
        }
      }
      return ecps_backend_t::Protocol_ChannelID_t{ (uint16_t)-1 };
    }

auto render_thread_t::ecps_gui_t::stream_button_renderer_t::share_target() -> ecps_backend_t::Protocol_ChannelID_t {
      if (auto* rt = render_thread_ptr.load(std::memory_order_acquire)) {
        auto selected = rt->ecps_gui.selected_channel_id;
        if (selected.i != (uint16_t)-1 && ecps_backend.is_channel_joined(selected)) {
          return selected;
        }
      }
      return own_channel();
    }

void render_thread_t::ecps_gui_t::stream_button_renderer_t::set_sharing(bool on) {
      if (!on) {
        ecps_backend.share_comes_back.store(false);
        // a stop is final: nothing from before an update starts the share again
        auto* rt = render_thread_ptr.load(std::memory_order_acquire);
        if (rt) {
          rt->ecps_gui.resume_share.active = false;
        }
        if (ecps_backend.is_streaming_to_any_channel()) {
          fan::print("share: stopped");
          // a share dialog still waiting for a pick (Linux) goes away with the share
          if (rt) {
            rt->screen_encoder.cancel_capture_open();
          }
        }
        for (const auto& channel : ecps_backend.channel_info) {
          if (channel.is_streaming) {
            ecps_backend.set_channel_streaming(channel.channel_id, false);
          }
        }
        return;
      }
      auto own = share_target();
      if (own.i == (uint16_t)-1) {
        ecps_backend.share_comes_back.store(false);
        return;
      }
      ecps_backend.share.m_NetworkFlow.Bucket = 0;
      ecps_backend.share.m_NetworkFlow.TimerLastCallAt = fan::event::now();
      ecps_backend.share.m_NetworkFlow.TimerCallCount = 0;
      ecps_backend.share.CalculateNetworkFlowBucket();
      if (!ecps_backend.is_channel_streaming(own)) {
        fan::print("share: started into channel " + std::to_string(own.i));
      }
      ecps_backend.set_channel_streaming(own, true);
      ecps_backend.share_comes_back.store(false); // after it is on: in between the screen would be let go of
    }

const char* render_thread_t::ecps_gui_t::stream_button_renderer_t::share_button_text(bool compact) {
      bool sharing = ecps_backend.is_streaming_to_any_channel();
      return sharing ? (compact ? fan::tr("Stop") : fan::tr("Stop sharing")) : (compact ? fan::tr("Share") : fan::tr("Share screen"));
    }

std::uint32_t render_thread_t::ecps_gui_t::stream_button_renderer_t::share_color(bool sharing, bool hovered) {
      return sharing ? (hovered ? 0xff1212c9u : 0xff0d0d99u) : hovered ? 0xff269c12u : 0xff1a720du;
    }

bool render_thread_t::ecps_gui_t::stream_button_renderer_t::render_stream_toggle_button(ecps_backend_t::Protocol_ChannelID_t,
      fan::vec2 button_size, bool compact) {
      bool sharing = ecps_backend.is_streaming_to_any_channel();
      auto target = share_target();
      bool can_share = sharing || target.i != (uint16_t)-1;
      const char* text = share_button_text(compact);

      bool clicked = gui::pill_button("##share_toggle", sharing ? icon_e::stop : icon_e::monitor, text,
        share_color(sharing, false), share_color(sharing, true), can_share, button_size.x, button_size.y);
      if (gui::is_item_hovered(gui::hovered_flags_allow_when_disabled)) {
        if (!can_share) {
          gui::set_tooltip(fan::tr("Join a channel first"));
        }
        else if (!sharing) {
          std::string where = fan::tr("your channel");
          for (const auto& channel : ecps_backend.available_channels) {
            if (channel.channel_id.i == target.i && !ecps_backend.is_hosting_channel(target)) {
              where = channel.name;
            }
          }
          gui::set_tooltip(fan::trf("Share into {}", where));
        }
      }

      if (clicked && can_share) {
        set_sharing(!sharing);
      }
      return clicked;
    }

bool render_thread_t::ecps_gui_t::stream_button_renderer_t::render_centered_stream_button(ecps_backend_t::Protocol_ChannelID_t channel_id,
      fan::vec2 available_area,
      fan::vec2 window_content_size,
      f32_t bottom_margin) {
      fan::vec2 button_size(gui::pill_button_width(share_button_text(false)), gui::get_frame_height());

      fan::vec2 button_pos = fan::vec2(
        (available_area.x - button_size.x) / 2,
        window_content_size.y - button_size.y - bottom_margin
      );

      gui::set_cursor_pos(button_pos);
      return render_stream_toggle_button(channel_id, button_size);
    }

void render_thread_t::ecps_gui_t::network_frame_helper_t::setup_network_frame(fan::vec2 available_area, bool fullscreen) {
      auto* gui_ptr = &*OFFSETLESS(this, ecps_gui_t, network_frame_helper);
      auto rt = get_render_thread();
      if (!rt) return;

      fan::vec2 center = available_area / 2;
      fan::vec2 fitted_size = gui::fit_size(
        available_area, rt->screen_decoder.decoded_size);

      // called inside the stream's window: its top left is the stream's
      auto& io = gui::get_io();
      fan::vec2 origin = gui::get_window_pos();
      fan::vec2 mouse = fan::vec2(io.MousePos) - origin;
      bool over = gui::is_window_hovered() && mouse.x >= 0 && mouse.y >= 0 && mouse.x <= available_area.x && mouse.y <= available_area.y;
      bool ctrl = gui_ptr->owner->engine.window.is_key_down(fan::key_left_control) || gui_ptr->owner->engine.window.is_key_down(fan::key_right_control);
      // in full screen there is nothing else for the wheel to do: it zooms without Ctrl
      // (with the pen ready the wheel and the left button are the pen's)
      bool zoom_mod = ctrl || (fullscreen && !gui_ptr->pen_in_use());
      if (over && rt->network_frame.get_image() != gui_ptr->owner->engine.default_texture) {
        gui::use_ctrl_wheel();
      }
      // the wheel over your own preview makes it bigger or smaller (where it was last frame)
      bool over_own_before = over && own_max.x > own_min.x && mouse.x >= own_min.x && mouse.y >= own_min.y &&
        mouse.x <= own_max.x && mouse.y <= own_max.y;
      bool own_wheel = over_own_before || (over && own_max.x > own_min.x && std::chrono::steady_clock::now() < own_wheel_until);
      if (own_wheel && io.MouseWheel != 0.f) {
        gui_ptr->own_preview_size = std::clamp(gui_ptr->own_preview_size * std::pow(1.12f, io.MouseWheel), 0.08f, 0.6f);
        own_wheel_until = std::chrono::steady_clock::now() + std::chrono::milliseconds(700);
        gui_ptr->save_ui_config();
      }
      else if (over && zoom_mod && io.MouseWheel != 0.f) {
        f32_t old_zoom = zoom;
        zoom = std::clamp(zoom * std::pow(1.15f, io.MouseWheel), 1.f, 10.f);
        fan::vec2 at = center + offset;
        at = mouse + (at - mouse) * (zoom / old_zoom);
        offset = at - center;
      }
      if (over && !own_dragging && !own_hovered && zoom > 1.f && (gui::is_mouse_dragging(2, 2.f) || (zoom_mod && gui::is_mouse_dragging(0, 2.f)))) {
        offset += fan::vec2(io.MouseDelta);
      }
      if (over && (ctrl || fullscreen) && fan::window::is_mouse_clicked(2)) {
        zoom = 1.f;
      }
      if (zoom <= 1.f) {
        offset = 0;
      }
      // the picture keeps covering the area it can
      fan::vec2 half = fitted_size * zoom;
      fan::vec2 limit(std::max(0.f, half.x - available_area.x * 0.5f), std::max(0.f, half.y - available_area.y * 0.5f));
      offset = fan::vec2(std::clamp(offset.x, -limit.x, limit.x), std::clamp(offset.y, -limit.y, limit.y));

      // Close to its own size (an area up to 4% bigger than the stream): pixel for pixel instead,
      // on whole pixels. Stretched a few percent, or on half a pixel, every letter of a text on it went soft. 4%
      // and more left a border around it that looked like a mistake: past 1% it fills the area.
      // Not with a gap at the left and right of it: a side panel takes that (process_stream_settings), with none open
      // the picture is stretched over it
      fan::vec2 position = center + offset;
      fan::vec2 native = fan::vec2(rt->screen_decoder.decoded_size) * 0.5f;
      if (zoom <= 1.f && native.x > 0.f && native.y > 0.f) {
        f32_t scale = half.x / native.x;
        bool gap = half.x * 2.f >= available_area.x - 1.f && available_area.x - native.x * 2.f > 2.f;
        if (!gap && scale >= 0.97f && scale <= native_up_to && native.x * 2.f <= available_area.x + 1.f && native.y * 2.f <= available_area.y + 1.f) {
          half = native;
        }
      }
      fan::vec2 corner = position - half;
      position = fan::vec2(std::round(corner.x), std::round(corner.y)) + half;
      rt->network_frame.set_position(position);
      // where the picture is, for the pointer over it and remote control (render_stream_area)
      shown_position = position;
      shown_half = half;
      if (rt->network_frame.get_image() != gui_ptr->owner->engine.default_texture) {
        rt->network_frame.set_size(half);
      }
      else {
        rt->network_frame.set_size(fan::vec2(0, 0));
      }
      // your own screen small in the bottom right corner of the shown picture (of the area when zoomed past it).
      // Dragging it with the left button moves it, it stays where it is let go
      fan::vec2 own_size = fan::vec2(rt->own_decoder.decoded_size);
      // With nobody watched it sits in the corner of the empty area
      bool picture = rt->network_frame.get_image() != gui_ptr->owner->engine.default_texture;
      if (gui_ptr->own_in_corner() &&
        rt->own_frame.get_image() != gui_ptr->owner->engine.default_texture && own_size.x > 0.f && own_size.y > 0.f) {
        fan::vec2 own_half = gui::fit_size(available_area * gui_ptr->own_preview_size, own_size);
        // own_preview_at: 0 at the left/top edge of the area, 1 at the right/bottom one, so at an edge it stays there
        // when the window or the preview changes size. Not set: the bottom right corner of the shown picture
        fan::vec2 inside_max = available_area;
        if (picture) {
          inside_max = fan::vec2(std::min(position.x + half.x, available_area.x), std::min(position.y + half.y, available_area.y));
        }
        fan::vec2 at = gui_ptr->own_preview_at;
        fan::vec2 room(std::max(available_area.x - own_half.x * 2.f, 1.f), std::max(available_area.y - own_half.y * 2.f, 1.f));
        fan::vec2 own_center = inside_max - own_half - 12.f;
        if (at.x >= 0.f && at.y >= 0.f) {
          own_center = own_half + room * at;
        }
        bool over_own = over && std::abs(mouse.x - own_center.x) <= own_half.x && std::abs(mouse.y - own_center.y) <= own_half.y;
        // Ctrl+drag still pans the zoomed stream; in full screen a plain drag moves the preview too
        if (over_own && !ctrl && fan::window::is_mouse_clicked(0)) {
          own_dragging = true;
          own_grab = own_center - mouse;
        }
        if (own_dragging) {
          own_center = mouse + own_grab;
        }
        own_center = fan::vec2(
          std::clamp(own_center.x, own_half.x, std::max(own_half.x, available_area.x - own_half.x)),
          std::clamp(own_center.y, own_half.y, std::max(own_half.y, available_area.y - own_half.y)));
        if (own_dragging && !io.MouseDown[0]) {
          own_dragging = false;
          gui_ptr->own_preview_at = fan::vec2(std::clamp((own_center.x - own_half.x) / room.x, 0.f, 1.f),
            std::clamp((own_center.y - own_half.y) / room.y, 0.f, 1.f));
          gui_ptr->save_ui_config();
        }
        own_hovered = over_own || own_dragging;
        if (over_own && fan::window::is_mouse_clicked(1)) {
          gui::open_popup("##own_preview_menu");
        }
        if (gui::begin_popup("##own_preview_menu")) {
          if (gui::menu_item(fan::tr("Hide own preview"))) {
            gui_ptr->own_preview_corner = false;
            gui_ptr->save_ui_config();
          }
          if (gui::menu_item(fan::tr("Reset place and size"))) {
            gui_ptr->own_preview_at = fan::vec2(-1.f);
            gui_ptr->own_preview_size = 0.25f;
            gui_ptr->save_ui_config();
          }
          gui::text_disabled(fan::tr("Turn it back on in Stream settings"));
          gui::end_popup();
        }
        rt->own_frame.set_position(fan::vec2(std::round(own_center.x), std::round(own_center.y)));
        rt->own_frame.set_size(own_half);
        own_min = own_center - own_half;
        own_max = own_center + own_half;
      }
      else {
        own_dragging = false;
        own_hovered = false;
        rt->own_frame.set_size(fan::vec2(0, 0));
        own_min = own_max = 0;
      }
    }

// ---- gui/main_window.h

std::string render_thread_t::ecps_gui_t::channel_list_window_t::channel_live_time(std::uint64_t ns) {
      std::uint64_t s = ns / 1000000000ull;
      return s >= 3600 ? fan::format("{}:{:02}:{:02}", s / 3600, (s / 60) % 60, s % 60) : fan::format("{}:{:02}", s / 60, s % 60);
    }

void render_thread_t::ecps_gui_t::channel_list_window_t::stat_row(const std::string& label, const std::string& value, fan::color color) {
      f32_t start = gui::get_cursor_pos_x();
      f32_t right = start + gui::get_content_region_avail().x;
      gui::text(fan::color(0.55f, 0.55f, 0.6f, 1.f), label);
      f32_t label_end = start + gui::calc_text_size(label).x + 10.f;
      gui::same_line();
      gui::set_cursor_pos_x(std::max(label_end, right - gui::calc_text_size(value).x));
      gui::text(color, value);
    }