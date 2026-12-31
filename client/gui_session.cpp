// Session implementation, out of line.
#include "gui_std.h" // precompiled, first
#include "ecps_app.h"

std::string render_thread_t::ecps_gui_t::username_notice_text() const {
    if (!username_notice.empty() && std::chrono::steady_clock::now() < username_notice_until) {
      return username_notice;
    }
    return {};
  }

void render_thread_t::ecps_gui_t::update_username() {
    std::uint32_t seq = ecps_backend.username_result_seq.load();
    if (seq == username_seen_seq) {
      return;
    }
    username_seen_seq = seq;
    int result = ecps_backend.username_result.load();
    std::string name;
    {
      std::lock_guard<std::mutex> lock(ecps_backend.username_mutex);
      name = ecps_backend.username_result_name;
    }
    if (username_pending) {
      username_pending = false;
      if (result == 0) {
        username_error.clear();
        ecps_backend.desired_username = username_pending_default ? std::string() : name;
        write_to_config("username", ecps_backend.desired_username);
        username_close_popup = true;
        gui::notify(fan::trf("You are now {}", name), gui::notice_e::done);
      }
      else if (result == 1) {
        username_error = fan::tr("That name is taken, pick another one");
      }
      else if (result == 2) {
        username_error = fan::tr("Use 1 to 24 letters, digits, spaces, _ . or -");
      }
      else {
        username_error = fan::tr("Wait a second and try again");
      }
    }
    else if (result == 0 && !name.empty() && name == ecps_backend.desired_username) {
      // the saved name came free after it was asked again
      username_notice.clear();
    }
    else if (result == 1 && !ecps_backend.desired_username.empty() && ecps_backend.username_retries <= 1) {
      username_notice = fan::trf("\"{}\" is taken here, you are {}", ecps_backend.desired_username, name);
      username_notice_until = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    }
  }

void render_thread_t::ecps_gui_t::render_username_popup() {
    if (username_popup_requested) {
      username_popup_requested = false;
      username_popup_focus = true;
      username_input = ecps_backend.get_current_username();
      username_error.clear();
      gui::open_dialog("##change_name");
    }
    if (!gui::begin_dialog("##change_name", icon_e::edit, fan::tr("Change your name"),
      fan::tr("1 to 24 letters, digits, spaces, _ . or -. Nobody else can use the same name at the same time."))) {
      return;
    }
    if (std::exchange(username_popup_focus, false)) {
      gui::set_keyboard_focus_here();
    }
    gui::push_item_width(-1.f);
    gui::input_text("##username_input", &username_input);
    gui::pop_item_width();
    if (!username_error.empty()) {
      gui::text_wrapped(username_error, {.color = fan::color(1.f, 0.5f, 0.45f, 1.f)});
    }
    if (!ecps_backend.server_new.load()) {
      gui::text_wrapped(fan::tr("This server is too old for names, update it first"), {.color = fan::color(1.f, 0.7f, 0.4f, 1.f)});
    }
    bool can_ask = !username_pending && ecps_backend.server_new.load();
    auto ask_for = [&](const std::string& name) {
      username_pending = true;
      username_pending_default = name.empty();
      username_error.clear();
      backend_queue([name]() -> fan::event::task_t {
        co_await ecps_backend.send_set_username(name);
      });
    };
    gui::begin_disabled(!can_ask);
    if (gui::button(fan::tr("Use default name"))) {
      ask_for(std::string());
    }
    gui::end_disabled();
    auto answer = gui::dialog_buttons(fan::tr("Save"), fan::tr("Cancel"), can_ask && username_is_valid(username_input));
    if (answer == gui::dialog_answer_e::yes) {
      ask_for(username_input);
    }
    if (std::exchange(username_close_popup, false) || answer == gui::dialog_answer_e::no) {
      gui::close_current_popup();
    }
    gui::end_dialog();
  }

void render_thread_t::ecps_gui_t::render_new_channel_popup() {
    if (new_channel_popup_requested) {
      new_channel_popup_requested = false;
      new_channel_password.clear();
      new_channel_popup_focus = true;
      gui::open_dialog("##new_channel");
    }
    // the modal can be drawn outside the channel panel's push_theme scope; without this its body came out with the
    // default white popup background while the title bar was dark
    fan::color shown_bg = theme_background_display();
    gui::push_style_color(gui::col_popup_bg, fan::color(
      std::pow(shown_bg.r, 2.2f) * 2.f, std::pow(shown_bg.g, 2.2f) * 2.f, std::pow(shown_bg.b, 2.2f) * 2.f, 0.98f));
    gui::push_style_color(gui::col_text, fan::color(0.9f, 0.9f, 0.9f, 1.f));
    gui::push_style_color(gui::col_text_disabled, fan::color(0.6f, 0.6f, 0.65f, 1.f));
    if (!gui::begin_dialog("##new_channel", icon_e::plus, fan::tr("New channel"),
      fan::tr("Empty uses your name. You can rename it later in the channel's settings"))) {
      gui::pop_style_color(3);
      return;
    }
    if (std::exchange(new_channel_popup_focus, false)) {
      gui::set_keyboard_focus_here();
    }
    gui::push_item_width(-1.f);
    gui::input_text("##new_channel_name", &channel_rename_input);
    gui::text_disabled(fan::tr("Password (optional)"));
    gui::input_text("##new_channel_password", &new_channel_password, gui::input_text_flags_password);
    gui::pop_item_width();
    auto answer = gui::dialog_buttons(fan::tr("Create"), fan::tr("Cancel"));
    if (answer == gui::dialog_answer_e::yes) {
      std::string name = channel_rename_input;
      write_to_config("channel_title", name);
      backend_queue([this, name, password = new_channel_password]() -> fan::event::task_t {
        ecps_backend.own_channel_title = ecps_backend_t::channel_title_of(name);
        auto created = co_await ecps_expected(ecps_backend.channel_create());
        if (!created) {
          fan::print("Failed to create channel: " + created.error());
          gui::notify("Could not create the channel", gui::notice_e::problem, created.error());
          co_return;
        }
        // before anyone can come in
        if (!ecps_backend_t::trim_password(password).empty()) {
          if (auto set = co_await ecps_expected(ecps_backend.send_channel_password(*created, password)); !set) {
            fan::print("Failed to set the channel password: " + set.error());
            gui::notify("Could not set the password", gui::notice_e::problem, set.error());
          }
        }
        auto joined = co_await ecps_expected(ecps_backend.channel_join(*created, true));
        if (!joined) {
          fan::print("Failed to join the new channel: " + joined.error());
          gui::notify("Could not join the channel", gui::notice_e::problem, joined.error());
          co_return;
        }
        if (auto listed = co_await ecps_expected(ecps_backend.request_channel_list()); !listed) {
          fan::print("Failed to refresh the channel list: " + listed.error());
          co_return;
        }
        if (auto sessions = co_await ecps_expected(ecps_backend.request_channel_session_list(*created)); !sessions) {
          fan::print("Failed to load the channel's users: " + sessions.error());
          co_return;
        }
        selected_channel_id = *created;
        remember_last_channel(std::string()); // the one we were in was left for it
      });
    }
    if (answer != gui::dialog_answer_e::none) {
      new_channel_password.clear();
      gui::close_current_popup();
    }
    gui::end_dialog();
    gui::pop_style_color(3);
  }

void render_thread_t::ecps_gui_t::render_password_popup() {
    render_new_channel_popup();
    save_passwords_if_changed();
    bool open_now = false;
    if (!password_popup_open) {
      std::lock_guard<std::mutex> lock(ecps_backend.password_mutex);
      if (ecps_backend.password_prompt.wanted) {
        ecps_backend.password_prompt.wanted = false;
        password_popup_channel = ecps_backend.password_prompt.channel_id;
        password_popup_name = ecps_backend.password_prompt.name;
        password_popup_wrong = ecps_backend.password_prompt.wrong;
        password_popup_too_many = ecps_backend.password_prompt.too_many;
        open_now = true;
      }
    }
    if (open_now) {
      password_popup_open = true;
      password_input.clear();
      gui::open_dialog("##channel_password");
    }
    if (!password_popup_open) {
      return;
    }
    if (!gui::begin_dialog("##channel_password", icon_e::lock, fan::trf("\"{}\" needs a password", password_popup_name),
      fan::tr("It is remembered on this computer, you are not asked again for this channel."))) {
      password_popup_open = false;
      return;
    }
    if (open_now) {
      gui::set_keyboard_focus_here();
    }
    gui::push_item_width(-1.f);
    gui::input_text("##channel_password_prompt", &password_input, password_prompt_show ? 0 : gui::input_text_flags_password);
    gui::pop_item_width();
    if (password_popup_wrong) {
      gui::text_wrapped(fan::tr("That password was not right"), {.color = fan::color(1.f, 0.5f, 0.45f, 1.f)});
    }
    else if (password_popup_too_many) {
      gui::text_wrapped(fan::tr("Too many wrong tries, wait a minute"), {.color = fan::color(1.f, 0.5f, 0.45f, 1.f)});
    }
    // the dots hide a typo, this shows what is being sent
    gui::checkbox(fan::tr("Show password"), &password_prompt_show);
    auto answer = gui::dialog_buttons(fan::tr("Join"), fan::tr("Cancel"), !password_input.empty());
    if (answer == gui::dialog_answer_e::yes) {
      backend_queue([id = password_popup_channel, password = password_input]() -> fan::event::task_t {
        auto joined = co_await ecps_expected(ecps_backend.channel_join(id, false, password));
        if (!joined) {
          fan::print("Failed to join channel: " + joined.error());
          gui::notify("Could not join the channel", gui::notice_e::problem, joined.error());
          co_return;
        }
        if (auto listed = co_await ecps_expected(ecps_backend.request_channel_list()); !listed) {
          fan::print("Failed to refresh the channel list: " + listed.error());
          co_return;
        }
        if (auto sessions = co_await ecps_expected(ecps_backend.request_channel_session_list(id)); !sessions) {
          fan::print("Failed to load the channel's users: " + sessions.error());
        }
      });
    }
    if (answer != gui::dialog_answer_e::none) {
      password_input.clear();
      password_popup_open = false;
      gui::close_current_popup();
    }
    gui::end_dialog();
  }

void render_thread_t::ecps_gui_t::render_channel_password_controls(ecps_backend_t::Protocol_ChannelID_t channel_id) {
    std::string current_name = ecps_backend.channel_name_of(channel_id);
    if (current_name.empty()) {
      current_name = ecps_backend.own_channel_title;
    }
    // the channel's name can change without this box (another session renamed it): show what it is now, except while
    // it is being typed in
    bool channel_changed = channel_manage_rename_channel.i != channel_id.i;
    bool name_changed = !current_name.empty() && current_name != channel_manage_rename_shown;
    if (!channel_manage_rename_active && (channel_changed || name_changed)) {
      channel_manage_rename_input = current_name;
      channel_manage_rename_channel = channel_id;
      channel_manage_rename_shown = current_name;
    }
    settings_section_icon(icon_e::users, fan::tr("NAME"));
    f32_t rename_width = gui::calc_text_size(fan::tr("Rename")).x + gui::get_style().FramePadding.x * 2.f;
    gui::push_item_width(std::max(gui::get_content_region_avail().x - rename_width - 8.f, 80.f));
    bool rename_enter = gui::input_text("##channel_rename", &channel_manage_rename_input, gui::input_text_flags_enter_returns_true);
    gui::pop_item_width();
    channel_manage_rename_active = gui::is_item_active();
    gui::same_line(0, 8.f);
    // nothing to rename until the words differ
    gui::begin_disabled(channel_manage_rename_input.empty() || channel_manage_rename_input == channel_manage_rename_shown);
    bool rename_clicked = gui::primary_button(fan::tr("Rename"));
    gui::end_disabled();
    if (rename_clicked || rename_enter) {
      std::string name = channel_manage_rename_input;
      write_to_config("channel_title", name);
      // the channel "Open automatically" opens was renamed: it keeps opening it under the new name
      if (auto_opens_here() && !auto_host_name.empty() && ecps_backend_t::channel_title_of(current_name) == auto_host_name) {
        auto_host_name = ecps_backend_t::channel_title_of(name);
        write_to_config("auto_host_name", auto_host_name);
      }
      // the list shows the trimmed, shortened name the backend sends; do not let the old one replace the box while
      // the rename is on its way
      std::string sent = ecps_backend_t::channel_title_of(name);
      if (sent.size() > 31) {
        sent.resize(31);
      }
      channel_manage_rename_shown = sent;
      backend_queue([channel_id, name]() -> fan::event::task_t {
        ecps_backend.channel_rename(channel_id, name);
        co_return;
      });
    }
    settings_section_icon(icon_e::lock, fan::tr("PASSWORD"));
    if (!ecps_backend.channel_passwords_supported(channel_id)) {
      gui::text_wrapped_disabled(fan::tr("This server is too old for channel passwords, update it first"));
      return;
    }
    bool has_password = false;
    for (const auto& channel : ecps_backend.available_channels) {
      if (channel.channel_id.i == channel_id.i) {
        has_password = channel.is_password_protected;
      }
    }
    gui::push_item_width(-1.f);
    gui::input_text("##channel_password_set", &channel_password_input, channel_password_show ? 0 : gui::input_text_flags_password);
    gui::pop_item_width();
    gui::checkbox(fan::tr("Show##channel_password_show"), &channel_password_show);
    // what it is now, so the host can tell the others exactly that
    if (has_password) {
      std::string current = ecps_backend.saved_password(channel_id);
      if (!current.empty()) {
        gui::same_line();
        gui::text_wrapped_disabled(fan::trf("Current: {}", channel_password_show ? current : std::string(current.size(), '*')));
      }
    }
    gui::begin_disabled(channel_password_input.empty());
    // one under the other, each as wide as the panel: side by side they didn't fit a narrow one
    f32_t button_width = gui::get_content_region_avail().x;
    if (gui::button(has_password ? fan::tr("Change password") : fan::tr("Set password"), fan::vec2(button_width, 0))) {
      backend_queue([channel_id, password = channel_password_input]() -> fan::event::task_t {
        if (auto set = co_await ecps_expected(ecps_backend.channel_set_password(channel_id, password)); !set) {
          fan::print("Failed to set the channel password: " + set.error());
          gui::notify("Could not set the password", gui::notice_e::problem, set.error());
        }
        else {
          gui::notify("Password set", gui::notice_e::done);
        }
      });
      channel_password_input.clear();
    }
    gui::end_disabled();
    if (has_password) {
      if (gui::button(fan::tr("Remove password"), fan::vec2(button_width, 0))) {
        backend_queue([channel_id]() -> fan::event::task_t {
          if (auto removed = co_await ecps_expected(ecps_backend.channel_set_password(channel_id, std::string())); !removed) {
            fan::print("Failed to remove the channel password: " + removed.error());
            gui::notify("Could not remove the password", gui::notice_e::problem, removed.error());
          }
          else {
            gui::notify("Password removed", gui::notice_e::done);
          }
        });
      }
    }
  }

