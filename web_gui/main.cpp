#include <emscripten.h>

import std;
import fan;
import fan.types.json;

using namespace fan::graphics;

extern "C" {
  void ecps_ws_open();
  void ecps_ws_send(const char* text);
  int ecps_video_supported();
  void ecps_video_reset();
  int ecps_video_update(int device, int* size);
}

struct ecps_web_t {
  enum class status_e { connecting, online, offline, denied };

  struct channel_t {
    std::uint16_t id = 0;
    std::uint32_t users = 0;
    std::string name;
    bool locked = false;
    std::uint32_t host = 0xffffffff;
  };
  struct user_t {
    std::uint32_t session_id = 0;
    std::string name;
    bool is_host = false;
  };
  struct chat_t {
    std::uint32_t from = 0;
    std::string name;
    std::string text;
  };
  struct theme_t {
    fan::color accent = fan::color(0.1f, 0.35f, 1.f, 1.f);
    fan::color background = fan::color(0.0245f, 0.2f, 0.7f, 1.f);
    f32_t background_brightness = 0.14f;
    f32_t panel_opacity = 0.72f;
  };

  static fan::color hsv_to_rgb(f32_t h, f32_t s, f32_t v) {
    h -= std::floor(h);
    f32_t c = v * s, x = c * (1.f - std::fabs(std::fmod(h * 6.f, 2.f) - 1.f)), m = v - c;
    fan::color sectors[] = {{c, x, 0}, {x, c, 0}, {0, c, x}, {0, x, c}, {x, 0, c}, {c, 0, x}};
    fan::color r = sectors[(int)(h * 6.f) % 6];
    return fan::color(r.r + m, r.g + m, r.b + m, 1.f);
  }
  static fan::color to_display(fan::color c) {
    return fan::color(std::pow(c.r, 1.f / 2.2f), std::pow(c.g, 1.f / 2.2f), std::pow(c.b, 1.f / 2.2f), c.a);
  }
  fan::color background_display() const {
    fan::color b = to_display(theme.background);
    f32_t max = std::max({b.r, b.g, b.b}), min = std::min({b.r, b.g, b.b}), d = max - min, h = 0;
    if (d > 0) {
      h = max == b.r ? std::fmod((b.g - b.b) / d, 6.f) : max == b.g ? (b.b - b.r) / d + 2.f : (b.r - b.g) / d + 4.f;
      h /= 6.f;
    }
    return hsv_to_rgb(h, max > 0 ? d / max : 0, theme.background_brightness);
  }
  void apply_theme() {
    const fan::color& A = theme.accent;
    fan::color shown = background_display();
    engine.get_clear_color() = shown;
    fan::color bg(std::pow(shown.r, 2.2f), std::pow(shown.g, 2.2f), std::pow(shown.b, 2.2f), 1.f);
    f32_t opacity = theme.panel_opacity;
    auto toward_white = [&](f32_t amount, f32_t alpha) {
      return fan::color(A.r + (1.f - A.r) * amount, A.g + (1.f - A.g) * amount, A.b + (1.f - A.b) * amount, alpha);
    };
    auto scaled = [](fan::color c, f32_t s, f32_t a) { return fan::color(c.r * s, c.g * s, c.b * s, a); };
    fan::color field(bg.r * 3.f + A.r * 0.01f, bg.g * 3.f + A.g * 0.01f, bg.b * 3.f + A.b * 0.01f, opacity);
    fan::color field_dim(field.r, field.g, field.b, std::max(opacity - 0.12f, 0.2f));
    fan::color blue_dim = scaled(A, 0.2f, 1.f), blue = scaled(A, 0.38f, 1.f);
    fan::color line(bg.r * 3.f + 0.02f, bg.g * 3.f + 0.02f, bg.b * 3.f + 0.02f, 1.f);
    std::pair<gui::col_t, fan::color> colors[] = {
      {gui::col_window_bg, scaled(bg, 2.f, 0.97f)},
      {gui::col_frame_bg, field},
      {gui::col_frame_bg_hovered, scaled(field, 2.5f, std::min(opacity + 0.08f, 1.f))},
      {gui::col_frame_bg_active, blue_dim},
      {gui::col_button, scaled(A, 0.1f, std::min(opacity + 0.03f, 1.f))},
      {gui::col_button_hovered, blue_dim},
      {gui::col_button_active, blue},
      {gui::col_header, blue_dim},
      {gui::col_header_hovered, blue},
      {gui::col_header_active, scaled(A, 0.5f, 1.f)},
      {gui::col_check_mark, A},
      {gui::col_tab, field_dim},
      {gui::col_tab_hovered, blue_dim},
      {gui::col_tab_selected, blue},
      {gui::col_tab_selected_overline, A},
      {gui::col_border, toward_white(0.28f, 0.22f)},
      {gui::col_child_bg, fan::color(0.f, 0.f, 0.f, 0.f)},
      {gui::col_separator, line},
      {gui::col_popup_bg, scaled(bg, 2.f, 0.94f)},
      {gui::col_modal_window_dim_bg, fan::color(0.f, 0.f, 0.f, 0.5f)},
      {gui::col_scrollbar_bg, fan::color(0.f, 0.f, 0.f, 0.f)},
      {gui::col_scrollbar_grab, scaled(blue_dim, 0.9f, 0.8f)},
      {gui::col_scrollbar_grab_hovered, blue_dim},
      {gui::col_scrollbar_grab_active, blue},
      {gui::col_title_bg, scaled(bg, 1.6f, 1.f)},
      {gui::col_title_bg_active, scaled(bg, 2.2f, 1.f)},
      {gui::col_text_selected_bg, fan::color(A.r, A.g, A.b, 0.35f)},
      {gui::col_nav_cursor, A},
    };
    auto& style = gui::get_style();
    for (auto& [index, value] : colors) {
      style.Colors[index] = to_display(value);
    }
    fan::color panel = fan::color(field.r * 0.6f, field.g * 0.6f, field.b * 0.6f, opacity * 0.6f);
    panel_color = to_display(panel);
    accent_color = to_display(A);
    style.FrameRounding = 5.f;
    style.ChildRounding = 8.f;
    style.PopupRounding = 8.f;
    style.GrabRounding = 9.f;
    style.TabRounding = 5.f;
    style.ScrollbarRounding = 6.f;
    style.WindowBorderSize = 0.f;
  }