void render_thread_t::ecps_gui_t::render_delete_channel_button(ecps_backend_t::Protocol_ChannelID_t channel_id) {
    bool clicked = gui::danger_button(fan::tr("Delete channel"));
    if (clicked) {
      gui::open_dialog("##delete_channel_confirm");
    }
    if (gui::begin_dialog("##delete_channel_confirm", icon_e::trash, fan::tr("Delete this channel for everyone?"),
      fan::tr("Everyone in it is sent out, and its chat is lost."), true)) {
      auto answer = gui::dialog_buttons(fan::tr("Delete"), fan::tr("Cancel"), true, true);
      if (answer == gui::dialog_answer_e::yes) {
        backend_queue([channel_id]() -> fan::event::task_t {
          if (auto deleted = co_await ecps_expected(ecps_backend.delete_channel(channel_id)); !deleted) {
            fan::print("Failed to delete the channel: " + deleted.error());
            gui::notify("Could not delete the channel", gui::notice_e::problem, deleted.error());
          }
          else {
            gui::notify("Channel deleted", gui::notice_e::done);
          }
        });
      }
      if (answer != gui::dialog_answer_e::none) {
        gui::close_current_popup();
      }
      gui::end_dialog();
    }
  }

void render_thread_t::ecps_gui_t::load_stream_link() {
    if (config.is_object() && config.contains("stream_link") && config["stream_link"].is_object()) {
      const auto& saved = config["stream_link"];
      ecps_backend_t::stream_link_t link;
      std::string hex;
      if (saved.contains("where") && saved["where"].is_string()) {
        link.where = saved["where"].get<std::string>();
      }
      if (saved.contains("key") && saved["key"].is_string()) {
        hex = saved["key"].get<std::string>();
      }
      bool valid = hex.size() == link.key.size() * 2;
      for (std::size_t i = 0; valid && i < link.key.size(); ++i) {
        auto [end, failed] = std::from_chars(hex.data() + i * 2, hex.data() + i * 2 + 2, link.key[i], 16);
        valid = failed == std::errc() && end == hex.data() + i * 2 + 2;
      }
      if (valid && !link.where.empty()) {
        std::lock_guard<std::mutex> lock(ecps_backend.link_mutex);
        ecps_backend.link = link;
      }
    }
    ecps_backend.link_changed = [this] { stream_link_dirty = true; };
  }

void render_thread_t::ecps_gui_t::render_stream_link(ecps_backend_t::Protocol_ChannelID_t channel_id, f32_t size) {
    auto now = std::chrono::steady_clock::now();
    if (link_copy_wanted) {
      if (auto text = ecps_backend.stream_link_text()) {
        if (text->empty()) {
          link_copy_wanted = false; // said below for as long as it is so
        }
        else {
          owner->engine.window.set_clipboard(*text);
          gui::notify(fan::tr("Link copied"), gui::notice_e::done);
          link_copy_wanted = false;
        }
      }
      else if (now - link_copy_since > std::chrono::seconds(5)) {
        gui::notify(fan::tr("No answer: the server needs an update for links"), gui::notice_e::problem);
        link_copy_wanted = false;
      }
    }
    bool no_page = ecps_backend.link_has_no_page;
    bool on = !no_page && ecps_backend.has_stream_link(channel_id);
    auto copy = [&] {
      link_copy_wanted = true;
      link_copy_since = now;
      if (!on) {
        ecps_backend.make_stream_link(channel_id);
        backend_queue([]() -> fan::event::task_t {
          co_await ecps_backend.send_stream_link();
        });
      }
    };
    // coloured while there is one: whoever has it can watch
    bool clicked = gui::icon_button("##stream_link", gui::icon_e::link,
      no_page ? "This server has no web page, links don't work on it" :
      on ? "Anyone with your link can watch in a browser" : "Copy a link to watch in a browser. It needs no password",
      size, on ? gui::icon_button_style_t::accent : gui::icon_button_style_t::plain);
    if (clicked && !no_page && !link_copy_wanted) {
      if (on) {
        gui::open_popup("##stream_link_menu");
      }
      else {
        copy();
      }
    }
    if (gui::begin_popup("##stream_link_menu")) {
      if (gui::menu_item(fan::tr("Copy link"))) {
        copy();
      }
      if (gui::menu_item(fan::tr("Stop link"))) {
        link_copy_wanted = false;
        backend_queue([channel_id]() -> fan::event::task_t {
          co_await ecps_backend.end_stream_link(channel_id);
        });
      }
      if (gui::is_item_hovered()) {
        gui::set_tooltip(fan::tr("The link stops working and those who came by it are sent out"));
      }
      gui::end_popup();
    }
  }

void render_thread_t::ecps_gui_t::load_author_identity() {
    std::string hex = config.is_object() && config.contains("author_key") && config["author_key"].is_string() ?
      config["author_key"].get<std::string>() : std::string();
    auto nibble = [](char c) -> int {
      return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
    };
    bool valid = hex.size() == ecps_backend.author_key.size() * 2;
    for (std::size_t i = 0; valid && i < ecps_backend.author_key.size(); ++i) {
      int high = nibble(hex[i * 2]), low = nibble(hex[i * 2 + 1]);
      valid = high >= 0 && low >= 0;
      ecps_backend.author_key[i] = (std::uint8_t)(high * 16 + low);
    }
    if (!valid) {
      // the system's random source, made once and kept in the config
      std::random_device device;
      for (auto& byte : ecps_backend.author_key) {
        byte = (std::uint8_t)device();
      }
      static constexpr char digits[] = "0123456789abcdef";
      hex.clear();
      for (auto byte : ecps_backend.author_key) {
        hex += digits[byte >> 4];
        hex += digits[byte & 15];
      }
      write_to_config("author_key", hex);
    }
    ecps_backend.has_author_key = true;
    if (config.is_object() && config.contains("own_chat") && config["own_chat"].is_array()) {
      std::lock_guard<std::mutex> lock(ecps_backend.own_chat_mutex);
      for (const auto& entry : config["own_chat"]) {
        if (entry.is_string()) {
          if (ecps_backend.own_chat_set.insert(entry.get<std::string>()).second) {
            ecps_backend.own_chat.push_back(entry.get<std::string>());
          }
        }
      }
    }
  }

void render_thread_t::ecps_gui_t::save_passwords_if_changed() {
    if (own_chat_dirty.exchange(false)) {
      fan::json list = fan::json::array();
      {
        std::lock_guard<std::mutex> lock(ecps_backend.own_chat_mutex);
        for (const auto& entry : ecps_backend.own_chat) {
          list.push_back(entry);
        }
      }
      write_to_config("own_chat", list);
    }
    if (stream_link_dirty.exchange(false)) {
      fan::json saved = fan::json::object();
      {
        std::lock_guard<std::mutex> lock(ecps_backend.link_mutex);
        if (!ecps_backend.link.where.empty()) {
          std::string hex;
          for (auto byte : ecps_backend.link.key) {
            hex += "0123456789abcdef"[byte >> 4];
            hex += "0123456789abcdef"[byte & 15];
          }
          saved["where"] = ecps_backend.link.where;
          saved["key"] = hex;
        }
      }
      write_to_config("stream_link", saved);
    }
    if (!passwords_dirty.exchange(false)) {
      return;
    }
    fan::json saved = fan::json::object();
    {
      std::lock_guard<std::mutex> lock(ecps_backend.password_mutex);
      for (const auto& [key, password] : ecps_backend.channel_passwords) {
        saved[key] = password;
      }
    }
    write_to_config("channel_passwords", saved);
  }

void render_thread_t::ecps_gui_t::set_auto_join(const std::string& host_name) {
    // one channel opens by itself, somebody's or ours: the last one chosen
    if (!host_name.empty()) {
      auto_join_server = ecps_backend.server_key();
      write_to_config("auto_join_server", auto_join_server);
    }
    one_channel::choose_join(host_name, auto_join_host, auto_host);
    write_to_config("auto_join", auto_join_host);
    write_to_config("auto_host", auto_host);
  }

void render_thread_t::ecps_gui_t::set_auto_host(const std::string& channel_name, bool on) {
    if (on) {
      auto_join_server = ecps_backend.server_key();
      write_to_config("auto_join_server", auto_join_server);
    }
    one_channel::choose_host(on, auto_join_host, auto_host);
    write_to_config("auto_host", auto_host);
    write_to_config("auto_join", auto_join_host);
    // one channel only: the one this was turned on in replaces the one before. Kept apart from the name new channels
    // get, so making or renaming another channel doesn't move it
    if (on && !channel_name.empty()) {
      auto_host_name = ecps_backend_t::channel_title_of(channel_name);
      write_to_config("auto_host_name", auto_host_name);
    }
  }

std::string render_thread_t::ecps_gui_t::auto_host_target() const {
    if (!auto_host_name.empty()) {
      return auto_host_name;
    }
    return channel_rename_input.empty() ? ecps_backend.get_current_username() :
      ecps_backend_t::channel_title_of(channel_rename_input);
  }

bool render_thread_t::ecps_gui_t::auto_host_is(const std::string& channel_name) const {
    if (!auto_host_here()) {
      return false;
    }
    return ecps_backend_t::channel_title_of(channel_name) == auto_host_target();
  }

bool render_thread_t::ecps_gui_t::own_channel_waits() const {
    // our own channel opened by itself does not take the view from the channel we are in or are going back to
    if (!resume_select.empty() || !resume_join.empty()) {
      return true;
    }
    for (const auto& channel : ecps_backend.channel_info) {
      if (!ecps_backend.is_hosting_channel(channel.channel_id)) {
        return true;
      }
    }
    return false;
  }

void render_thread_t::ecps_gui_t::remember_last_channel(const std::string& name) {
    last_channel = name;
    write_to_config("last_channel", name);
  }

void render_thread_t::ecps_gui_t::forget_other_server() {
    std::string server = ecps_backend.server_key();
    if (server == channels_server) {
      return;
    }
    if (!std::exchange(channels_server, server).empty()) {
      resume_join.clear();
      resume_select.clear();
      resume_ids.clear();
      resume_share.active = false;
      reopen_own.clear();
      left_channels.clear();
      auto_shown.clear();
      auto_host_next_try = {};
      last_channel_queued = true;
      remember_last_channel(std::string());
      selected_channel_id = (std::uint16_t)-1;
    }
  }

void render_thread_t::ecps_gui_t::update_auto_join() {
    // the new version is in our channel already and its host: "Open automatically" opened a second one for us
    if (updater.staying) {
      return;
    }
    forget_other_server();
    // one who came by a stream link is there for that stream: no other channel is joined, nor is this one kept as the last
    if (ecps_backend.came_by_link()) {
      if (auto channel = ecps_backend.take_link_channel()) {
        selected_channel_id = *channel;
      }
      return;
    }
    {
      std::lock_guard<std::mutex> lock(ecps_backend.rejoin_mutex);
      for (auto& name : ecps_backend.rejoin_after_reconnect) {
        if (!left_channels.count(name) && std::find(resume_join.begin(), resume_join.end(), name) == resume_join.end()) {
          resume_join.push_back(std::move(name));
        }
      }
      ecps_backend.rejoin_after_reconnect.clear();
      if (!ecps_backend.own_after_reconnect.empty()) {
        reopen_own = std::exchange(ecps_backend.own_after_reconnect, {});
        reopen_own_until = std::chrono::steady_clock::now() + std::chrono::minutes(2);
        auto_host_next_try = {};
      }
      std::string reshare = std::move(ecps_backend.reshare_after_reconnect);
      ecps_backend.reshare_after_reconnect.clear();
      if (!reshare.empty() && !left_channels.count(reshare)) {
        resume_share.channel = reshare;
        resume_share.own = ecps_backend.reshare_own;
        resume_share.token.clear();
        resume_share.active = true;
        resume_share.since = std::chrono::steady_clock::now();
        resume_share.next_try = resume_share.since;
        if (!resume_share.own && std::find(resume_join.begin(), resume_join.end(), reshare) == resume_join.end()) {
          resume_join.push_back(reshare);
        }
      }
      else if (!reshare.empty()) {
        ecps_backend.share_comes_back.store(false); // we left that channel
      }
    }
    // where we were when the program closed: joined again like after an update, unless an update's state says where
    if (!last_channel_queued) {
      last_channel_queued = true;
      if (resume_join.empty() && !last_channel.empty()) {
        resume_join.push_back(last_channel);
        if (resume_select.empty()) {
          resume_select = last_channel;
        }
      }
    }
    // the channel we are in now is the one to come back to
    if (ecps_backend.connected && ecps_backend.channel_list_received && !joins_beside) {
      const std::string* joined = nullptr;
      bool last_joined = false;
      for (const auto& channel : ecps_backend.available_channels) {
        if (channel.host_session_id.i == ecps_backend.session_id.i || !ecps_backend.is_channel_joined(channel.channel_id)) {
          continue;
        }
        last_joined |= channel.name == last_channel;
        if (!joined) {
          joined = &channel.name;
        }
      }
      if (joined && !last_joined) {
        remember_last_channel(*joined);
      }
    }
    if (!reopen_own.empty() && (left_channels.count(reopen_own) || std::chrono::steady_clock::now() > reopen_own_until)) {
      reopen_own.clear();
    }
    if (auto_join_here().empty() && resume_join.empty() && resume_select.empty() && !auto_host_here() && reopen_own.empty()) {
      return;
    }
    // a channel asked for its password: no joins without it meanwhile, their failures would cancel the one with it
    if (password_popup_open) {
      return;
    }
    {
      std::lock_guard<std::mutex> lock(ecps_backend.password_mutex);
      if (ecps_backend.password_prompt.wanted) {
        return;
      }
    }
    if (!ecps_backend.connected || ecps_backend.session_id.i == 0) {
      return;
    }
    auto now = std::chrono::steady_clock::now();
    // a new connection: its channel list is asked for at once, "nothing to join" is told as soon as it is here
    if (std::uint32_t connection = ecps_backend.connection_serial.load() + 1; connection != auto_join_session) {
      auto_join_session = connection;
      auto_join_tried.clear();
      next_auto_join = now;
      next_auto_join_list = now;
      // where we were may come back a moment later (its host updating too): the auto join one waits for it
      resume_wait_until = now + std::chrono::seconds(30);
    }
    if (now < next_auto_join) {
      return;
    }
    // looked at often until the first list is here, then every 2 s
    next_auto_join = now + (ecps_backend.coming_back() || (takes_over() && !resume_join.empty()) ? std::chrono::milliseconds(10) : ecps_backend.channel_list_received ? std::chrono::milliseconds(2000) : std::chrono::milliseconds(100));
    if (now >= next_auto_join_list) {
      next_auto_join_list = now + std::chrono::seconds(6);
      backend_queue([]() -> fan::event::task_t {
        (void)co_await ecps_expected(ecps_backend.request_channel_list());
      });
    }

    // Our own channel, "Open automatically": once the server's list is here, joined back when it still has it (it
    // keeps a channel its host left), made again when it doesn't. Not while an update's own resume does the same
    if ((auto_host_here() || !reopen_own.empty()) && !joins_beside && ecps_backend.channel_list_received && !(resume_share.active && resume_share.own) && now >= auto_host_next_try) {
      std::string own_name = reopen_own.empty() ? auto_host_target() : reopen_own;
      // only one channel at a time: not while in another, or going back to one the server has. Nor after one was left by hand
      bool waits = reopen_own.empty() && !left_channels.empty();
      for (const auto& channel : ecps_backend.available_channels) {
        bool goes_there = channel.name == auto_join_here() || std::find(resume_join.begin(), resume_join.end(), channel.name) != resume_join.end();
        waits |= channel.name != own_name && !left_channels.count(channel.name) && goes_there && reopen_own.empty();
      }
      bool have_own = false, in_other = false;
      for (const auto& channel : ecps_backend.channel_info) {
        in_other |= channel_name_of(channel.channel_id) != own_name;
        // being in it is enough: the server can tell a moment later that we are its host again
        have_own |= ecps_backend.is_hosting_channel(channel.channel_id) ||
          (ecps_backend.is_channel_joined(channel.channel_id) && channel_name_of(channel.channel_id) == (reopen_own.empty() ? auto_host_target() : reopen_own));
      }
      if (have_own || in_other) {
        reopen_own.clear();
      }
      if (!have_own && !in_other && !waits && !left_channels.count(own_name)) {
        auto_host_next_try = now + std::chrono::seconds(6);
        const ecps_backend_t::channel_list_info_t* kept = nullptr;
        bool listed = false;
        for (const auto& channel : ecps_backend.available_channels) {
          bool someone_hosts = channel.host_session_id.i != decltype(channel.host_session_id.i)(-1);
          listed |= channel.name == own_name;
          if (channel.name == own_name && !someone_hosts) {
            kept = &channel;
          }
        }
        if (kept) {
          backend_queue([this, id = kept->channel_id]() -> fan::event::task_t {
            // the server keeps the channel's password too: the one we saved for it, or it asks for it
            if (auto joined = co_await ecps_expected(ecps_backend.channel_join(id, true, ecps_backend.saved_password(id))); !joined) {
              co_return;
            }
            (void)co_await ecps_expected(ecps_backend.request_channel_list());
            (void)co_await ecps_expected(ecps_backend.request_channel_session_list(id));
            if (!own_channel_waits()) {
              selected_channel_id = id;
            }
          });
        }
        // still there with a host: the session we had before, until the server lets go of it. The next try finds it free
        // (somebody else's of that name: ours is opened next to it, after 10 s)
        else if (listed && now < resume_wait_until - std::chrono::seconds(20)) {
          auto_host_next_try = now + std::chrono::milliseconds(300);
        }
        else if (auto_host_here() && (reopen_own.empty() || !listed)) {
          // made again under the name it had (the new-channel name may be another channel's)
          backend_queue([this, own_name]() -> fan::event::task_t {
            ecps_backend.own_channel_title = own_name;
            auto created = co_await ecps_expected(ecps_backend.channel_create());
            if (!created) {
              fan::print("Could not open your channel: " + created.error());
              co_return;
            }
            if (auto joined = co_await ecps_expected(ecps_backend.channel_join(*created, true)); !joined) {
              co_return;
            }
            (void)co_await ecps_expected(ecps_backend.request_channel_list());
            (void)co_await ecps_expected(ecps_backend.request_channel_session_list(*created));
            if (!own_channel_waits()) {
              selected_channel_id = *created;
            }
          });
        }
      }
    }

    // only one channel is joined by itself: where we were before an update or when the program
    // closed comes first, the auto join one only when none of those is on the server. In another channel already,
    // or a join on its way, nothing more is joined
    auto own_channel = [](const ecps_backend_t::channel_list_info_t& channel) {
      return channel.host_session_id.i == ecps_backend.session_id.i;
    };
    bool busy = !reopen_own.empty(); // ours comes back first
    for (const auto& channel : ecps_backend.available_channels) {
      if (own_channel(channel)) {
        // ours again since we joined it
        if (ecps_backend.is_channel_joined(channel.channel_id)) {
          resume_join.erase(std::remove(resume_join.begin(), resume_join.end(), channel.name), resume_join.end());
          busy = true;
        }
        continue;
      }
      if (ecps_backend.is_channel_joined(channel.channel_id)) {
        resume_join.erase(std::remove(resume_join.begin(), resume_join.end(), channel.name), resume_join.end());
        busy = true;
      }
      auto tried = auto_join_tried.find(channel.name);
      busy |= tried != auto_join_tried.end() && now - tried->second < std::chrono::seconds(6);
    }
    const ecps_backend_t::channel_list_info_t* pick = nullptr;
    auto find_joinable = [&](const std::string& name) -> const ecps_backend_t::channel_list_info_t* {
      if (name.empty() || left_channels.count(name)) {
        return nullptr;
      }
      const ecps_backend_t::channel_list_info_t* found = nullptr;
      for (const auto& channel : ecps_backend.available_channels) {
        // a channel with a password is joined by itself only with a saved one: nobody asked to be asked for it
        if (channel.name == name && !own_channel(channel) &&
          (!channel.is_password_protected || !ecps_backend.saved_password(channel.channel_id).empty()) &&
          (!found || was_in(channel))) {
          found = &channel;
        }
      }
      return found;
    };
    // the channel that was open comes before the others we were in
    if (std::find(resume_join.begin(), resume_join.end(), resume_select) != resume_join.end()) {
      pick = find_joinable(resume_select);
    }
    for (const auto& name : resume_join) {
      if (pick || (pick = find_joinable(name))) {
        break;
      }
    }
    if (!pick && (resume_join.empty() || now >= resume_wait_until)) {
      pick = find_joinable(auto_join_here());
    }
    if (!busy && pick) {
      auto_join_tried[pick->name] = now;
      backend_queue([id = pick->channel_id]() -> fan::event::task_t {
        // joined by itself: if the saved password no longer works, no password box comes up for it
        ecps_backend.quiet_joins.insert((std::uint32_t)id.i);
        if (auto joined = co_await ecps_expected(ecps_backend.channel_join(id)); !joined) {
          co_return;
        }
        if (auto listed = co_await ecps_expected(ecps_backend.request_channel_list()); !listed) {
          co_return;
        }
        (void)co_await ecps_expected(ecps_backend.request_channel_session_list(id));
      });
    }

    // the channel that was open before an update, once we are in it
    if (!resume_select.empty()) {
      for (const auto& channel : ecps_backend.available_channels) {
        if (channel.name == resume_select && (ecps_backend.is_channel_joined(channel.channel_id) ||
          channel.host_session_id.i == ecps_backend.session_id.i)) {
          selected_channel_id = channel.channel_id;
          resume_select.clear();
          break;
        }
      }
    }
  }

std::string render_thread_t::ecps_gui_t::channel_name_of(ecps_backend_t::Protocol_ChannelID_t channel_id) const {
    for (const auto& channel : ecps_backend.available_channels) {
      if (channel.channel_id.i == channel_id.i) {
        return channel.name;
      }
    }
    return {};
  }

std::string render_thread_t::ecps_gui_t::collect_resume_state() {
    fan::json state = fan::json::object();
    state["saved_at"] = (std::int64_t)std::time(nullptr);
    state["tab"] = window_handler.current_tab;
    fan::json joined = fan::json::array();
    for (const auto& channel : ecps_backend.channel_info) {
      if (ecps_backend.is_hosting_channel(channel.channel_id)) {
        continue;
      }
      std::string name = channel_name_of(channel.channel_id);
      if (!name.empty()) {
        joined.push_back(name);
      }
    }
    state["joined"] = joined;
    fan::json hosted = fan::json::array();
    for (const auto& channel : ecps_backend.channel_info) {
      if (std::string name = channel_name_of(channel.channel_id); !name.empty() && ecps_backend.is_hosting_channel(channel.channel_id)) {
        hosted.push_back(name);
      }
    }
    state["hosted"] = hosted;
    // of two with one name, the one that is open or shared into
    fan::json ids = fan::json::object();
    for (const auto& channel : ecps_backend.channel_info) {
      std::string name = channel_name_of(channel.channel_id);
      if (!name.empty() && (!ids.contains(name) || channel.is_streaming || channel.channel_id.i == selected_channel_id.i)) {
        ids[name] = (std::uint32_t)channel.channel_id.i;
      }
    }
    state["ids"] = ids;
    state["selected"] = channel_name_of(selected_channel_id);
    state["watching"] = ecps_backend.is_viewing_any_channel();
    state["watched"] = watch_active ? watch_name : std::string();
    state["session"] = (std::uint32_t)ecps_backend.session_id.i;
    fan::json midi = fan::json::object();
    midi["send_host"] = send_midi;
    midi["send_viewers"] = send_midi_viewers;
    midi["allow"] = allow_midi;
    midi["play"] = play_host_midi;
    midi["piano"] = show_midi_piano;
    midi["volume"] = midi_volume;
    state["midi"] = midi;
    state["show_own_stream"] = show_own_stream;
    state["own_preview_corner"] = own_preview_corner;
    state["own_preview_size"] = own_preview_size;
    state["own_preview_at"] = std::vector<double> { (double)own_preview_at.x, (double)own_preview_at.y };
#if defined(_WIN32)
    // what was picked to share (a window or a monitor), also when not sharing right now
    if (auto* rt = render_thread_ptr.load(std::memory_order_acquire)) {
      fan::json capture = fan::json::object();
      capture["window"] = (std::uint64_t)rt->screen_encoder.mdscr.target_window.load();
      capture["monitor"] = (std::uint64_t)rt->screen_encoder.mdscr.target_monitor.load();
      capture["title"] = capture_window_title;
      state["capture"] = capture;
    }
#endif
    // sharing goes on after the update: into the same channel, from the camera or from the same screen or window
    // (on Linux the portal's token skips its dialog). Only this file carries it, a normal start never shares by itself
    for (const auto& channel : ecps_backend.channel_info) {
      if (!channel.is_streaming) {
        continue;
      }
      fan::json share = fan::json::object();
      share["channel"] = channel_name_of(channel.channel_id);
      share["own"] = ecps_backend.is_hosting_channel(channel.channel_id);
      share["camera"] = stream_settings.share_camera;
      if (auto* rt = render_thread_ptr.load(std::memory_order_acquire)) {
        share["token"] = rt->screen_encoder.restore_token();
      }
      state["share"] = share;
      break;
    }
    return state.dump();
  }

void render_thread_t::ecps_gui_t::load_resume_state() {
    if (!fan::io::file::exists(updater_t::state_file)) {
      return;
    }
    std::string data;
    fan::io::file::read(std::string(updater_t::state_file), &data);
    std::error_code ec;
    std::filesystem::remove(updater_t::state_file, ec);
    auto state_result = ecps_parse_json(data);
    if (!state_result) {
      return;
    }
    fan::json state = std::move(*state_result);
      // a leftover from long ago is not what the user just did
      std::int64_t age = (std::int64_t)std::time(nullptr) - state.value("saved_at", (std::int64_t)0);
      if (age < 0 || age > 600) {
        return;
      }
      // back after an update: no sound for our own joining and sharing
      notify_sounds.quiet_people(std::chrono::seconds(6));
      int tab = state.value("tab", 0);
      if (tab >= 0 && tab <= 2) {
        window_handler.main_tab = tab;
      }
      if (state.contains("joined") && state["joined"].is_array()) {
        for (const auto& name : state["joined"]) {
          if (name.is_string()) {
            resume_join.push_back(name.get<std::string>());
          }
        }
      }
      // our own channel is joined like the others while the old version is still in it
      if (joins_beside && state.contains("hosted") && state["hosted"].is_array()) {
        bool give = true;
        give = update_swap().old_gives_host();
        for (const auto& name : state["hosted"]) {
          if (!give) {
            resume_picture = false; // joined once the old version is gone, the window doesn't wait for it
          }
          else if (name.is_string()) {
            resume_join.push_back(name.get<std::string>());
          }
        }
      }
      if (state.contains("ids") && state["ids"].is_object()) {
        fan::json ids = state["ids"];
        for (auto it = ids.begin(); it != ids.end(); ++it) {
          if (it.value().is_number()) {
            resume_ids[it.key()] = it.value().get<std::uint32_t>();
          }
        }
      }
      resume_select = state.value("selected", std::string());
      resume_watching = state.value("watching", false);
      watch_return = state.value("watched", std::string());
      if (watch_return.empty()) {
        resume_picture = false; // in the channel, but nobody shared: no picture will come
      }
      watch_return_at = std::chrono::steady_clock::now();
      old_version_session = joins_beside ? state.value("session", (std::uint32_t)0) : 0;
      if (state.contains("midi") && state["midi"].is_object()) {
        fan::json midi = state["midi"];
        send_midi = midi.value("send_host", send_midi);
        send_midi_viewers = midi.value("send_viewers", send_midi_viewers);
        allow_midi = midi.value("allow", allow_midi);
        play_host_midi = midi.value("play", play_host_midi);
        show_midi_piano = midi.value("piano", show_midi_piano);
        midi_volume = midi.value("volume", midi_volume);
      }
      show_own_stream = state.value("show_own_stream", show_own_stream);
      own_preview_corner = state.value("own_preview_corner", own_preview_corner);
      own_preview_size = std::clamp(state.value("own_preview_size", own_preview_size), 0.08f, 0.6f);
      if (state.contains("own_preview_at") && state["own_preview_at"].is_array() && state["own_preview_at"].size() == 2 &&
        state["own_preview_at"][0].is_number() && state["own_preview_at"][1].is_number()) {
        own_preview_at = fan::vec2(state["own_preview_at"][0].get<f32_t>(), state["own_preview_at"][1].get<f32_t>());
      }
      if (state.contains("capture") && state["capture"].is_object()) {
        fan::json capture = state["capture"];
        resume_capture.window = (std::uintptr_t)capture.value("window", (std::uint64_t)0);
        resume_capture.monitor = (std::uintptr_t)capture.value("monitor", (std::uint64_t)0);
        resume_capture.title = capture.value("title", std::string());
        resume_capture.pending = resume_capture.window != 0 || resume_capture.monitor != 0;
      }
      if (state.contains("share") && state["share"].is_object()) {
        fan::json share = state["share"];
        resume_share.channel = share.value("channel", std::string());
        resume_share.own = share.value("own", false);
        resume_share.token = share.value("token", std::string());
        stream_settings.share_camera = share.value("camera", stream_settings.share_camera);
        resume_share.active = !resume_share.channel.empty();
        resume_share.since = std::chrono::steady_clock::now();
        // a channel of somebody else's is joined again like the others
        if (resume_share.active && !resume_share.own &&
          std::find(resume_join.begin(), resume_join.end(), resume_share.channel) == resume_join.end()) {
          resume_join.push_back(resume_share.channel);
        }
      }
      if (resume_join.size() > 1) {
        one_channel::keep_one(resume_join, resume_share.active ? resume_share.channel : std::string(), resume_select);
        resume_select = resume_join.front();
      }
  }

bool render_thread_t::ecps_gui_t::takes_over() {
    return update_swap().active();
  }

void render_thread_t::ecps_gui_t::take_over() {
    took_over_at = std::chrono::steady_clock::now();
    joins_beside = update_swap().old_stays();
    ecps_backend.name_waits.store(joins_beside);
    load_resume_state();
    // the old version goes on meanwhile, so what this holds up isn't seen
    early_share = joins_beside && resume_share.active;
    early_play = joins_beside && resume_watching;
    early_voice = joins_beside;
    // muted as it was, before the window shows: the voice chat itself comes back on after that
    if (joins_beside && config.contains("voice_servers") && config["voice_servers"].is_object() && config["voice_servers"].contains(server_voice_key())) {
      const fan::json& saved = config["voice_servers"][server_voice_key()];
      if (saved.is_object() && saved.value("on", false)) {
        voice_chat.muted.store(saved.value("muted", false));
        voice_chat.deafened.store(saved.value("deafened", false));
      }
    }
    ecps_backend.view_not_chosen.store(joins_beside && resume_watching);
    if (connect_first) {
      connect_first();
    }
  }