  void send(const fan::json& message) {
    ecps_ws_send(message.dump().c_str());
  }
  void connect() {
    status = status_e::connecting;
    ecps_ws_open();
  }
  void fresh_session() {
    watch_stop();
    current.reset();
    streamers.clear();
    chat.clear();
    connect();
  }
  void join(std::uint16_t id, const std::string& password = {}) {
    error.clear();
    auto it = std::ranges::find(channels, id, &channel_t::id);
    if (it != channels.end() && it->locked && password.empty() && it->host != session_id) {
      lock_prompt = id;
      lock_password.clear();
      lock_message.clear();
      return;
    }
    if (current) {
      pending_join = {id, password};
      fresh_session();
    }
    else {
      send({{"t", "join"}, {"channel", (int)id}, {"password", password}});
    }
  }
  void watch(std::optional<std::uint32_t> source) {
    if (source == watched) {
      return;
    }
    watch_stop();
    watched = source;
    if (source) {
      send({{"t", "watch"}, {"source", (std::int64_t)*source}});
    }
  }
  void watch_stop() {
    watched.reset();
    ecps_video_reset();
  }
  void pick_watched() {
    std::vector<std::uint32_t> others;
    std::ranges::copy_if(streamers, std::back_inserter(others), [&](std::uint32_t id) { return id != session_id; });
    if (watched && std::ranges::contains(others, *watched)) {
      return;
    }
    watch(others.empty() ? std::nullopt : std::optional(others.front()));
  }
  std::string user_name(std::uint32_t id) {
    if (current) {
      for (auto& u : users[*current]) {
        if (u.session_id == id) {
          return u.name.empty() ? "user " + std::to_string(id) : u.name;
        }
      }
    }
    return "user " + std::to_string(id);
  }

  void on_open() {
    send({{"t", "hello"}, {"password", gateway_password}});
  }
  void on_close() {
    watch_stop();
    current.reset();
    if (status == status_e::denied) {
      return;
    }
    status = status_e::offline;
    reconnect_at = engine.time + retry;
    retry = std::min(retry * 2.0, 8.0);
  }
  void on_text(const char* text) {
    fan::json m = fan::json::parse(text);
    std::string t = m.value("t", std::string());
    if (t == "ready") {
      status = status_e::online;
      retry = 0.5;
      session_id = m["sessionId"].get<std::uint32_t>();
      if (!name_input.empty()) {
        send({{"t", "name"}, {"name", name_input}});
      }
      if (pending_join) {
        send({{"t", "join"}, {"channel", (int)pending_join->first}, {"password", pending_join->second}});
        pending_join.reset();
      }
    }
    else if (t == "denied") {
      status = status_e::denied;
      password_prompt = true;
    }
    else if (t == "channels") {
      channels.clear();
      for (std::size_t i = 0; i < m["channels"].size(); ++i) {
        fan::json c = m["channels"][i];
        channels.push_back({(std::uint16_t)c["id"].get<int>(), c["users"].get<std::uint32_t>(), c["name"].get<std::string>(),
          c["locked"].get<bool>(), c["hostSessionId"].get<std::uint32_t>()});
      }
    }
    else if (t == "users") {
      auto& list = users[(std::uint16_t)m["channel"].get<int>()];
      list.clear();
      for (std::size_t i = 0; i < m["users"].size(); ++i) {
        fan::json u = m["users"][i];
        list.push_back({u["sessionId"].get<std::uint32_t>(), u["name"].get<std::string>(), u["isHost"].get<bool>()});
      }
    }
    else if (t == "joined" || t == "created") {
      current = (std::uint16_t)m["channel"].get<int>();
      selected = current;
      streamers.clear();
      chat.clear();
      watch_stop();
      auto it = std::ranges::find(channels, *current, &channel_t::id);
      if (t == "joined" && it != channels.end() && it->host != 0xffffffff && it->host != session_id) {
        watch(it->host);
      }
    }
    else if (t == "streamers") {
      if (current && m["channel"].get<int>() == *current) {
        streamers.clear();
        for (std::size_t i = 0; i < m["streamers"].size(); ++i) {
          streamers.push_back(m["streamers"][i].get<std::uint32_t>());
        }
        pick_watched();
      }
    }
    else if (t == "kicked") {
      watch_stop();
      current.reset();
      error = "the host stopped sharing";
    }
    else if (t == "name") {
      my_name = m["name"].get<std::string>();
      std::string result = m["result"].get<std::string>();
      name_note = result == "ok" ? "" : result == "taken" ? "That name is taken" : result == "tooFast" ?
        "Wait a moment before changing the name again" : "That name can not be used";
    }
    else if (t == "chat") {
      chat.push_back({m["from"].get<std::uint32_t>(), m["name"].get<std::string>(), m["text"].get<std::string>()});
      chat_scroll = true;
    }
    else if (t == "channelError") {
      std::string reason = m["reason"].get<std::string>();
      if (reason == "passwordRequired" || reason == "wrongPassword") {
        lock_prompt = (std::uint16_t)m["channel"].get<int>();
        lock_password.clear();
        lock_message = reason == "wrongPassword" ? "Wrong password" : "This channel has a password";
      }
      else {
        error = "could not enter that channel";
      }
    }
    else if (t == "closed" || t == "error") {
      error = m.value(t == "closed" ? "reason" : "message", std::string());
    }
  }