bool render_thread_t::ecps_gui_t::took_over(bool picture_came) {
    // a server that is away, a channel that is gone: the window shows without them
    // (the old version works on meanwhile when it stays: there is time)
    if (!connect_first || std::chrono::steady_clock::now() - took_over_at > std::chrono::seconds(joins_beside ? 6 : 2)) {
      return true;
    }
    bool ready = ecps_backend.connected && ecps_backend.session_id.i != 0 && ecps_backend.channel_list_received &&
      resume_join.empty() && (joins_beside || !resume_share.active) && (picture_came || !resume_watching || !resume_picture);
    if (!ready || !joins_beside) {
      return ready;
    }
    if (!own_decoder_ready()) {
      return false;
    }
    // the old version is on the screen meanwhile. A server without a chat never sends one: not longer than this
    auto now = std::chrono::steady_clock::now();
    if (texts_waited_since == std::chrono::steady_clock::time_point{}) {
      texts_waited_since = now;
    }
    std::string missing = texts_missing();
    auto waited = now - texts_waited_since;
    if (!missing.empty() && waited < std::chrono::milliseconds(1000)) {
      return false;
    }
    fan::print("update: names and chat " + (missing.empty() ? std::string("there") : "not there (" + missing + ")") + ", waited " +
      std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(waited).count()) + " ms for them");
    return true;
  }

// your own preview has decoded a picture, and the watched stream runs again after waiting for that
bool render_thread_t::ecps_gui_t::own_decoder_ready() {
    if (!own_decoder_warms()) {
      return true;
    }
    auto now = std::chrono::steady_clock::now();
    if (own_waited_since == std::chrono::steady_clock::time_point{}) {
      own_waited_since = now;
    }
    if (own_decoder_ran.load() && own_ready_at == std::chrono::steady_clock::time_point{}) {
      own_ready_at = now;
    }
    bool ran = own_ready_at != std::chrono::steady_clock::time_point{};
    // a still screen sends no new pictures: not longer than half a second for one
    bool watched = !resume_watching || !resume_picture || (!ecps_backend.view_need_keyframe.load() &&
      (picture_at > own_ready_at || now - own_ready_at > std::chrono::milliseconds(500)));
    auto waited = now - own_waited_since;
    if (!(ran && watched) && waited < std::chrono::milliseconds(3000)) {
      return false;
    }
    if (texts_waited_since == std::chrono::steady_clock::time_point{}) {
      fan::print(std::string("update: own preview's decoder ") + (ran ? "runs" : "gave no picture yet") + ", the watched stream " +
        (ran && watched ? "goes on" : "was not waited for any longer") + ", waited " +
        std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(waited).count()) + " ms for them");
    }
    return true;
  }

std::string render_thread_t::ecps_gui_t::texts_missing() {
    std::string missing;
    for (const auto& channel : ecps_backend.channel_info) {
      if (!channel.join_confirmed) {
        continue;
      }
      auto list = ecps_backend.channel_sessions.find(channel.channel_id.i);
      if (list == ecps_backend.channel_sessions.end() || std::none_of(list->second.begin(), list->second.end(),
        [](const auto& s) { return s.session_id.i == ecps_backend.session_id.i && !s.username.empty(); })) {
        missing += "names ";
      }
      if (!ecps_backend.chat_known(channel.channel_id)) {
        missing += "chat ";
      }
    }
    return missing;
  }

void render_thread_t::ecps_gui_t::old_version_left() {
    old_version_session = 0;
    ecps_backend.view_not_chosen.store(false);
    if (ecps_backend.name_waits.exchange(false) && !ecps_backend.desired_username.empty()) {
      backend_queue([]() -> fan::event::task_t {
        co_await ecps_backend.send_set_username(ecps_backend.desired_username);
      });
    }
  }