  void render_top_bar(f32_t height) {
    gui::begin_child("##top_bar", fan::vec2(0, height), 0, gui::window_flags_no_scrollbar);
    gui::text(fan::color(1, 1, 1, 1), "ecps");
    gui::same_line();
    static constexpr const char* labels[] = {"connecting", "online", "offline", "password needed"};
    fan::color dot = status == status_e::online ? fan::color(0.3f, 0.85f, 0.4f, 1.f) : fan::color(0.9f, 0.6f, 0.2f, 1.f);
    gui::text(dot, labels[(int)status]);
    gui::same_line();
    f32_t width = 220.f;
    gui::set_cursor_pos_x(std::max(gui::get_cursor_pos_x(), gui::get_window_size().x - width - gui::calc_button_width("Set") -
      gui::get_style().ItemSpacing.x * 2.f - gui::get_style().WindowPadding.x));
    gui::set_next_item_width(width);
    bool enter = gui::input_text("##name", &name_input, gui::input_text_flags_enter_returns_true);
    gui::same_line();
    if ((gui::button("Set") || enter) && status == status_e::online) {
      name_note.clear();
      send({{"t", "name"}, {"name", name_input}});
    }
    if (!error.empty() || !name_note.empty()) {
      gui::text(fan::color(1.f, 0.45f, 0.4f, 1.f), error.empty() ? name_note : error);
    }
    gui::end_child();
  }
  void render_channels(fan::vec2 size) {
    gui::push_style_color(gui::col_child_bg, panel_color);
    gui::begin_child("##channels", size, gui::child_flags_borders);
    if (current) {
      auto it = std::ranges::find(channels, *current, &channel_t::id);
      gui::text(accent_color, it != channels.end() ? it->name : "channel " + std::to_string(*current));
      gui::same_line();
      gui::set_cursor_pos_x(gui::get_window_size().x - gui::calc_button_width("Leave") - gui::get_style().WindowPadding.x);
      if (gui::button("Leave")) {
        error.clear();
        fresh_session();
      }
      gui::separator();
      gui::text_disabled("Users");
      for (auto& u : users[*current]) {
        bool me = u.session_id == session_id;
        bool streaming = std::ranges::contains(streamers, u.session_id);
        std::string name = me && !my_name.empty() ? my_name : u.name;
        std::string label = (name.empty() ? "user " + std::to_string(u.session_id) : name) + (me ? " (you)" : "") +
          (u.is_host ? "  host" : "") + "##" + std::to_string(u.session_id);
        if (gui::selectable(label, watched == u.session_id) && streaming && !me) {
          watch(u.session_id);
        }
        if (streaming) {
          gui::same_line();
          gui::text(fan::color(0.3f, 0.85f, 0.4f, 1.f), "live");
        }
      }
    }
    else {
      gui::set_next_item_width(-1);
      gui::input_text("##search", &search);
      gui::spacing();
      for (auto& c : channels) {
        std::string lower_name = c.name, lower_search = search;
        auto lower = [](char c) { return (char)std::tolower((unsigned char)c); };
        std::ranges::transform(lower_name, lower_name.begin(), lower);
        std::ranges::transform(lower_search, lower_search.begin(), lower);
        if (!search.empty() && !lower_name.contains(lower_search)) {
          continue;
        }
        std::uint32_t watching = c.users - (c.host != 0xffffffff ? std::min(c.users, 1u) : 0);
        std::string label = c.name + (c.locked ? "  [locked]" : "") + "##" + std::to_string(c.id);
        if (gui::selectable(label, selected == c.id, gui::selectable_flags_allow_double_click)) {
          selected = c.id;
          if (gui::is_mouse_double_clicked()) {
            join(c.id);
          }
        }
        std::string count = std::to_string(watching) + " watching";
        gui::same_line();
        gui::set_cursor_pos_x(gui::get_window_size().x - gui::calc_text_size(count).x - gui::get_style().WindowPadding.x);
        gui::text_disabled(count);
      }
      if (channels.empty()) {
        gui::text_disabled(status == status_e::online ? "No channels yet" : "Not connected");
      }
      if (selected && status == status_e::online) {
        gui::spacing();
        if (gui::button("Join", fan::vec2(-1, 0))) {
          join(*selected);
        }
      }
    }
    gui::end_child();
    gui::pop_style_color();
  }
  void render_stream(fan::vec2 size) {
    gui::push_style_color(gui::col_child_bg, fan::color(0, 0, 0, 1));
    gui::begin_child("##stream", size, gui::child_flags_borders, gui::window_flags_no_scrollbar);
    fan::vec2 avail = gui::get_content_region_avail();
    fan::vec2 at = gui::get_cursor_screen_pos();
    std::int32_t video_size[2] = {};
    int view = ecps_video_update((int)(std::uintptr_t)engine.device, video_size);
    std::string_view note;
    if (!ecps_video_supported()) {
      note = "This browser can't decode video (needs WebCodecs, on https or localhost)";
    }
    else if (!current) {
      note = "Join a channel to watch";
    }
    else if (!watched) {
      note = "Nobody is sharing";
    }
    else if (!view) {
      note = "Waiting for the stream";
    }
    if (note.empty()) {
      fan::vec2 video(video_size[0], video_size[1]);
      f32_t scale = std::min(avail.x / video.x, avail.y / video.y);
      fan::vec2 shown = video * scale;
      gui::set_cursor_screen_pos(at + (avail - shown) / 2.f);
      gui::image((gui::texture_id_t)view, shown);
    }
    else {
      gui::set_cursor_screen_pos(at + (avail - gui::calc_text_size(note)) / 2.f);
      gui::text_disabled(note);
    }
    gui::end_child();
    gui::pop_style_color();
  }
  void render_chat(fan::vec2 size) {
    gui::push_style_color(gui::col_child_bg, panel_color);
    gui::begin_child("##chat", size, gui::child_flags_borders);
    f32_t input_height = gui::get_frame_height() + gui::get_style().ItemSpacing.y;
    gui::begin_child("##messages", fan::vec2(0, -input_height));
    for (auto& c : chat) {
      gui::text(c.from == session_id ? fan::color(0.6f, 0.6f, 0.66f, 1.f) : accent_color, c.name.empty() ? user_name(c.from) : c.name);
      gui::text_wrapped(c.text);
      gui::spacing();
    }
    if (chat_scroll) {
      gui::set_scroll_here_y();
      chat_scroll = false;
    }
    gui::end_child();
    gui::set_next_item_width(-gui::calc_button_width("Send") - gui::get_style().ItemSpacing.x);
    bool enter = gui::input_text("##chat_input", &chat_input, gui::input_text_flags_enter_returns_true);
    gui::same_line();
    if ((gui::button("Send") || enter) && !chat_input.empty()) {
      send({{"t", "chat"}, {"text", chat_input}});
      chat_input.clear();
      gui::set_keyboard_focus_here(-1);
    }
    gui::end_child();
    gui::pop_style_color();
  }
  bool password_popup(const char* id, std::string_view message, std::string* text) {
    bool appearing = !gui::is_popup_open(id);
    if (appearing) {
      gui::open_popup(id);
    }
    bool done = false;
    gui::set_next_window_pos(engine.viewport_get_size() / 2.f, 0, fan::vec2(0.5f, 0.5f));
    if (gui::begin_popup_modal(id, gui::window_flags_always_auto_resize | gui::window_flags_no_move)) {
      if (!message.empty()) {
        gui::text_disabled(message);
      }
      if (appearing) {
        gui::set_keyboard_focus_here();
      }
      gui::set_next_item_width(260.f);
      done = gui::input_text("##password", text, gui::input_text_flags_enter_returns_true | gui::input_text_flags_password);
      done |= gui::button("OK", fan::vec2(125, 0));
      gui::same_line();
      if (gui::button("Cancel", fan::vec2(125, 0))) {
        cancelled = true;
        gui::close_current_popup();
      }
      if (done) {
        gui::close_current_popup();
      }
      gui::end_popup();
    }
    return done;
  }
  void render() {
    if (status == status_e::offline && engine.time >= reconnect_at) {
      connect();
    }
    fan::vec2 vs = engine.viewport_get_size();
    gui::set_next_window_pos(0);
    gui::set_next_window_size(vs);
    gui::push_style_var(gui::style_var_window_padding, fan::vec2(10, 10));
    gui::begin("##ecps", nullptr, gui::window_flags_no_decoration | gui::window_flags_no_saved_settings |
      gui::window_flags_no_bring_to_front_on_focus | gui::window_flags_no_background);
    gui::pop_style_var();
    f32_t top = gui::get_frame_height() * (error.empty() && name_note.empty() ? 1.f : 2.f) + gui::get_style().WindowPadding.y * 2.f;
    render_top_bar(top);
    fan::vec2 avail = gui::get_content_region_avail();
    f32_t spacing = gui::get_style().ItemSpacing.x;
    f32_t side = std::clamp(avail.x * 0.22f, 220.f, 340.f);
    bool narrow = avail.x < 760.f;
    f32_t chat_width = current && !narrow ? side : 0.f;
    render_channels(fan::vec2(side, avail.y));
    gui::same_line();
    render_stream(fan::vec2(avail.x - side - spacing - (chat_width ? chat_width + spacing : 0.f), avail.y));
    if (chat_width) {
      gui::same_line();
      render_chat(fan::vec2(chat_width, avail.y));
    }
    if (password_prompt && password_popup("Gateway password", "This page has a password", &gateway_password)) {
      password_prompt = false;
      connect();
    }
    if (lock_prompt && password_popup("Channel password", lock_message, &lock_password)) {
      join(*lock_prompt, lock_password);
      lock_prompt.reset();
    }
    if (cancelled) {
      cancelled = false;
      password_prompt = false;
      lock_prompt.reset();
    }
    gui::end();
  }

  engine_t engine;
  theme_t theme;
  fan::color panel_color;
  fan::color accent_color;
  status_e status = status_e::connecting;
  f64_t reconnect_at = 0;
  f64_t retry = 0.5;
  std::uint32_t session_id = 0;
  std::string gateway_password;
  bool password_prompt = false;
  std::vector<channel_t> channels;
  std::unordered_map<std::uint16_t, std::vector<user_t>> users;
  std::vector<std::uint32_t> streamers;
  std::optional<std::uint16_t> current;
  std::optional<std::uint16_t> selected;
  std::optional<std::uint32_t> watched;
  std::optional<std::pair<std::uint16_t, std::string>> pending_join;
  std::optional<std::uint16_t> lock_prompt;
  std::string lock_password;
  std::string lock_message;
  bool cancelled = false;
  std::vector<chat_t> chat;
  std::string chat_input;
  bool chat_scroll = false;
  std::string search;
  std::string name_input;
  std::string my_name;
  std::string name_note;
  std::string error;
};

static ecps_web_t* app = nullptr;

extern "C" {
  EMSCRIPTEN_KEEPALIVE void ecps_on_open() { app->on_open(); }
  EMSCRIPTEN_KEEPALIVE void ecps_on_close() { app->on_close(); }
  EMSCRIPTEN_KEEPALIVE void ecps_on_text(const char* text) { app->on_text(text); }
}

int main() {
  ecps_web_t ecps;
  app = &ecps;
  ecps.apply_theme();
  ecps.connect();
  ecps.engine.loop([&] {
    ecps.render();
  });
}