void render_thread_t::ecps_gui_t::update_resume_capture() {
    if (!resume_capture.pending) {
      return;
    }
    auto* rt = render_thread_ptr.load(std::memory_order_acquire);
    if (!rt) {
      return;
    }
    resume_capture.pending = false;
#if defined(_WIN32)
    auto& capture = rt->screen_encoder.mdscr;
    // only if it is still there: a closed window or an unplugged monitor leaves the main display
    if (resume_capture.monitor) {
      refresh_capture_monitors();
      bool found = std::any_of(capture_monitors.begin(), capture_monitors.end(),
        [&](const auto& monitor) { return monitor.handle == resume_capture.monitor; });
      if (found) {
        capture.target_monitor = resume_capture.monitor;
      }
    }
    std::uintptr_t window = find_resume_window(resume_capture.window, resume_capture.title);
    if (window) {
      capture_window_title = resume_capture.title;
      capture.target_window = window;
    }
    else if (resume_capture.window) {
      fan::print("share source after the update: the window '" + resume_capture.title + "' is gone");
    }
    fan::print("share source after the update: " + std::string(capture.target_window.load() ? "window " + capture_window_title
      : capture.target_monitor.load() ? "a monitor" : "the main display"));
    // the camera can't be opened twice, the old version has it
    if (joins_beside && resume_share.active && !stream_settings.share_camera) {
      ecps_backend.share_warms_until.store(fan::event::now() + 10'000'000'000ull);
    }
#endif
  }

bool render_thread_t::ecps_gui_t::wait_for_comeback() {
    // longer than this is no update of the server any more: the window has to answer again
    constexpr std::uint64_t longest_ns = 700'000'000;
    std::uint32_t serial = ecps_backend.connection_serial.load();
    if (comeback_done == serial) {
      return false;
    }
    std::uint64_t since = ecps_backend.since_lost_ns();
    if (since < longest_ns) {
      update_watch();
      update_auto_join();
      update_resume_share();
      bool back = ecps_backend.connected && ecps_backend.session_id.i != 0 && ecps_backend.channel_list_received && !resume_share.active;
      if (back && ecps_backend.lost_in_channel.load()) {
        back = ecps_backend.is_channel_joined(selected_channel_id) &&
          ecps_backend.channel_sessions.contains(selected_channel_id.i);
      }
      if (!back) {
        return true;
      }
      fan::print("back where we were " + std::to_string(since / 1'000'000) + " ms after the connection was lost");
    }
    comeback_done = serial;
    return false;
  }

void render_thread_t::ecps_gui_t::update_resume_share() {
    update_resume_capture();
    if (!resume_share.active || joins_beside) {
      return;
    }
    auto now = std::chrono::steady_clock::now();
    if (now - resume_share.since > std::chrono::seconds(60)) {
      fan::print("could not share again: the channel did not come back");
      gui::notify(fan::tr("Sharing did not start again: the channel is gone"), gui::notice_e::problem);
      ecps_backend.share_comes_back.store(false);
      resume_share.active = false;
      return;
    }
    if (!ecps_backend.connected || ecps_backend.session_id.i == 0 || !ecps_backend.channel_list_received) {
      return;
    }
    const ecps_backend_t::channel_list_info_t* target = nullptr;
    for (const auto& channel : ecps_backend.available_channels) {
      // two of one name: the one we are in, else the one we were in
      if (channel.name != resume_share.channel) {
        continue;
      }
      auto rank = [&](const ecps_backend_t::channel_list_info_t& c) {
        return (ecps_backend.is_channel_joined(c.channel_id) ? 2 : 0) + (was_in(c) ? 1 : 0);
      };
      if (!target || rank(channel) > rank(*target)) {
        target = &channel;
      }
    }
    if (target && ecps_backend.is_channel_joined(target->channel_id)) {
      if (auto* rt = render_thread_ptr.load(std::memory_order_acquire)) {
        rt->screen_encoder.set_resume_token(resume_share.token);
      }
      selected_channel_id = target->channel_id;
      stream_button_renderer_t::set_sharing(true);
      fan::print("sharing again into " + resume_share.channel);
      resume_share.active = false;
      return;
    }
    // our own channel: joined back (the server keeps it over our update), or made again (the server restarted).
    // Others are joined by the auto join
    if (!resume_share.own || now < resume_share.next_try) {
      return;
    }
    resume_share.next_try = now + std::chrono::seconds(5);
    if (!target) {
      backend_queue([this]() -> fan::event::task_t {
        auto created = co_await ecps_expected(ecps_backend.channel_create());
        if (!created) {
          fan::print("Could not open your channel again: " + created.error());
          co_return;
        }
        if (auto joined = co_await ecps_expected(ecps_backend.channel_join(*created, true)); !joined) {
          co_return;
        }
        (void)co_await ecps_expected(ecps_backend.request_channel_list());
        (void)co_await ecps_expected(ecps_backend.request_channel_session_list(*created));
        selected_channel_id = *created;
      });
    }
    else {
      backend_queue([id = target->channel_id]() -> fan::event::task_t {
        if (auto joined = co_await ecps_expected(ecps_backend.channel_join(id)); !joined) {
          co_return;
        }
        if (auto listed = co_await ecps_expected(ecps_backend.request_channel_list()); !listed) {
          co_return;
        }
        (void)co_await ecps_expected(ecps_backend.request_channel_session_list(id));
      });
    }
  }

void render_thread_t::ecps_gui_t::save_stream_settings_now() {
    stream_snapshot_t current = current_stream_settings();
    fan::json stream = fan::json::object();
    stream["width"] = current.width;
    stream["height"] = current.height;
    stream["fps"] = current.fps;
    stream["bitrate_mode"] = current.bitrate_mode;
    stream["bitrate_mbps"] = current.bitrate_mbps;
    stream["max_bitrate_mbps"] = stream_settings.max_bitrate_mbps;
    stream["scaling"] = current.scaling_quality;
    stream["preset"] = current.preset;
    // by name: the list's order can change between versions
    stream["preset_name"] = stream_presets[std::clamp(current.preset, 0, stream_preset_count - 1)].name;
    write_to_config("stream", stream);
    saved_stream = current;
    seen_stream = current;
    stream_changed_at = std::chrono::steady_clock::time_point{};
  }

void render_thread_t::ecps_gui_t::update_stream_settings_persistence() {
    auto* rt = get_render_thread();
    if (!rt) {
      return;
    }
    auto& encoder = rt->screen_encoder;
    auto now = std::chrono::steady_clock::now();

    if (!stream_applied) {
      stream_applied = true;
      stream_settings.preset = std::clamp(saved_stream.preset, 0, stream_preset_count - 1);
      // the codec side comes from ui, stream keeps the rest: a saved preset only stays if the two still agree
      if (stream_settings.preset > 0) {
        const auto& preset = stream_presets[stream_settings.preset];
        if (video_codec != preset.codec || sharp_text != preset.sharp_text || lossless != preset.lossless) {
          stream_settings.preset = 0;
        }
      }
      if (saved_stream.valid) {
        if (saved_stream.width >= 160 && saved_stream.height >= 120 && saved_stream.width <= 7680 && saved_stream.height <= 4320) {
          encoder.set_user_resolution((std::uint32_t)saved_stream.width, (std::uint32_t)saved_stream.height);
        }
        if (saved_stream.fps >= 3 && saved_stream.fps <= 244) {
          stream_settings.framerate = saved_stream.fps;
          encoder.config_.frame_rate = saved_stream.fps;
          std::lock_guard<std::mutex> lock(encoder.mutex);
          encoder.update_flags |= codec_update_e::frame_rate;
        }
        if (saved_stream.bitrate_mode == 0 || saved_stream.bitrate_mode == 1) {
          stream_settings.bitrate_mode = saved_stream.bitrate_mode;
          stream_settings.use_adaptive_bitrate = saved_stream.bitrate_mode == 0;
          if (!lossless && saved_stream.bitrate_mode == 1 && saved_stream.bitrate_mbps >= 0.5f && saved_stream.bitrate_mbps <= 50.f) {
            stream_settings.bitrate_mbps = saved_stream.bitrate_mbps;
            encoder.config_.bitrate = (int)(saved_stream.bitrate_mbps * 1000000);
            std::lock_guard<std::mutex> lock(encoder.mutex);
            encoder.update_flags |= codec_update_e::rate_control;
          }
        }
        if (saved_stream.scaling_quality >= 0 && saved_stream.scaling_quality <= 4) {
          stream_settings.selected_scaling_quality = saved_stream.scaling_quality;
          encoder.update_scaling_quality(static_cast<codec_config_t::scaling_quality_e>(saved_stream.scaling_quality));
        }
      }
      // the codec side is kept in the ui settings, not in stream: load it from there, and compare the hand changes
      // against what is actually on screen
      saved_stream.preset = stream_settings.preset;
      saved_stream.codec = video_codec;
      saved_stream.sharp_text = sharp_text;
      saved_stream.lossless = lossless;
      seen_stream = current_stream_settings();
      return;
    }

    // a preset in use follows the shared source's shape: not a hand change, so it stays the preset
    if (follow_preset_source()) {
      seen_stream = current_stream_settings();
      stream_changed_at = now;
      return;
    }

    stream_snapshot_t current = current_stream_settings();
    if (!current.same(seen_stream)) {
      // a row was changed by hand: no preset describes the result any more. The choice goes back to Custom at once,
      // the values themselves are written after the usual second of quiet
      if (stream_settings.preset != 0) {
        stream_settings.preset = 0;
        current.preset = 0;
      }
      seen_stream = current;
      stream_changed_at = now;
      return;
    }
    if (stream_changed_at != std::chrono::steady_clock::time_point{} && now - stream_changed_at > std::chrono::seconds(1) &&
      (!saved_stream.valid || !current.same(saved_stream))) {
      save_stream_settings_now();
    }
  }

std::string render_thread_t::ecps_gui_t::session_label(ecps_backend_t::Protocol_ChannelID_t channel_id, std::uint32_t session) const {
    auto sessions = ecps_backend.channel_sessions.find(channel_id.i);
    if (sessions != ecps_backend.channel_sessions.end()) {
      for (const auto& info : sessions->second) {
        if ((std::uint32_t)info.session_id.i == session) {
          return info.username;
        }
      }
    }
    return fan::trf("user {}", session);
  }

void render_thread_t::ecps_gui_t::set_watch_nobody() {
    ecps_backend.view_not_chosen.store(false);
    ecps_flick("watching nobody");
    release_host_input();
    watch_nobody = true;
    watch_nobody_sent.clear();
    watch_return.clear();
    watch_active = false;
    if (show_own_stream) {
      set_own_stream_shown(false);
    }
    if (auto* rt = get_render_thread()) {
      rt->host_cursor.reset();
    }
    clear_picture();
    update_watch();
  }

void render_thread_t::ecps_gui_t::set_watch(ecps_backend_t::Protocol_ChannelID_t channel_id, std::uint32_t source, bool by_itself) {
    ecps_flick("watching session {} in channel {} (before: {}session {} in channel {})", source, (int)channel_id.i,
      watch_active ? "" : "nothing, ", watch_source, watch_channel);
    release_host_input(); // what is held goes up on the computer it was pressed on
    watch_nobody = false;
    watch_nobody_sent.clear();
    watch_active = true;
    watch_automatic = by_itself;
    if (!by_itself) {
      watch_return.clear();
    }
    watch_name.clear();
    watch_channel = (std::uint32_t)channel_id.i;
    watch_source = source;
    ecps_backend.view_resync = true;
    // the new picture builds on nothing the decoder has, it starts at the sharer's next keyframe
    ecps_backend.view_need_keyframe = true;
    if (auto* rt = get_render_thread()) {
      rt->host_cursor.reset();
    }
    for (const auto& channel : ecps_backend.channel_info) {
      if (channel.channel_id.i == channel_id.i) {
        backend_queue([id = channel.channel_id, session = channel.session_id, source]() -> fan::event::task_t {
          co_await ecps_backend.send_watch(id, session, ecps_backend_t::Protocol_SessionID_t{ (ecps_backend_t::Protocol_SessionID_t::Type)source });
        });
        break;
      }
    }
  }

void render_thread_t::ecps_gui_t::clear_picture() {
    if (auto* rt = get_render_thread()) {
      rt->network_frame.set_image(owner->engine.default_texture);
      rt->network_frame.set_size(fan::vec2(0, 0));
    }
  }

void render_thread_t::ecps_gui_t::update_stale_picture() {
    auto* rt = get_render_thread();
    if (!rt) {
      return;
    }
    bool own_view = own_in_view();
    if (std::exchange(own_view_was_on, own_view) && !own_view && show_own_stream) {
      // stopped sharing with your own screen in the view: that picture goes, the one watched starts at a keyframe
      clear_picture();
      ecps_backend.view_need_keyframe = true;
      request_idr_reset();
    }
    auto now = std::chrono::steady_clock::now();
    std::uint64_t decoded = ecps_backend.view_frames_decoded.load();
    if (decoded != picture_frames_seen) {
      if (picture_stalled) {
        ecps_flick("picture moving again after {:.0f} ms", std::chrono::duration<double, std::milli>(now - picture_last_frame_at).count());
      }
      picture_frames_seen = decoded;
      picture_last_frame_at = now;
      picture_stalled = false;
      return;
    }
    if (rt->network_frame.get_image() == owner->engine.default_texture) {
      picture_stalled = false;
      return;
    }
    // the stream still on: the person watched still shares (or you, for your own preview)
    bool still_live = own_view || watch_active;
    if (still_live && !own_view) {
      auto sharing = ecps_backend.streamers_of(ecps_backend_t::Protocol_ChannelID_t((std::uint16_t)watch_channel));
      still_live = std::find(sharing.begin(), sharing.end(), watch_source) != sharing.end();
    }
    auto quiet = now - picture_last_frame_at;
    // A lag spike (here or at the sharer) keeps the last picture, frozen, instead of going black: it was cleared after
    // 2 s before, and the stream looked like it had stopped. Only a stream that ended, or nothing for 30 s, clears it
    if ((!still_live && !ecps_backend.coming_back()) || quiet > std::chrono::seconds(30)) {
      ecps_flick("picture cleared: {}", !still_live ? "the one watched is not sharing any more" : "no frame for 30 s");
      clear_picture();
      picture_stalled = false;
      return;
    }
    bool was_stalled = picture_stalled;
    picture_stalled = quiet > std::chrono::milliseconds(1500);
    if (picture_stalled != was_stalled) {
      ecps_flick("picture {}", picture_stalled ? "stalled: no new frame for 1.5 s" : "moving again");
    }
    // what comes after a gap refers to frames that never came: a keyframe to start from, asked again every 2 s
    if (picture_stalled && now - picture_stall_idr_at > std::chrono::seconds(2)) {
      picture_stall_idr_at = now;
      request_idr_reset();
    }
  }

void render_thread_t::ecps_gui_t::remember_watched() {
    // who was watched first stays the one to go back to, also when the one shown meanwhile leaves too
    if (!watch_active || !watch_return.empty() || watch_name.empty() || watch_name == fan::trf("user {}", watch_source)) {
      return;
    }
    watch_return = watch_name;
    watch_return_at = std::chrono::steady_clock::now();
  }

void render_thread_t::ecps_gui_t::update_watch() {
    // the connection too: a restarted server gives out the same session ids, and it can be back before this looks
    if (std::uint32_t serial = ecps_backend.connection_serial.load(); ecps_backend.session_id.i == 0 || watch_serial != serial) {
      watch_serial = serial;
      remember_watched();
      watch_active = false;
      // a new connection starts watching again
      watch_nobody = false;
      watch_nobody_sent.clear();
      stream_state_sent.clear();
      return;
    }
    if (watch_nobody) {
      // each channel, also one joined later, is told once
      for (const auto& channel : ecps_backend.channel_info) {
        if (watch_nobody_sent.insert((std::uint32_t)channel.channel_id.i).second) {
          backend_queue([id = channel.channel_id, session = channel.session_id, me = ecps_backend.session_id]() -> fan::event::task_t {
            co_await ecps_backend.send_watch(id, session, me);
          });
        }
      }
      return;
    }
    auto options = streamer_options(true);
    if (!watch_return.empty() && std::chrono::steady_clock::now() - watch_return_at > std::chrono::minutes(5)) {
      watch_return.clear();
    }
    if (!watch_return.empty()) {
      for (const auto& option : options) {
        if (option.name == watch_return) {
          watch_return.clear();
          if (!watch_active || (std::uint32_t)option.channel.i != watch_channel || option.session != watch_source) {
            ecps_flick("the one watched before is back");
            set_watch(option.channel, option.session, true);
            watch_automatic = false;
          }
          return;
        }
      }
      // everyone comes back at once after a server update: the first to be there is not watched for a moment instead
      if (ecps_backend.coming_back()) {
        return;
      }
    }
    // came by a link while its maker was away and watched someone else meanwhile: the maker shares now
    std::uint32_t linked = ecps_backend.link_streamer();
    if (watch_active && watch_automatic && linked && watch_source != linked) {
      for (const auto& option : options) {
        if (option.session == linked) {
          watch_return.clear();
          set_watch(option.channel, option.session, true);
          return;
        }
      }
    }
    if (watch_active) {
      for (const auto& option : options) {
        if ((std::uint32_t)option.channel.i == watch_channel && option.session == watch_source) {
          if (option.named) {
            watch_name = option.name;
          }
          return;
        }
      }
      remember_watched();
      // They update: their new connection shares already and has its name in a moment. The picture stays until then,
      // nobody else's comes in between
      for (const auto& option : options) {
        if (!option.named && (std::uint32_t)option.channel.i == watch_channel) {
          set_watch(option.channel, option.session, true);
          return;
        }
      }
      if (!watch_return.empty() && std::chrono::steady_clock::now() - watch_return_at < std::chrono::milliseconds(700)) {
        return;
      }
    }
    std::erase_if(options, [](const auto& option) { return !option.named; });
    if (options.empty()) {
      watch_active = false;
      return;
    }
    const streamer_option_t* pick = &options.front();
    for (const auto& option : options) {
      if (option.channel.i == selected_channel_id.i) {
        pick = &option;
        break;
      }
    }
    for (const auto& option : options) {
      if (linked && option.session == linked) {
        pick = &option;
        break;
      }
    }
    set_watch(pick->channel, pick->session, true);
  }

void render_thread_t::ecps_gui_t::update_stream_state() {
    if (stream_source_lost.exchange(false)) {
      fan::print("share: the shared window closed, stopped sharing");
      gui::notify(fan::tr("The shared window was closed, sharing stopped"));
      stream_button_renderer_t::set_sharing(false);
    }
    if (stream_capture_failed.exchange(false) && ecps_backend.is_streaming_to_any_channel()) {
      fan::print("share: the screen could not be opened (the share dialog failed or was cancelled), stopped sharing");
      gui::notify(fan::tr("The screen could not be opened, sharing stopped"), gui::notice_e::problem);
      stream_button_renderer_t::set_sharing(false);
    }
    auto now = std::chrono::steady_clock::now();
    bool refresh = now - stream_state_sent_at > std::chrono::seconds(10);
    std::vector<std::uint32_t> seen;
    for (const auto& channel : ecps_backend.channel_info) {
      std::uint32_t key = (std::uint32_t)channel.channel_id.i;
      // one state for a channel: were it listed twice, its entries would otherwise say on and off in turn
      if (std::find(seen.begin(), seen.end(), key) != seen.end()) {
        continue;
      }
      seen.push_back(key);
      bool streaming = false;
      for (const auto& other : ecps_backend.channel_info) {
        streaming |= other.channel_id.i == channel.channel_id.i && other.is_streaming;
      }
      // watchers are told only once the screen is open: on Wayland the share dialog is still asking which screen,
      // and they would wait on "Loading the stream" for nothing. Video arriving tells the server too
      if (auto* rt = get_render_thread(); streaming && rt && !rt->screen_encoder.capture_ready()) {
        continue;
      }
      auto sent = stream_state_sent.find(key);
      if (sent == stream_state_sent.end() && !streaming) {
        stream_state_sent[key] = false; // nothing to say yet
        continue;
      }
      if (!refresh && sent != stream_state_sent.end() && sent->second == streaming) {
        continue;
      }
      stream_state_sent[key] = streaming;
      backend_queue([id = channel.channel_id, session = channel.session_id, streaming]() -> fan::event::task_t {
        co_await ecps_backend.send_stream_state(id, session, streaming);
      });
    }
    if (refresh) {
      stream_state_sent_at = now;
    }
  }

std::string render_thread_t::ecps_gui_t::watch_preview(const std::vector<streamer_option_t>& options) const {
    bool sharing = ecps_backend.is_streaming_to_any_channel();
    if (sharing && show_own_stream) {
      return fan::tr("Watching yourself");
    }
    if (watch_nobody) {
      return fan::tr("Watching nobody");
    }
    std::string preview = fan::tr("Pick who to watch");
    for (const auto& option : options) {
      if (watch_active && (std::uint32_t)option.channel.i == watch_channel && option.session == watch_source) {
        preview = fan::trf("Watching {}", option.name);
        auto* rt = get_render_thread();
        if (rt && rt->network_frame.get_image() != owner->engine.default_texture && !picture_stalled) {
          preview += "  " + fan::number_text(rt->displayed_fps, 0) + " fps";
        }
      }
    }
    return preview;
  }

void render_thread_t::ecps_gui_t::render_stream_top_overlay() {
    auto options = streamer_options();
    // nobody to pick: the middle of the view says so already
    if (options.empty() && !ecps_backend.is_streaming_to_any_channel()) {
      top_overlay_alpha = 0.f;
      return;
    }
    auto& io = gui::get_io();
    fan::vec2 area_pos = gui::get_window_pos();
    fan::vec2 area_size = gui::get_window_size();
    f32_t frame_height = gui::get_frame_height();
    bool mouse_near = io.MousePos.x >= area_pos.x && io.MousePos.x <= area_pos.x + area_size.x &&
      io.MousePos.y >= area_pos.y && io.MousePos.y <= area_pos.y + frame_height * 3.f;
    auto* rt = get_render_thread();
    // only a stream that plays lets it go away: a picture standing still, or left from before, is none
    bool own_shown = own_in_view();
    bool has_picture = rt && rt->network_frame.get_image() != owner->engine.default_texture &&
      (own_shown || (watch_active && !watch_nobody && !picture_stalled));
    auto now = std::chrono::steady_clock::now();
    if (mouse_near || !has_picture) {
      top_overlay_visible_until = now + std::chrono::milliseconds(1500);
    }
    f32_t target = now < top_overlay_visible_until ? 1.f : 0.f;
  #if ecps_flicker_debug
    {
      static f32_t last_target = -1.f;
      if (target != last_target) {
        ecps_flick("top picker {} (mouse near {}, picture {})", target > 0.f ? "shown" : "hiding", mouse_near, has_picture);
        last_target = target;
      }
    }
  #endif
    top_overlay_alpha += (target - top_overlay_alpha) * std::min(1.f, io.DeltaTime * 14.f);
    if (target == 0.f && top_overlay_alpha < 0.02f) {
      top_overlay_alpha = 0.f;
      return;
    }

    f32_t picker_width = std::min<f32_t>(std::max(180.f, gui::calc_text_size(watch_preview(options)).x + frame_height * 1.8f), area_size.x - 16.f);
    gui::push_style_var(gui::style_var_alpha, std::max(top_overlay_alpha, 0.02f));
    gui::set_cursor_pos(fan::vec2(area_size.x - picker_width - 14.f, 10.f + stream_top_offset() + gui::get_scroll_y()));
    render_watch_picker(picker_width);
    gui::pop_style_var();
  }

void render_thread_t::ecps_gui_t::render_watch_picker(f32_t width) {
    auto options = streamer_options();
    std::string preview = watch_preview(options);
    gui::push_item_width(width);
    if (gui::begin_combo("##watch_picker", preview)) {
      // your own shared screen, the same as Preview own stream: the frames you send, shown here
      bool sharing = ecps_backend.is_streaming_to_any_channel();
      // stops the picture: no stream comes until someone is picked
      bool nobody_selected = watch_nobody && !(sharing && show_own_stream);
      // marked, so it doesn't read like a user called Nobody
      if (gui::selectable(fan::tr("* Nobody (stop watching)##watch_nobody"), nobody_selected) && !nobody_selected) {
        set_watch_nobody();
      }
      if (sharing && gui::selectable(fan::tr("Yourself##watch_self"), show_own_stream) && !show_own_stream) {
        set_own_stream_shown(true);
      }
      for (const auto& option : options) {
        bool selected = !(sharing && show_own_stream) && !watch_nobody && watch_active && (std::uint32_t)option.channel.i == watch_channel &&
          option.session == watch_source;
        if (gui::selectable(option.name + "##watch" + std::to_string(option.channel.i) + "_" + std::to_string(option.session), selected)) {
          if (show_own_stream) {
            set_own_stream_shown(false);
          }
          set_watch(option.channel, option.session);
        }
      }
      gui::end_combo();
    }
    gui::pop_item_width();
  }

// ---- gui/server_dialog.h

void render_thread_t::ecps_gui_t::drop_down_server_t::load(const std::string& ip, const std::string& port) {
      auto* gui_ptr = &*OFFSETLESS(this, ecps_gui_t, drop_down_server);
      if (gui_ptr->config.contains("servers") && gui_ptr->config["servers"].is_array()) {
        for (const auto& entry : gui_ptr->config["servers"]) {
          if (entry.is_object()) {
            server_list::put(servers, {entry.value("name", std::string()), entry.value("ip", std::string()), entry.value("port", std::string())});
          }
        }
      }
      // the one from before there was a list, or picked by an older version since: does nothing when it is there
      server_list::put(servers, {{}, ip, port});
    }

void render_thread_t::ecps_gui_t::drop_down_server_t::save() {
      fan::json list = fan::json::array();
      for (const auto& server : servers) {
        list.push_back({{"name", server.name}, {"ip", server.ip}, {"port", server.port}});
      }
      OFFSETLESS(this, ecps_gui_t, drop_down_server)->write_to_config("servers", list);
    }

std::string render_thread_t::ecps_gui_t::drop_down_server_t::current_name() const {
      std::string key = ecps_backend.server_key();
      int i = server_list::find(servers, key);
      return i == -1 || servers[i].name.empty() ? key : servers[i].name;
    }

void render_thread_t::ecps_gui_t::drop_down_server_t::switch_to(const server_list::server_t& server) {
      auto* gui_ptr = &*OFFSETLESS(this, ecps_gui_t, drop_down_server);
      fan::json saved = fan::json::object();
      saved["ip"] = server.ip;
      saved["port"] = server.port;
      gui_ptr->write_to_config("server", saved);
      if (ecps_backend.connected && server.key() == ecps_backend.server_key()) {
        return;
      }
      ecps_backend.forget_opened_link(); // its channel is on the server that is left
      gui_ptr->backend_queue([server]() -> fan::event::task_t {
        auto connected = co_await ecps_expected(ecps_backend.switch_server(server.ip, (std::uint16_t)server_list::port_of(server.port)));
        if (!connected || !*connected) {
          // not when yet another one was picked meanwhile
          if (ecps_backend.server_key() == server.key() && !ecps_backend.connected) {
            gui::notify("Could not connect to the server", gui::notice_e::problem, server.title());
          }
          co_return;
        }
        if (auto logged = co_await ecps_expected(ecps_backend.login()); !logged) {
          co_return;
        }
        (void)co_await ecps_expected(ecps_backend.request_channel_list());
      });
    }

void render_thread_t::ecps_gui_t::drop_down_server_t::render() {
      if (std::exchange(toggle_render_server_connect, false) && !updater_t::from_server) {
        view = servers.empty() ? view_e::form : view_e::list;
        at = -1;
        input = {};
        gui::open_dialog("##server_connect");
      }
      const char* title = view == view_e::list ? "Servers" : view == view_e::remove ? "Remove this server from the list?" :
        servers.empty() ? "Connect to a server" : at == -1 ? "Add a server" : "Edit the server";
      std::string text;
      if (view == view_e::list && !ecps_backend.channel_info.empty()) {
        text = fan::tr("Picking another server leaves the channel you are in");
      }
      else if (view == view_e::remove && at < (int)servers.size()) {
        text = servers[at].title();
      }
      if (!gui::begin_dialog("##server_connect", icon_e::server, fan::tr(title), text, view == view_e::remove)) {
        return;
      }
      switch (view) {
      case view_e::list: render_list(); break;
      case view_e::form: render_form(); break;
      case view_e::remove: render_remove(); break;
      }
      gui::end_dialog();
    }

void render_thread_t::ecps_gui_t::drop_down_server_t::render_list() {
      f32_t font = gui::get_font_size();
      f32_t button = gui::get_frame_height();
      f32_t gap = gui::get_style().ItemSpacing.x;
      f32_t row = font * 2.7f;
      f32_t between = gui::get_style().ItemSpacing.y;
      std::string current = ecps_backend.server_key();
      int picked = -1;
      // more than six are scrolled
      if (gui::begin_child("##servers", fan::vec2(0.f, std::min<std::size_t>(servers.size(), 6) * (row + between)))) {
        f32_t width = gui::get_content_region_avail().x - (button + gap) * 2.f;
        for (int i = 0; i < (int)servers.size(); ++i) {
          const auto& server = servers[i];
          bool is_current = server.key() == current;
          gui::push_id(i);
          fan::vec2 pos = gui::get_cursor_pos();
          fan::vec2 screen = gui::get_cursor_screen_pos();
          if (gui::selectable("##server", is_current, 0, fan::vec2(width, row))) {
            picked = i;
          }
          auto* list = gui::get_window_draw_list();
          f32_t left = font * 1.5f;
          if (is_current) {
            list->add_circle_filled(screen + fan::vec2(font * 0.75f, row * 0.5f), font * 0.22f, ecps_backend.connected ? 0xff60d060u : 0xff30b0ffu, 12);
          }
          list->add_text(screen + fan::vec2(left, row * 0.5f - font * 1.1f), 0xffffffffu, gui::fit_title(server.title(), width - left).c_str());
          list->add_text(screen + fan::vec2(left, row * 0.5f + font * 0.1f), 0xffa0a0a0u, gui::fit_title(server.key(), width - left).c_str());

          gui::set_cursor_pos(pos + fan::vec2(width + gap, (row - button) * 0.5f));
          if (gui::icon_button("##edit_server", icon_e::edit, fan::tr("Edit"), button)) {
            view = view_e::form;
            at = i;
            input = server;
          }
          gui::set_cursor_pos(pos + fan::vec2(width + gap * 2.f + button, (row - button) * 0.5f));
          gui::begin_disabled(is_current);
          if (gui::icon_button("##remove_server", icon_e::trash, is_current ? fan::tr("You are on this server, pick another one first") : fan::tr("Remove"), button)) {
            view = view_e::remove;
            at = i;
          }
          gui::end_disabled();
          gui::set_cursor_pos(pos + fan::vec2(0.f, row + between));
          gui::pop_id();
        }
        gui::dummy(fan::vec2(0.f, 0.f));
      }
      gui::end_child();

      auto answer = gui::dialog_buttons(fan::tr("Add a server"), fan::tr("Close"));
      if (picked != -1) {
        switch_to(servers[picked]);
        gui::close_current_popup();
      }
      else if (answer == gui::dialog_answer_e::yes) {
        view = view_e::form;
        at = -1;
        input = {};
      }
      else if (answer == gui::dialog_answer_e::no) {
        gui::close_current_popup();
      }
    }

void render_thread_t::ecps_gui_t::drop_down_server_t::render_form() {
      // each name right over its field
      gui::push_item_width(-1.f);
      gui::text_disabled(fan::tr("Name"));
      gui::input_text("##server_name", &input.name);
      gui::text_disabled(fan::tr("Address"));
      gui::input_text("##ip", &input.ip);
      gui::text_disabled(fan::tr("Port"));
      gui::input_text("##port", &input.port, gui::input_text_flags_chars_decimal);
      gui::pop_item_width();

      server_list::server_t server = input;
      bool valid = server_list::tidy(server);
      int same = valid ? server_list::find(servers, server.key()) : -1;
      if (same != -1 && same != at) {
        gui::text_wrapped_disabled(fan::tr("This server is in the list already"));
        valid = false;
      }
      bool first = servers.empty();
      auto answer = gui::dialog_buttons(fan::tr(first ? "Connect" : "Save"), fan::tr("Cancel"), valid);
      if (answer == gui::dialog_answer_e::yes) {
        auto* gui_ptr = &*OFFSETLESS(this, ecps_gui_t, drop_down_server);
        std::string before = at == -1 ? std::string() : servers[at].key();
        server_list::put(servers, server, at);
        save();
        // the same server at another address: the channel that opens by itself goes along, and so do we
        if (!before.empty() && before != server.key()) {
          if (gui_ptr->auto_join_server == before) {
            gui_ptr->auto_join_server = server.key();
            gui_ptr->write_to_config("auto_join_server", gui_ptr->auto_join_server);
          }
          if (before == ecps_backend.server_key()) {
            switch_to(server);
          }
        }
        if (first) {
          switch_to(server);
          gui::close_current_popup();
        }
        view = view_e::list;
      }
      else if (answer == gui::dialog_answer_e::no) {
        if (first) {
          gui::close_current_popup();
        }
        else {
          view = view_e::list;
        }
      }
    }

void render_thread_t::ecps_gui_t::drop_down_server_t::render_remove() {
      auto answer = gui::dialog_buttons(fan::tr("Remove"), fan::tr("Cancel"), true, true);
      if (answer == gui::dialog_answer_e::yes && at >= 0 && at < (int)servers.size()) {
        servers.erase(servers.begin() + at);
        save();
      }
      if (answer != gui::dialog_answer_e::none) {
        view = view_e::list;
        at = -1;
      }
    }

// ---- gui/files.h

std::string render_thread_t::ecps_gui_t::file_peer_name(ecps_backend_t::Protocol_SessionID_t peer) {
    for (const auto& [channel_id, sessions] : ecps_backend.channel_sessions) {
      for (const auto& session : sessions) {
        if (session.session_id.i == peer.i) {
          return session.username;
        }
      }
    }
    return fan::trf("User {}", peer.i);
  }

void render_thread_t::ecps_gui_t::send_file_dialog(ecps_backend_t::Protocol_ChannelID_t channel_id, ecps_backend_t::Protocol_SessionID_t peer) {
    fan::graphics::open_file("", [this, channel_id, peer](std::string_view path) {
      // the task is returned, not run inside the lambda, so nothing dangles when the queue drops it
      backend_queue([channel_id, peer, path = std::string(path)]() -> fan::event::task_t {
        return ecps_backend.send_file(channel_id, peer, path);
      });
    });
  }

void render_thread_t::ecps_gui_t::queue_file_action(uint32_t id, ecps_backend_t::Protocol_SessionID_t peer, bool outgoing, int action) {
    backend_queue([id, peer, outgoing, action]() -> fan::event::task_t {
      switch (action) {
      case 0: return ecps_backend.accept_file(id, peer);
      case 1: return ecps_backend.decline_file(id, peer);
      default: return ecps_backend.cancel_file(id, peer, outgoing);
      }
    });
  }

bool render_thread_t::ecps_gui_t::drop_channel(ecps_backend_t::Protocol_ChannelID_t& out) {
    for (const auto& c : ecps_backend.channel_info) {
      if (c.channel_id.i == selected_channel_id.i) {
        out = c.channel_id;
        return true;
      }
    }
    if (ecps_backend.channel_info.size() == 1) {
      out = ecps_backend.channel_info[0].channel_id;
      return true;
    }
    return false;
  }

auto render_thread_t::ecps_gui_t::drop_peers(ecps_backend_t::Protocol_ChannelID_t channel_id) -> std::vector<ecps_backend_t::session_info_t> {
    std::vector<ecps_backend_t::session_info_t> peers;
    auto it = ecps_backend.channel_sessions.find(channel_id.i);
    if (it != ecps_backend.channel_sessions.end()) {
      for (const auto& session : it->second) {
        if (session.session_id.i != ecps_backend.session_id.i) {
          peers.push_back(session);
        }
      }
    }
    return peers;
  }

void render_thread_t::ecps_gui_t::send_dropped_files(ecps_backend_t::Protocol_ChannelID_t channel_id, ecps_backend_t::Protocol_SessionID_t peer) {
    for (const auto& path : dropped_files) {
      backend_queue([channel_id, peer, path]() -> fan::event::task_t {
        return ecps_backend.send_file(channel_id, peer, path);
      });
    }
    dropped_files.clear();
  }

void render_thread_t::ecps_gui_t::render_file_drop() {
    static bool popup_shown = false;

    if (drop_popup_requested) {
      drop_popup_requested = false;
      ecps_backend_t::Protocol_ChannelID_t channel_id;
      bool has_channel = drop_channel(channel_id);
      auto peers = has_channel ? drop_peers(channel_id) : std::vector<ecps_backend_t::session_info_t>{};
      if (peers.size() == 1) {
        send_dropped_files(channel_id, peers[0].session_id);
      }
      else {
        if (has_channel) {
          // the user list may not be loaded yet, the popup picks it up when it arrives
          backend_queue([channel_id]() -> fan::event::task_t {
            return ecps_backend.request_channel_session_list(channel_id);
          });
        }
        gui::open_dialog("##send_dropped_files");
        popup_shown = true;
      }
    }
    if (!popup_shown) {
      return;
    }
    std::string what = ecps_backend_t::file_utf8(ecps_backend_t::file_fs_path(dropped_files.empty() ? std::string() : dropped_files[0]).filename());
    if (dropped_files.size() > 1) {
      what = fan::trf("{} and {} more", what, dropped_files.size() - 1);
    }
    if (!gui::begin_dialog("##send_dropped_files", icon_e::send_file, fan::tr("Send to"), what)) {
      popup_shown = false;
      dropped_files.clear();
      return;
    }
    ecps_backend_t::Protocol_ChannelID_t channel_id;
    auto peers = drop_channel(channel_id) ? drop_peers(channel_id) : std::vector<ecps_backend_t::session_info_t>{};
    if (peers.empty()) {
      gui::text_wrapped(fan::tr("There is nobody to send to. Join a channel with another user first."));
    }
    // one under the other, each as wide as the dialog
    for (const auto& peer : peers) {
      gui::push_id((int)peer.session_id.i);
      if (gui::button(peer.username, fan::vec2(-1.f, 0.f))) {
        send_dropped_files(channel_id, peer.session_id);
        gui::close_current_popup();
        popup_shown = false;
      }
      gui::pop_id();
    }
    if (popup_shown && gui::dialog_buttons(fan::tr("Cancel"), nullptr) != gui::dialog_answer_e::none) {
      dropped_files.clear();
      gui::close_current_popup();
      popup_shown = false;
    }
    gui::end_dialog();
  }

std::string render_thread_t::ecps_gui_t::file_progress_text(const ecps_backend_t::file_transfer_view_t& v) {
    char percent[16];
    std::snprintf(percent, sizeof(percent), "%.1f%%", v.size ? (double)v.transferred * 100.0 / (double)v.size : 0.0);
    return std::string(percent) + "  " + ecps_backend_t::file_format_bytes(v.transferred) + " / " + ecps_backend_t::file_format_bytes(v.size);
  }

void render_thread_t::ecps_gui_t::render_file_offers() {
    using state_e = ecps_backend_t::file_transfer_t::state_e;
    static bool popup_shown = false;

    auto views = ecps_backend.file_transfer_views();
    const ecps_backend_t::file_transfer_view_t* offer = nullptr;
    for (const auto& v : views) {
      // a file sent into the chat asks nothing here: a picture is taken at once into the cache and shows in the
      // chat, any other file waits for its Download button under the message (render_chat_file_actions)
      if (!v.outgoing && v.state == state_e::offered && chat_announced(v)) {
        if (chat_takes_picture(v) && chat_accepted_pictures.insert(((std::uint64_t)v.peer.i << 32) | v.id).second) {
          backend_queue([id = v.id, peer = v.peer, folder = chat_picture_folder()]() -> fan::event::task_t {
            return ecps_backend.accept_file(id, peer, folder);
          });
        }
        continue;
      }
      if (!v.outgoing && v.state == state_e::offered) {
        // from someone in a channel we are in: its chat line can come in a moment after the offer, so it waits a
        // few seconds for it before asking. Otherwise a picture sent into the chat asked to be received
        std::uint64_t key = ((std::uint64_t)v.peer.i << 32) | v.id;
        auto now = std::chrono::steady_clock::now();
        auto seen = offer_first_seen.try_emplace(key, now).first->second;
        if (ecps_backend.is_channel_joined(v.channel_id) && now - seen < std::chrono::seconds(4)) {
          continue;
        }
        offer = &v;
        break;
      }
    }
    if (offer && !popup_shown) {
      gui::open_dialog("##incoming_file");
      notify_sounds.request(notify_sounds_t::notification);
      popup_shown = true;
    }
    if (!popup_shown) {
      return;
    }
    if (!gui::begin_dialog("##incoming_file", icon_e::download,
      offer ? fan::trf("{} wants to send you a file", file_peer_name(offer->peer)) : std::string(),
      fan::tr("End-to-end encrypted. It is saved to the ecps_downloads folder."))) {
      popup_shown = false;
      return;
    }
    if (!offer) {
      gui::close_current_popup();
      popup_shown = false;
    }
    else {
      gui::text_wrapped(offer->name + "  (" + ecps_backend_t::file_format_bytes(offer->size) + ")");
      auto answer = gui::dialog_buttons(fan::tr("Accept"), fan::tr("Decline"));
      if (answer != gui::dialog_answer_e::none) {
        queue_file_action(offer->id, offer->peer, false, answer == gui::dialog_answer_e::yes ? 0 : 1);
      }
    }
    gui::end_dialog();
  }

void render_thread_t::ecps_gui_t::render_file_transfers() {
    using state_e = ecps_backend_t::file_transfer_t::state_e;
    auto views = ecps_backend.file_transfer_views();

    gui::spacing();
    gui::text_wrapped_disabled(fan::tr("Use 'Send file' next to a user in the Users tab."));
    gui::spacing();

    if (gui::begin_child("##file_transfers", fan::vec2(0, -80), false)) {
      if (views.empty()) {
        gui::text_wrapped_disabled(fan::tr("No file transfers yet."));
      }
      for (size_t i = views.size(); i-- > 0;) {
        const auto& v = views[i];
        gui::push_id((int)i);

        gui::text_disabled(v.outgoing ? fan::trf("Sending to {}", file_peer_name(v.peer)) : fan::trf("Receiving from {}", file_peer_name(v.peer)));
        gui::text(v.name + "  (" + ecps_backend_t::file_format_bytes(v.size) + ")");
        if (v.state == state_e::transferring) {
          gui::text(file_progress_text(v));
        }
        else {
          gui::text(v.status);
        }
        if (v.state == state_e::done && !v.outgoing) {
          gui::text_wrapped_disabled(fan::trf("Saved to {}", v.path));
        }
        if (!v.verification.empty()) {
          gui::text(fan::trf("Verification code: {}", v.verification));
        }

        if (!v.outgoing && v.state == state_e::offered) {
          if (gui::primary_button(fan::tr("Accept"))) {
            queue_file_action(v.id, v.peer, false, 0);
          }
          gui::same_line();
          if (gui::button(fan::tr("Decline"))) {
            queue_file_action(v.id, v.peer, false, 1);
          }
        }
        else if (!ecps_backend_t::file_state_finished(v.state)) {
          if (gui::button(fan::tr("Cancel"))) {
            queue_file_action(v.id, v.peer, v.outgoing, 2);
          }
        }
        gui::separator();
        gui::pop_id();
      }
    }
    gui::end_child();

    if (gui::button(fan::tr("Clear finished"))) {
      ecps_backend.clear_finished_file_transfers();
    }
    gui::text_wrapped_disabled(fan::tr("If the verification code is the same for both of you, nobody in between, "
      "the server included, could have read or changed the file."));
  }

// ---- gui/remote.h

void render_thread_t::ecps_gui_t::send_host_position(const fan::vec2si& position) {
    ecps_backend_t::Protocol_C2S_t::Channel_ScreenShare_View_ApplyToHostMouseCoordinate_t rest;
    rest.pos = position;
    queue_host_input(ecps_backend_t::Protocol_C2S_t::Channel_ScreenShare_View_ApplyToHostMouseCoordinate, rest);
  }

void render_thread_t::ecps_gui_t::send_host_button(std::uint8_t button, bool state, const fan::vec2si& position) {
    ecps_backend_t::Protocol_C2S_t::Channel_ScreenShare_View_ApplyToHostMouseButton_t rest;
    rest.key = button;
    rest.state = state;
    rest.pos = position;
    queue_host_input(ecps_backend_t::Protocol_C2S_t::Channel_ScreenShare_View_ApplyToHostMouseButton, rest);
  }

void render_thread_t::ecps_gui_t::send_host_midi(std::uint8_t status, std::uint8_t data1, std::uint8_t data2) {
    ecps_backend_t::Protocol_C2S_t::Channel_ScreenShare_View_ApplyToHostMidi_t rest;
    rest.Status = status;
    rest.Data1 = data1;
    rest.Data2 = data2;
    backend_queue([rest]() -> fan::event::task_t {
      // our own piano meter in the users list
      ecps_backend.note_midi((std::uint32_t)ecps_backend.session_id.i, rest.Status, rest.Data2);
      for (const auto& channel : ecps_backend.channel_info) {
        // any channel we are in, but don't host, whose host lets MIDI in. No stream needed
        if (!ecps_backend.is_hosting_channel(channel.channel_id) &&
          (channel.flag & ecps_backend_t::ProtocolChannel::ScreenShare::ChannelFlag::MidiControl)) {
          auto packet = rest;
          packet.ChannelID = channel.channel_id;
          packet.ChannelSessionID = channel.session_id;
          (void)co_await ecps_expected(ecps_backend.tcp_write(ecps_backend_t::Protocol_C2S_t::Channel_ScreenShare_View_ApplyToHostMidi, &packet, sizeof(packet)));
        }
      }
    });
  }

void render_thread_t::ecps_gui_t::track_local_note(std::uint8_t status, std::uint8_t data1, std::uint8_t data2) {
    std::uint8_t type = status & 0xF0;
    if (data1 >= local_down.size() || (status & 0x0F) == 9) {
      return;
    }
    if (type == 0x90 && data2 != 0) {
      local_down[data1] = true;
    }
    else if (type == 0x80 || type == 0x90) {
      local_down[data1] = false;
    }
  }

void render_thread_t::ecps_gui_t::render_midi_piano() {
    static constexpr int first_note = 21;
    static constexpr int last_note = 108;
    static constexpr int white_keys = 52;
    auto is_black = [](int note) {
      int n = note % 12;
      return n == 1 || n == 3 || n == 6 || n == 8 || n == 10;
    };
    fan::vec2 avail = gui::get_content_region_avail();
    f32_t width = std::max(avail.x - 4.f, 120.f);
    f32_t white_width = width / white_keys;
    f32_t height = std::clamp(white_width * 6.f, 50.f, 130.f);
    fan::vec2 origin = gui::get_cursor_screen_pos();
    gui::dummy(fan::vec2(width, height + 4.f));

    auto* list = gui::get_window_draw_list();
    auto color_of = [&](int note, bool black) -> std::uint32_t {
      bool mine = local_down[note].load(std::memory_order_relaxed);
      bool theirs = midi_host.synth.is_down((std::uint8_t)note);
      if (mine) {
        return midi_col(70, 140, 255, 255);
      }
      if (theirs) {
        return midi_col(255, 150, 40, 255);
      }
      return black ? midi_col(25, 25, 25, 255) : midi_col(235, 235, 235, 255);
    };

    int white_index = 0;
    for (int note = first_note; note <= last_note; ++note) {
      if (is_black(note)) {
        continue;
      }
      fan::vec2 min(origin.x + white_index * white_width, origin.y);
      fan::vec2 max(min.x + white_width - 1.f, origin.y + height);
      list->add_rect_filled(min, max, color_of(note, false));
      ++white_index;
    }
    white_index = 0;
    for (int note = first_note; note <= last_note; ++note) {
      if (!is_black(note)) {
        ++white_index;
        continue;
      }
      // a black key sits on the seam after the white key before it
      f32_t center = origin.x + white_index * white_width;
      fan::vec2 min(center - white_width * 0.3f, origin.y);
      fan::vec2 max(center + white_width * 0.3f, origin.y + height * 0.62f);
      list->add_rect_filled(min, max, color_of(note, true));
    }
  }

// ---- gui/session.h

bool render_thread_t::ecps_gui_t::username_is_valid(const std::string& name) {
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

bool render_thread_t::ecps_gui_t::was_in(const ecps_backend_t::channel_list_info_t& channel) const {
    auto it = resume_ids.find(channel.name);
    return it != resume_ids.end() && it->second == (std::uint32_t)channel.channel_id.i;
  }

bool render_thread_t::ecps_gui_t::stream_snapshot_t::same(const stream_snapshot_t& other) const {
      return width == other.width && height == other.height && fps == other.fps &&
        bitrate_mode == other.bitrate_mode && bitrate_mbps == other.bitrate_mbps && scaling_quality == other.scaling_quality &&
        preset == other.preset && codec == other.codec && sharp_text == other.sharp_text && lossless == other.lossless;
    }

auto render_thread_t::ecps_gui_t::current_stream_settings() -> stream_snapshot_t {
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

auto render_thread_t::ecps_gui_t::streamer_options(bool unnamed) const -> std::vector<streamer_option_t> {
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

void render_thread_t::ecps_gui_t::set_own_stream_shown(bool shown) {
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
      clear_picture();
      // the one watched starts again from its next keyframe
      ecps_backend.view_need_keyframe = true;
      request_idr_reset();
    }
  }

// ---- gui/input.h

void render_thread_t::ecps_gui_t::send_host_key(int key, bool state) {
    ecps_backend_t::Protocol_C2S_t::Channel_ScreenShare_View_ApplyToHostKeyboard_t rest;
    rest.Scancode = fan::window::input::convert_fan_to_scancode(key);
    rest.State = state;
    queue_host_input(ecps_backend_t::Protocol_C2S_t::Channel_ScreenShare_View_ApplyToHostKeyboard, rest);
  }

bool render_thread_t::ecps_gui_t::watching_host_of(ecps_backend_t::Protocol_ChannelID_t channel_id) const {
    if (!watch_active || watch_channel != (std::uint32_t)channel_id.i) {
      return true;
    }
    for (const auto& channel : ecps_backend.available_channels) {
      if (channel.channel_id.i == channel_id.i) {
        return (std::uint32_t)channel.host_session_id.i == watch_source;
      }
    }
    return false;
  }

bool render_thread_t::ecps_gui_t::can_control_host() {
    return std::any_of(ecps_backend.channel_info.begin(), ecps_backend.channel_info.end(), [this](const auto& channel) {
      using flag_t = ecps_backend_t::ProtocolChannel::ScreenShare::ChannelFlag;
      return channel.is_viewing && (channel.flag & flag_t::InputControl) &&
        ((channel.flag & flag_t::OfWatched) || watching_host_of(channel.channel_id));
    });
  }

void render_thread_t::ecps_gui_t::release_host_input() {
    for (int key : input_forward.held_keys) {
      send_host_key(key, false);
    }
    for (std::uint8_t button : input_forward.held_buttons) {
      send_host_button(button, false, fan::vec2si(-1));
    }
    bool game = input_forward.game, leave_fullscreen = input_forward.leave_fullscreen;
    input_forward = {};
    ecps_backend.view_low_delay.store(false, std::memory_order_relaxed);
    if (game) {
      auto& window = owner->engine.window;
      gui::get_io().ConfigFlags &= ~gui_input_off;
      window.set_cursor(1);
      window.set_raw_mouse(false);
      if (leave_fullscreen) {
        set_fullscreen_stream(false);
      }
    }
  }

void render_thread_t::ecps_gui_t::start_game_mode(bool full_screen) {
    if (input_forward.game || !can_control_host()) {
      return;
    }
    release_host_input();
    pen_with_control = false;
    auto& window = owner->engine.window;
    // the mouse first: a browser wants a click for each, and full screen uses it up
    window.set_raw_mouse(full_screen); // a pointer is steered as fast as one's own
    window.set_cursor(0);
    gui::get_io().ConfigFlags |= gui_input_off;
    input_forward.captured = true;
    input_forward.game = true;
    input_forward.leave_fullscreen = full_screen && !is_fullscreen_stream;
    input_forward.game_mouse = window.get_mouse_position();
    if (full_screen) {
      set_fullscreen_stream(true);
    }
    gui::notify(full_screen ? fan::tr("Game mode: your mouse and keyboard are theirs now. Ctrl+Alt+Z gives them back") :
      fan::tr("Your mouse and keyboard are theirs now. Ctrl+Alt+Z gives them back"));
  }

bool render_thread_t::ecps_gui_t::render_game_button(f32_t size, f32_t space_before) {
    auto* rt = get_render_thread();
    if (!rt || !can_control_host() || rt->network_frame.get_image() == owner->engine.default_texture) {
      return false;
    }
    if (space_before > 0.f) {
      gui::same_line(0, space_before);
    }
    if (gui::icon_button("##btn_game_mode", gui::icon_e::gamepad,
      fan::tr("Game mode: play on their computer, your mouse turns the camera. Ctrl+Alt+Z ends it"), size, icon_style_e::overlay)) {
      start_game_mode();
    }
    return true;
  }

void render_thread_t::ecps_gui_t::double_click_fullscreen() {
    auto rt = get_render_thread();
    bool stream_shown = is_fullscreen_stream || window_handler.current_tab == 1;
    if (!rt || !stream_shown || input_forward.captured || (pen_drew_line && pen_in_use()) || !gui::is_mouse_double_clicked(0) || network_frame_helper.own_hovered ||
      gui::is_any_item_hovered() || gui::is_any_popup_open() || rt->network_frame.get_image() == owner->engine.default_texture) {
      return;
    }
    fan::vec2 mouse_position = owner->engine.get_mouse_position();
    fan::vec2 frame_size = rt->network_frame.get_size() * 2;
    fan::vec2 frame_min = fan::vec2(rt->network_frame.get_position()) - frame_size / 2;
    fan::vec2 frame_max = frame_min + frame_size;
    if (mouse_position.x >= frame_min.x && mouse_position.x <= frame_max.x &&
      mouse_position.y >= frame_min.y && mouse_position.y <= frame_max.y) {
      set_fullscreen_stream(!is_fullscreen_stream);
    }
  }

// Watching, playing with a gamepad or being played by a viewer is nothing the computer notices: its screen saver came in
// the middle of it. Once a second from the drawing loop, also while minimized
void render_thread_t::ecps_gui_t::update_screen_awake() {
    const char* why = nullptr;
    std::uint64_t played = host_played_at.load(std::memory_order_relaxed);
    if (ecps_backend.is_viewing_any_channel() && !owner->engine.window.is_minimized()) {
      why = "watching a stream";
    }
    else if (played && fan::event::now() - played < 60'000'000'000ull) {
      why = "a viewer plays here";
    }
    // a screen that went dark or is locked is all the others would see
    else if (auto* sharing = ecps_backend.streaming_channel()) {
      for (const auto& channel : ecps_backend.available_channels) {
        if (channel.channel_id.i == sharing->channel_id.i && channel.user_count > 1) {
          why = "sharing the screen";
        }
      }
    }
    static const char* now = nullptr;
    if (std::exchange(now, why) == why) {
      return;
    }
    bool ok = fan::window_t::keep_screen_on(why != nullptr, why ? why : "");
    fan::print(!why ? std::string("screen: may go dark again") : ok ? std::string("screen: stays on, ") + why :
      std::string("screen: this desktop can't be asked to keep it on"));
  }

void render_thread_t::ecps_gui_t::forward_gamepad(bool allowed) {
    auto& window = owner->engine.window;
    auto& pad = gamepad_forward;
    fan::gamepad_state_t state;
    pad.allowed = allowed;
    // Steam's controllers are a mouse and keyboard again while nothing is played with them
    bool focused = window.is_focused();
    if (!allowed || !focused) {
      window.release_gamepad();
    }
    bool here = allowed && (focused ? window.get_gamepad(state) : pad.seen);
    delay_meter.gamepad = !here ? 1 : pad.on ? 3 : 2;
    if (bool was = std::exchange(pad.seen, here); allowed && (was != here || !pad.told)) {
      pad.told = true;
      fan::print("gamepad:", here ? "may be used on their computer:" : "none that can be used here.", window.gamepad_names());
    }
    if (!window.is_focused()) {
      state = {}; // it plays something else meanwhile
    }
    std::uint64_t now = precise_now_ns();
    if (state.is_used()) {
      pad.used_at = now;
    }
    if (!pad.on) {
      if (!here || !state.is_used()) {
        return;
      }
      pad.on = true;
      pad.sent_at = 0;
      fan::print("gamepad: plays on their computer now:", window.gamepad_names());
      gui::notify(fan::tr("Your gamepad plays on their computer now"));
    }
    auto send = [&](std::uint8_t key, const fan::vec2si& data) { send_host_button(key, here, data); };
    if (!here) {
      pad.on = false;
      send(gamepad_packet::buttons_key, gamepad_packet::pack_buttons({}));
      return;
    }
    // Sticks tremble a little at rest. All of it again twice a second: the sharer lets go of all when it hears nothing
    bool again = now - pad.sent_at > 500'000'000ull;
    auto moved = [](int a, int b) { return std::abs(a - b) > 200; };
    if (again || moved(state.left_x, pad.sent.left_x) || moved(state.left_y, pad.sent.left_y) || moved(state.right_x, pad.sent.right_x) ||
      moved(state.right_y, pad.sent.right_y)) {
      send(gamepad_packet::sticks_key, gamepad_packet::pack_sticks(state));
      pad.sent.left_x = state.left_x;
      pad.sent.left_y = state.left_y;
      pad.sent.right_x = state.right_x;
      pad.sent.right_y = state.right_y;
    }
    if (again || state.buttons != pad.sent.buttons || state.left_trigger != pad.sent.left_trigger || state.right_trigger != pad.sent.right_trigger) {
      send(gamepad_packet::buttons_key, gamepad_packet::pack_buttons(state));
      pad.sent.buttons = state.buttons;
      pad.sent.left_trigger = state.left_trigger;
      pad.sent.right_trigger = state.right_trigger;
    }
    if (again) {
      pad.sent_at = now;
    }
  }

void render_thread_t::ecps_gui_t::update_host_gamepad() {
    // It stays plugged in until ECPS closes, with nothing held: another game means another share, and many games only
    // look for one when they start
    static bool resting = false;
    bool allowed = stream_settings.input_control != 0 && ecps_backend.is_streaming_to_any_channel();
    if (host_gamepad.is_open() && ((!allowed && !resting) || host_gamepad.quiet_ms() > 3000)) {
      host_gamepad.set({});
    }
    resting = !allowed;
    static bool told = false;
    if (host_gamepad_missing.exchange(false) && !std::exchange(told, true)) {
      fan::print("gamepad: a viewer has one, but the driver ViGEmBus is not installed here (github.com/nefarius/ViGEmBus/releases)");
      gui::notify(fan::tr("To let viewers play with a gamepad, install the driver ViGEmBus on this computer"));
    }
  }

void render_thread_t::ecps_gui_t::forward_motion() {
    auto rt = get_render_thread();
    auto& window = owner->engine.window;
    fan::vec2d at = window.get_mouse_position();
    // while their pointer shows it goes as far over the picture as the mouse does here, whatever the sizes of the two
    // screens. A game that hides it gets the movement as it is
    f64_t scale = 1;
    stream_cursor_t::point_t pointer;
    f64_t shown_width = rt->network_frame.get_size().x * 2, stream_width = rt->screen_decoder.decoded_size.x;
    if (shown_width > 0 && stream_width > 1 && rt->host_cursor.at(precise_now_ns(), true, pointer) && pointer.visible) {
      scale = stream_width / shown_width;
    }
    fan::vec2si motion((int)((at.x - input_forward.game_mouse.x) * scale), (int)((at.y - input_forward.game_mouse.y) * scale));
    if (motion.x || motion.y) {
      // what is less than a whole step stays for the next one
      input_forward.game_mouse += fan::vec2d(motion.x / scale, motion.y / scale);
      ecps_backend_t::Protocol_C2S_t::Channel_ScreenShare_View_ApplyToHostMouseMotion_t rest;
      rest.Motion = motion;
      queue_host_input(ecps_backend_t::Protocol_C2S_t::Channel_ScreenShare_View_ApplyToHostMouseMotion, rest);
    }
  }

void render_thread_t::ecps_gui_t::forward_while_waiting() {
    if (gamepad_forward.on && gamepad_forward.allowed) {
      forward_gamepad(true);
    }
    if (input_forward.game && get_render_thread() && !owner->engine.window.is_cursor_enabled()) {
      forward_motion();
    }
  }

void render_thread_t::ecps_gui_t::forward_early(int key, bool mouse_button, bool down) {
    auto& f = input_forward;
    if (!f.game || !f.captured || !get_render_thread() || owner->engine.window.is_cursor_enabled()) {
      return;
    }
    // Ctrl+Alt+Z lets the mouse go here
    if (mouse_button ? key < 0 || key > 2 : key == fan::key_z || key < fan::key_first || key > fan::key_last ||
      fan::window::input::convert_fan_to_scancode(key) == fan::input::key_invalid) {
      return;
    }
    forward_motion(); // what was moved before it goes first
    auto pass = [down](auto& held, auto& early, auto key, auto send) {
      auto it = std::find(held.begin(), held.end(), key);
      if (std::find(early.begin(), early.end(), key) == early.end()) {
        early.push_back(key);
      }
      if (down != (it != held.end())) {
        if (down) {
          held.push_back(key);
        }
        else {
          held.erase(it);
        }
        send(key);
      }
    };
    if (mouse_button) {
      pass(f.held_buttons, f.early_buttons, (std::uint8_t)key, [&](std::uint8_t b) { send_host_button(b, down, fan::vec2si(-1)); });
    }
    else {
      pass(f.held_keys, f.early_keys, key, [&](int k) { send_host_key(k, down); });
    }
  }

void render_thread_t::ecps_gui_t::settle_early() {
    auto& window = owner->engine.window;
    static constexpr int buttons[] = {fan::mouse_left, fan::mouse_right, fan::mouse_middle};
    for (int key : std::vector<int>(input_forward.early_keys)) {
      forward_early(key, false, window.key_pressed(key));
    }
    for (std::uint8_t button : std::vector<std::uint8_t>(input_forward.early_buttons)) {
      forward_early(button, true, owner->engine.is_mouse_down(buttons[button]));
    }
  }

void render_thread_t::ecps_gui_t::forward_input() {
    auto rt = get_render_thread();
    f64_t wheel = owner->engine.window.take_wheel(); // each frame: what was turned elsewhere is not theirs
    bool stream_shown = is_fullscreen_stream || window_handler.current_tab == 1;
    // while the pen is on the mouse draws, the host gets nothing
    if (!rt || !stream_shown || pen_in_use() || !can_control_host() || rt->network_frame.get_image() == owner->engine.default_texture) {
      release_host_input();
      forward_gamepad(false);
      return;
    }
    forward_gamepad(true);

    bool game = input_forward.game;
    if (game) {
      auto& window = owner->engine.window;
      bool ctrl = window.key_pressed(fan::key_left_control) || window.key_pressed(fan::key_right_control);
      bool alt = window.key_pressed(fan::key_left_alt);
      // a browser takes the mouse back on its own
      if (!window.is_focused() || window.is_cursor_enabled() || (ctrl && alt && window.key_pressed(fan::key_z))) {
        release_host_input();
        return;
      }
      forward_motion();
      settle_early();
    }
    auto early_keys = std::exchange(input_forward.early_keys, {});
    auto early_buttons = std::exchange(input_forward.early_buttons, {});
    auto was_early = [](const auto& early, auto key) { return std::find(early.begin(), early.end(), key) != early.end(); };

    fan::vec2 mouse_position = owner->engine.get_mouse_position();
    fan::vec2 frame_size = rt->network_frame.get_size() * 2;
    fan::vec2 frame_min = fan::vec2(rt->network_frame.get_position()) - frame_size / 2;
    fan::vec2 frame_max = frame_min + frame_size;
    fan::vec2ui stream_size = rt->screen_decoder.decoded_size;

    bool over_frame = !game && frame_size.x > 0 && frame_size.y > 0 && stream_size.x > 0 && stream_size.y > 0 &&
      mouse_position.x >= frame_min.x && mouse_position.x <= frame_max.x &&
      mouse_position.y >= frame_min.y && mouse_position.y <= frame_max.y &&
      !gui::is_any_item_hovered() && !network_frame_helper.own_hovered;

    fan::vec2si position(-1);
    if (over_frame) {
      position.x = std::min((int)((mouse_position.x - frame_min.x) / frame_size.x * stream_size.x), (int)stream_size.x - 1);
      position.y = std::min((int)((mouse_position.y - frame_min.y) / frame_size.y * stream_size.y), (int)stream_size.y - 1);
    }

    // the order the host's mouse api numbers them
    static constexpr int buttons[] = {fan::mouse_left, fan::mouse_right, fan::mouse_middle};
    static constexpr std::uint8_t scroll_up = 3, scroll_down = 4;

    for (std::uint8_t button = 0; button < std::size(buttons); ++button) {
      if (was_early(early_buttons, button)) {
        continue;
      }
      auto& held = input_forward.held_buttons;
      auto it = std::find(held.begin(), held.end(), button);
      if (it != held.end() && owner->engine.is_mouse_released(buttons[button])) {
        held.erase(it);
        send_host_button(button, false, position);
      }
      else if (owner->engine.is_mouse_clicked(buttons[button])) {
        if (!over_frame && !game) {
          release_host_input();
          return;
        }
        if (!game && owner->engine.window.pointer_needs_lock()) {
          start_game_mode(false);
          game = true;
        }
        input_forward.captured = true;
        held.push_back(button);
        send_host_button(button, true, position);
      }
    }

    if (!input_forward.captured) {
      return;
    }

    if (over_frame || game) {
      if (!game && position != input_forward.last_position) {
        input_forward.last_position = position;
        send_host_position(position);
      }
      // a touchpad's little steps add up to notches, the other way they start anew
      f64_t& turned = input_forward.wheel;
      if (wheel != 0 && std::exchange(input_forward.wheel_up, wheel > 0) != (wheel > 0)) {
        turned = 0;
      }
      turned += wheel;
      int notches = (int)std::lround(std::clamp(turned, -10.0, 10.0));
      turned = std::clamp(turned - notches, -1.0, 1.0);
      for (int i = 0; i < std::abs(notches); ++i) {
        send_host_button(notches > 0 ? scroll_up : scroll_down, true, position);
      }
    }

    auto& held_keys = input_forward.held_keys;
    for (auto it = held_keys.begin(); it != held_keys.end();) {
      if (!was_early(early_keys, *it) && owner->engine.is_key_released(*it)) {
        send_host_key(*it, false);
        it = held_keys.erase(it);
      }
      else {
        ++it;
      }
    }

    // typing into our own text fields stays here
    if (game || !gui::get_io().WantTextInput) {
      for (int key = fan::key_first; key <= fan::key_last; ++key) {
        if (!was_early(early_keys, key) && owner->engine.is_key_clicked(key) && fan::window::input::convert_fan_to_scancode(key) != fan::input::key_invalid) {
          held_keys.push_back(key);
          send_host_key(key, true);
        }
      }
    }
  }

void render_thread_t::ecps_gui_t::stop_remote_control() {
    if (stream_settings.input_control == 0) {
      return;
    }
    stream_settings.input_control = 0; // the network thread asks it for every move and key
    send_input_control_flag();
    fan::print("remote control: stopped with", stop_key_name);
    gui::notify(fan::tr("Remote control is off"), gui::notice_e::done);
  }

void render_thread_t::ecps_gui_t::update_stop_key() {
    bool wanted = stream_settings.input_control != 0;
    if (wanted == stop_key_wanted) {
      return;
    }
    stop_key_wanted = wanted;
    stop_key.close();
    stop_key_name.clear();
    if (!wanted) {
      return;
    }
    // F12 is left out, Windows keeps it for debuggers
    for (auto [key, name] : {std::pair{(int)fan::key_f8, "F8"}, {(int)fan::key_f9, "F9"}, {(int)fan::key_f10, "F10"}, {(int)fan::key_f7, "F7"}}) {
      if (stop_key.open(key, [this] { stop_remote_control(); })) {
        stop_key_name = name;
        break;
      }
    }
    if (!stop_key_name.empty()) {
      gui::notify(fan::trf("{} stops remote control at any time, in a game too", stop_key_name));
    }
    fan::print("remote control: on,", stop_key_name.empty() ? std::string("no key to stop it") : stop_key_name + " stops it");
  }

void render_thread_t::ecps_gui_t::update_delay_probe() {
    auto* rt = get_render_thread();
    delay_meter_t::message_t message;
    delay_meter.work_ms = owner->engine.window.frame_work_ms;
    if (!rt || !delay_meter.next_probe(ecps_backend.view_low_delay.load(std::memory_order_relaxed) && watch_active, rt->displayed_fps, ecps_backend.ping_ms, precise_now_ns(), message,
      decode_queue.most_waiting.load(std::memory_order_relaxed), stage_times.decode.ms.load(std::memory_order_relaxed))) {
      return;
    }
    decode_queue.most_waiting.store(0, std::memory_order_relaxed);
    ecps_backend_t::Protocol_ChannelID_t channel;
    ecps_backend_t::Protocol_SessionID_t peer;
    channel.i = watch_channel;
    peer.i = watch_source;
    // the same way as the mouse and the keys (queue_host_input)
    backend_queue([packet = delay_meter_t::pack(channel, peer, message)]() -> fan::event::task_t {
      auto rest = packet;
      (void)co_await ecps_expected(ecps_backend.tcp_write(ecps_backend_t::Protocol_C2S_t::Channel_Log_Data, &rest, sizeof(rest)));
    });
  }

void render_thread_t::ecps_gui_t::update_slow_browser() {
    static std::uint64_t since = 0, came_before = 0, told_at = 0;
    static int draws = 0, slow_seconds = 0;
    auto& window = owner->engine.window;
    std::uint64_t now = precise_now_ns();
    ++draws;
    if (now - since < 1'000'000'000ull) {
      return;
    }
    double seconds = (now - since) / 1e9;
    std::uint64_t came = ecps_backend.view_timed_frames.load(std::memory_order_relaxed);
    double drawn = std::exchange(draws, 0) / seconds, sent = (came - std::exchange(came_before, came)) / seconds;
    since = now;
    // Only a browser says when a frame was drawn. About 30 with little work of its own is a limit of the browser or the
    // screen, a tab in the back or a slow computer gets other numbers
    bool slow = window.frame_drawn_ns && watch_active && window.is_focused() && seconds < 1.5 && drawn > 24 && drawn < 36 &&
      sent > 45 && window.frame_work_ms < 12;
    slow_seconds = slow ? slow_seconds + 1 : 0;
    if (slow_seconds >= 5 && (!told_at || now - told_at > 600'000'000'000ull)) {
      told_at = now;
      std::string shown = fan::number_text(drawn, 0), all = fan::number_text(sent, 0);
      fan::print("the browser draws only", shown, "times a second, the stream has", all);
      gui::notify(fan::trf("Your browser shows only {} of {} pictures a second", shown, all), gui::notice_e::problem,
        fan::tr("Plug in the charger, turn off the browser's Energy Saver and check that your screen is set to 60 Hz"));
    }
  }

void render_thread_t::ecps_gui_t::update_input_control() {
    // every stream starts with control off, the host opts in each time
    if (!ecps_backend.is_streaming_to_any_channel() && stream_settings.input_control != 0) {
      stream_settings.input_control = 0;
      send_input_control_flag();
    }
    double_click_fullscreen();
    forward_input();
    bool playing = gamepad_forward.on && precise_now_ns() - gamepad_forward.used_at < 10'000'000'000ull;
    ecps_backend.view_low_delay.store(input_forward.captured || playing, std::memory_order_relaxed);
    owner->engine.window.late_frames = input_forward.captured || playing;
    update_host_gamepad();
    update_delay_probe();
    update_slow_browser();
    update_pen_overlay();
    update_channel_flags();
    update_host_cursor();
    update_username();
    update_stream_settings_persistence();
    update_selected_channel();
    update_stream_state();
    update_watch();
    update_auto_show();
    update_stale_picture();
    update_debug_sample();
    update_auto_join();
    chat_send_compressed_done();
    update_server_voice();
    update_server_logs();
    update_resume_share();
    update_midi_forward();
    remote_logs.tick([this](const std::function<fan::event::task_t()>& task) {
      backend_queue(task);
    });
  }