#include <emscripten.h>

import std;
import fan;
import fan.types.json;

using namespace fan::graphics;

extern "C" {
  void ecps_ws_open();
  void ecps_ws_send(const char* text);
  char* ecps_js(const char* cmd, const char* arg);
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
    std::uint32_t id = 0;
    std::uint32_t from = 0;
    std::string name;
    std::string text;
    std::int64_t time = 0;
  };
  struct transfer_t {
    std::int64_t handle = 0;
    bool outgoing = false;
    std::uint32_t peer = 0;
    std::string name;
    f64_t size = 0, transferred = 0;
    std::string state, status;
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

  // ---- bridge.js: sharing, the stream's sound, files, fullscreen ----
  static fan::json js(const char* cmd, const fan::json& arg = fan::json()) {
    std::string a = arg.is_null() ? std::string() : arg.dump();
    char* out = ecps_js(cmd, a.empty() ? nullptr : a.c_str());
    fan::json result = fan::json::parse(out);
    std::free(out);
    return result;
  }
  void read_bridge() {
    bridge = js("state");
    if (bridge.is_null()) {
      return;
    }
    sharing = bridge["sharing"].get<bool>();
    muted = bridge["muted"].get<bool>();
    share_audio = bridge["shareAudio"].get<bool>();
    std::string e = bridge["error"].get<std::string>();
    if (!e.empty()) {
      error = e;
    }
    transfers.clear();
    fan::json list = bridge["transfers"];
    for (std::size_t i = 0; i < list.size(); ++i) {
      fan::json t = list[i];
      transfers.push_back({t["handle"].get<std::int64_t>(), t["outgoing"].get<bool>(), (std::uint32_t)t["peer"].get<std::int64_t>(),
        t["name"].get<std::string>(), t["size"].get<f64_t>(), t["transferred"].get<f64_t>(), t["state"].get<std::string>(),
        t["status"].get<std::string>()});
    }
  }
  bool bridge_flag(const char* name) {
    return !bridge.is_null() && bridge[name].get<bool>();
  }

  void send(const fan::json& message) {
    ecps_ws_send(message.dump().c_str());
  }
  void connect() {
    status = status_e::connecting;
    ecps_ws_open();
  }
  // the server can't leave a channel yet, a new session does the same thing
  void fresh_session() {
    js("leave");
    watch_stop();
    current.reset();
    streamers.clear();
    reset_extras();
    connect();
  }
  void reset_extras() {
    chat.clear();
    chat_ready = false;
    chat_input.clear();
    chat_editing.reset();
    chat_reply.reset();
    draw_ready = false;
    pen_on = false;
    pen_line.reset();
    strokes.clear();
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
  void new_channel() {
    error.clear();
    if (current) {
      pending_create = true;
      fresh_session();
    }
    else {
      send({{"t", "share"}});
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
      js("watch", true);
    }
  }
  void watch_stop() {
    if (watched) {
      js("watch", false);
    }
    watched.reset();
    pen_line.reset();
    zoom = 1.f;
    pan = 0;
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
    if (id == session_id && !my_name.empty()) {
      return my_name;
    }
    if (current) {
      for (auto& u : users[*current]) {
        if (u.session_id == id) {
          return u.name.empty() ? "user " + std::to_string(id) : u.name;
        }
      }
    }
    return "user " + std::to_string(id);
  }
  const channel_t* current_channel() const {
    if (!current) {
      return nullptr;
    }
    auto it = std::ranges::find(channels, *current, &channel_t::id);
    return it == channels.end() ? nullptr : &*it;
  }
  bool is_host() const {
    auto* c = current_channel();
    return c && c->host == session_id;
  }

  void on_open() {
    send({{"t", "hello"}, {"password", gateway_password}});
  }
  void on_close() {
    watch_stop();
    current.reset();
    reset_extras();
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
      if (pending_create) {
        pending_create = false;
        send({{"t", "share"}});
      }
      else if (pending_join) {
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
      watch_stop();
      reset_extras();
      tab = 0;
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
      reset_extras();
      error = "the host stopped sharing";
    }
    else if (t == "name") {
      my_name = m["name"].get<std::string>();
      std::string result = m["result"].get<std::string>();
      name_note = result == "ok" ? "" : result == "taken" ? "That name is taken" : result == "tooFast" ?
        "Wait a moment before changing the name again" : "That name can not be used";
    }
    else if (t == "chatReady") {
      chat_ready = true;
    }
    else if (t == "chat") {
      on_chat(m);
    }
    else if (t == "drawReady") {
      draw_ready = true;
    }
    else if (t == "draw") {
      std::vector<fan::vec2> points;
      fan::json p = m["points"];
      for (std::size_t i = 0; i + 1 < p.size(); i += 2) {
        points.push_back(fan::vec2(p[i].get<f64_t>(), p[i + 1].get<f64_t>()));
      }
      add_piece((std::uint32_t)m["from"].get<std::int64_t>(), (std::uint32_t)m["source"].get<std::int64_t>(),
        (std::uint32_t)m["stroke"].get<std::int64_t>(), (std::uint32_t)m["color"].get<std::int64_t>(),
        m["width"].get<f64_t>(), m["flags"].get<int>(), std::move(points));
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

  // ---- chat ----
  // a message the client has gets its text replaced, an empty one is a delete. The list stays in id order
  void on_chat(const fan::json& m) {
    chat_t c;
    c.id = (std::uint32_t)m["id"].get<std::int64_t>();
    c.from = (std::uint32_t)m["from"].get<std::int64_t>();
    c.name = m["name"].get<std::string>();
    c.text = m["text"].get<std::string>();
    c.time = m["time"].get<std::int64_t>();
    auto it = std::ranges::find(chat, c.id, &chat_t::id);
    if (c.text.empty()) {
      if (it != chat.end()) {
        chat.erase(it);
      }
      return;
    }
    if (it != chat.end()) {
      *it = std::move(c);
      return;
    }
    auto at = std::ranges::upper_bound(chat, c.id, {}, &chat_t::id);
    chat.insert(at, std::move(c));
    chat_scroll = true;
  }
  struct chat_tag_t {
    enum { none, reply, pin, unpin } kind = none;
    std::uint32_t id = 0;
    std::string name, quote, body;
  };
  // "[reply #12 name] quote" on the first line, "[pin #12] quote", "[unpin #12]": the same tags the app writes
  static chat_tag_t chat_tag(const std::string& text) {
    chat_tag_t tag;
    tag.body = text;
    std::size_t nl = text.find('\n');
    std::string line = text.substr(0, nl);
    auto number = [&](std::size_t at, std::size_t& end) {
      end = at;
      while (end < line.size() && std::isdigit((unsigned char)line[end])) {
        ++end;
      }
      return end > at ? (std::uint32_t)std::stoul(line.substr(at, end - at)) : 0u;
    };
    auto rest = [&](std::size_t at) {
      return at < line.size() ? line.substr(line[at] == ' ' ? at + 1 : at) : std::string();
    };
    std::size_t end;
    if (line.starts_with("[reply #") && nl != std::string::npos) {
      std::uint32_t id = number(8, end);
      std::size_t close = line.find(']', end);
      if (id && end < line.size() && line[end] == ' ' && close != std::string::npos) {
        tag = {chat_tag_t::reply, id, line.substr(end + 1, close - end - 1), rest(close + 1), text.substr(nl + 1)};
      }
    }
    else if (line.starts_with("[pin #")) {
      std::uint32_t id = number(6, end);
      if (id && end < line.size() && line[end] == ']') {
        tag = {chat_tag_t::pin, id, {}, rest(end + 1), {}};
      }
    }
    else if (line.starts_with("[unpin #")) {
      std::uint32_t id = number(8, end);
      if (id && end < line.size() && line[end] == ']') {
        tag = {chat_tag_t::unpin, id, {}, {}, {}};
      }
    }
    return tag;
  }
  // the first words of a message, on one line
  static std::string snippet(const std::string& text) {
    std::string one;
    for (char c : text) {
      bool space = std::isspace((unsigned char)c);
      if (space && (one.empty() || one.back() == ' ')) {
        continue;
      }
      one += space ? ' ' : c;
    }
    while (!one.empty() && one.back() == ' ') {
      one.pop_back();
    }
    if (one.size() > 60) {
      std::size_t n = 57;
      while (n && (one[n] & 0xc0) == 0x80) {
        --n;
      }
      one = one.substr(0, n) + "...";
    }
    return one;
  }
  static std::string chat_time(std::int64_t seconds) {
    std::time_t t = (std::time_t)seconds, now = std::time(nullptr);
    std::tm when = *std::localtime(&t);
    std::tm today = *std::localtime(&now);
    char out[32];
    bool same_day = when.tm_year == today.tm_year && when.tm_yday == today.tm_yday;
    std::strftime(out, sizeof(out), same_day ? "%H:%M" : "%d.%m.%Y %H:%M", &when);
    return out;
  }
  static std::string first_link(const std::string& text) {
    std::size_t at = text.find("http");
    while (at != std::string::npos) {
      if (text.compare(at, 7, "http://") == 0 || text.compare(at, 8, "https://") == 0) {
        std::size_t end = at;
        while (end < text.size() && !std::isspace((unsigned char)text[end]) && text[end] != '<' && text[end] != '>' && text[end] != '"') {
          ++end;
        }
        while (end > at && std::string_view(".,;:!?)]'").contains(text[end - 1])) {
          --end;
        }
        return text.substr(at, end - at);
      }
      at = text.find("http", at + 4);
    }
    return {};
  }
  void submit_chat() {
    std::string text = chat_input;
    while (!text.empty() && std::isspace((unsigned char)text.back())) {
      text.pop_back();
    }
    if (text.empty() || !chat_ready) {
      return;
    }
    if (chat_editing) {
      // a reply keeps its first line, only what was written under it changes
      send({{"t", "chatChange"}, {"id", (std::int64_t)chat_editing->first}, {"text", chat_editing->second + text}});
      chat_editing.reset();
    }
    else if (chat_reply) {
      send({{"t", "chat"}, {"text", "[reply #" + std::to_string(chat_reply->id) + " " + chat_reply->name + "] " + chat_reply->quote + "\n" + text}});
      chat_reply.reset();
    }
    else {
      send({{"t", "chat"}, {"text", text}});
    }
    chat_input.clear();
  }

  // ---- drawing on the stream ----
  // The lines go to everyone watching that screen and to the one sharing it, and fade a few seconds after they were
  // drawn, like in the app. Points run 0..1 across the picture
  static constexpr std::uint32_t pen_colors[] = {0xff4040ff, 0xff30d8ff, 0xff50d040, 0xffff9040, 0xffffffff, 0xff000000};
  static constexpr f32_t pen_width = 5; // pixels on a screen 1080 high
  static constexpr f64_t draw_keep = 6.0, draw_fade = 1.5;
  static constexpr int draw_end = 1, draw_clear = 2;
  static constexpr std::size_t draw_points_max = 32;

  void add_piece(std::uint32_t from, std::uint32_t source, std::uint32_t stroke, std::uint32_t color, f64_t width, int flags,
    std::vector<fan::vec2> points) {
    if (flags & draw_clear) {
      std::erase_if(strokes, [&](auto& s) { return s.second.source == source; });
      return;
    }
    if (points.empty()) {
      return;
    }
    auto key = std::make_tuple(from, source, stroke);
    auto it = strokes.find(key);
    if (it != strokes.end()) {
      it->second.parts.push_back(std::move(points));
      it->second.last = engine.time;
    }
    else {
      strokes[key] = {source, color, (f32_t)std::clamp(width, 1.0, 40.0), {std::move(points)}, engine.time};
      if (strokes.size() > 300) {
        strokes.erase(std::ranges::min_element(strokes, {}, [](auto& s) { return s.second.last; }));
      }
    }
  }
  void pen_send(bool end) {
    auto& line = *pen_line;
    if (line.pending.size() < (line.sent_any ? 2u : 1u)) {
      if (end && line.sent_any) {
        fan::json points = fan::json::array();
        points.push_back(fan::json((f64_t)line.pending.back().x));
        points.push_back(fan::json((f64_t)line.pending.back().y));
        send({{"t", "draw"}, {"source", (std::int64_t)line.source}, {"stroke", (std::int64_t)line.id}, {"color", (std::int64_t)line.color},
          {"width", (f64_t)pen_width}, {"flags", draw_end}, {"points", points}});
      }
      return;
    }
    std::vector<fan::vec2> piece(line.pending.begin(), line.pending.begin() + std::min(line.pending.size(), draw_points_max));
    fan::json points = fan::json::array();
    for (auto& p : piece) {
      points.push_back(fan::json((f64_t)p.x));
      points.push_back(fan::json((f64_t)p.y));
    }
    add_piece(session_id, line.source, line.id, line.color, pen_width, 0, piece);
    send({{"t", "draw"}, {"source", (std::int64_t)line.source}, {"stroke", (std::int64_t)line.id}, {"color", (std::int64_t)line.color},
      {"width", (f64_t)pen_width}, {"flags", end ? draw_end : 0}, {"points", points}});
    // the next piece starts where this one ended, so they join up
    line.pending = {piece.back()};
    line.sent_any = true;
    line.sent_at = engine.time;
  }
  void pen_clear() {
    if (!watched) {
      return;
    }
    pen_line.reset();
    add_piece(session_id, *watched, 0, 0, 0, draw_clear, {});
    send({{"t", "draw"}, {"source", (std::int64_t)*watched}, {"stroke", 0}, {"color", 0}, {"width", 1}, {"flags", draw_clear},
      {"points", fan::json::array()}});
  }
  void draw_strokes(fan::vec2 pos, fan::vec2 shown) {
    auto* list = gui::get_window_draw_list();
    f32_t scale = shown.y / 1080.f;
    auto put = [&](const std::vector<fan::vec2>& points, std::uint32_t color, f32_t width, f64_t alpha) {
      if (alpha <= 0 || points.empty()) {
        return;
      }
      std::uint32_t a = (std::uint32_t)(((color >> 24) & 0xff) * alpha);
      std::uint32_t col = (color & 0x00ffffffu) | (a << 24);
      f32_t thickness = std::max(1.5f, width * scale);
      fan::vec2 prev = pos + points[0] * shown;
      list->AddCircleFilled(prev, thickness * 0.5f, col);
      for (std::size_t i = 1; i < points.size(); ++i) {
        fan::vec2 p = pos + points[i] * shown;
        list->AddLine(prev, p, col, thickness);
        list->AddCircleFilled(p, thickness * 0.5f, col);
        prev = p;
      }
    };
    for (auto it = strokes.begin(); it != strokes.end();) {
      f64_t age = engine.time - it->second.last - draw_keep;
      if (age > draw_fade) {
        it = strokes.erase(it);
        continue;
      }
      if (watched && it->second.source == *watched) {
        for (auto& part : it->second.parts) {
          put(part, it->second.color, it->second.width, age <= 0 ? 1.0 : 1.0 - age / draw_fade);
        }
      }
      ++it;
    }
    if (pen_line) {
      put(pen_line->pending, pen_line->color, pen_width, 1.0);
    }
  }

  // ---- layout ----
  void render_top_bar(f32_t height) {
    gui::begin_child("##top_bar", fan::vec2(0, height), 0, gui::window_flags_no_scrollbar);
    gui::text(fan::color(1, 1, 1, 1), "ecps");
    gui::same_line();
    static constexpr const char* labels[] = {"connecting", "online", "offline", "password needed"};
    fan::color dot = status == status_e::online ? fan::color(0.3f, 0.85f, 0.4f, 1.f) : fan::color(0.9f, 0.6f, 0.2f, 1.f);
    gui::text(dot, labels[(int)status]);
    gui::same_line();
    f32_t width = 200.f;
    const char* full = bridge_flag("fullscreen") ? "Exit full screen" : "Full screen";
    gui::set_cursor_pos_x(std::max(gui::get_cursor_pos_x(), gui::get_window_size().x - width - gui::calc_button_width("Set") -
      gui::calc_button_width(full) - gui::get_style().ItemSpacing.x * 3.f - gui::get_style().WindowPadding.x));
    gui::set_next_item_width(width);
    bool enter = gui::input_text("##name", &name_input, gui::input_text_flags_enter_returns_true);
    if (name_input.empty() && !gui::is_item_active()) {
      gui::get_window_draw_list()->AddText(gui::get_item_rect_min() + fan::vec2(gui::get_style().FramePadding), 0x80ffffffu, "Your name");
    }
    gui::same_line();
    if ((gui::button("Set") || enter) && status == status_e::online) {
      name_note.clear();
      fan::json save = fan::json::array();
      save.push_back("name");
      save.push_back(name_input);
      js("save", save);
      send({{"t", "name"}, {"name", name_input}});
    }
    gui::same_line();
    if (gui::button(full)) {
      js("fullscreen");
    }
    if (!error.empty() || !name_note.empty()) {
      gui::text(fan::color(1.f, 0.45f, 0.4f, 1.f), error.empty() ? name_note : error);
    }
    gui::end_child();
  }
  void render_users() {
    for (auto& u : users[*current]) {
      bool me = u.session_id == session_id;
      bool streaming = std::ranges::contains(streamers, u.session_id);
      std::string label = user_name(u.session_id) + (me ? " (you)" : "") + (u.is_host ? "  host" : "") + "##" +
        std::to_string(u.session_id);
      f32_t button = me ? 0.f : gui::calc_button_width("File") + gui::get_style().ItemSpacing.x;
      if (gui::selectable(label, watched == u.session_id, 0, fan::vec2(gui::get_content_region_avail().x - button, 0)) &&
        streaming && !me) {
        watch(u.session_id);
      }
      if (streaming) {
        gui::same_line();
        gui::text(fan::color(0.3f, 0.85f, 0.4f, 1.f), "live");
      }
      if (!me) {
        gui::same_line();
        gui::set_cursor_pos_x(gui::get_window_size().x - gui::calc_button_width("File") - gui::get_style().WindowPadding.x);
        if (gui::button("File##" + std::to_string(u.session_id))) {
          js("sendFile", (std::int64_t)u.session_id);
        }
        if (gui::is_item_hovered()) {
          gui::set_tooltip("Send a file to " + user_name(u.session_id));
        }
      }
    }
  }
  static std::string format_bytes(f64_t bytes) {
    static constexpr const char* units[] = {"B", "KB", "MB", "GB", "TB"};
    int unit = 0;
    while (bytes >= 1024 && unit < 4) {
      bytes /= 1024;
      ++unit;
    }
    char out[32];
    std::snprintf(out, sizeof(out), unit ? "%.2f %s" : "%.0f %s", bytes, units[unit]);
    return out;
  }
  void render_files() {
    bool finished_any = false;
    for (auto& t : transfers) {
      std::string id = std::to_string(t.handle);
      bool finished = t.state == "done" || t.state == "declined" || t.state == "cancelled" || t.state == "failed";
      finished_any |= finished;
      gui::text(accent_color, t.name);
      gui::text_disabled((t.outgoing ? "to " : "from ") + user_name(t.peer) + ", " + format_bytes(t.size));
      if (t.state == "transferring" && t.size > 0) {
        gui::text_disabled(std::to_string((int)std::min(100.0, t.transferred * 100.0 / t.size)) + "%  " + format_bytes(t.transferred));
      }
      else if (!t.status.empty()) {
        gui::text_disabled(t.status);
      }
      if (!t.outgoing && t.state == "offered") {
        if (gui::button("Accept##" + id)) {
          js("accept", t.handle);
        }
        gui::same_line();
        if (gui::button("Decline##" + id)) {
          js("decline", t.handle);
        }
      }
      else if (!finished) {
        if (gui::button("Cancel##" + id)) {
          js("cancel", t.handle);
        }
      }
      gui::separator();
    }
    if (finished_any && gui::button("Clear finished")) {
      js("clearFiles");
    }
  }
  void render_manage() {
    auto* c = current_channel();
    gui::text_disabled("Name");
    gui::set_next_item_width(-gui::calc_button_width("Rename") - gui::get_style().ItemSpacing.x);
    bool enter = gui::input_text("##channel_name", &channel_name_input, gui::input_text_flags_enter_returns_true);
    gui::same_line();
    if ((gui::button("Rename") || enter) && !channel_name_input.empty()) {
      send({{"t", "rename"}, {"name", channel_name_input}});
      channel_name_input.clear();
    }
    gui::spacing();
    gui::text_disabled(c && c->locked ? "Password (set)" : "Password (none)");
    gui::set_next_item_width(-gui::calc_button_width("Set") - gui::get_style().ItemSpacing.x);
    enter = gui::input_text("##channel_password", &channel_password_input,
      gui::input_text_flags_enter_returns_true | gui::input_text_flags_password);
    gui::same_line();
    if ((gui::button("Set##password") || enter) && !channel_password_input.empty()) {
      send({{"t", "setPassword"}, {"channel", (int)*current}, {"password", channel_password_input}});
      channel_password_input.clear();
      password_note = "Password set";
    }
    if (c && c->locked && gui::button("Remove password")) {
      send({{"t", "setPassword"}, {"channel", (int)*current}, {"password", ""}});
      password_note = "Password removed";
    }
    if (!password_note.empty()) {
      gui::text_disabled(password_note);
    }
    gui::spacing();
    gui::separator();
    if (gui::button("Delete channel")) {
      ask("Delete this channel? Everyone in it is sent out of it.", [this] { send({{"t", "deleteChannel"}}); });
    }
  }
  void render_channels(fan::vec2 size) {
    gui::push_style_color(gui::col_child_bg, panel_color);
    gui::begin_child("##channels", size, gui::child_flags_borders);
    if (current) {
      auto* c = current_channel();
      gui::text(accent_color, c ? c->name : "channel " + std::to_string(*current));
      gui::same_line();
      gui::set_cursor_pos_x(gui::get_window_size().x - gui::calc_button_width("Leave") - gui::get_style().WindowPadding.x);
      if (gui::button("Leave")) {
        error.clear();
        fresh_session();
      }
      if (gui::begin_tab_bar("##channel_tabs")) {
        if (gui::begin_tab_item("Users")) {
          render_users();
          gui::end_tab_item();
        }
        std::string files = transfers.empty() ? "Files###files" : "Files (" + std::to_string(transfers.size()) + ")###files";
        if (gui::begin_tab_item(files)) {
          if (transfers.empty()) {
            gui::text_disabled("Files sent to you or by you show here. Send one with File next to a user.");
          }
          render_files();
          gui::end_tab_item();
        }
        if (is_host() && gui::begin_tab_item("Manage")) {
          render_manage();
          gui::end_tab_item();
        }
        gui::end_tab_bar();
      }
    }
    else {
      gui::set_next_item_width(-1);
      gui::input_text("##search", &search);
      if (search.empty() && !gui::is_item_active()) {
        gui::get_window_draw_list()->AddText(gui::get_item_rect_min() + fan::vec2(gui::get_style().FramePadding), 0x80ffffffu, "Search channels");
      }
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
      if (status == status_e::online) {
        gui::spacing();
        if (selected && gui::button("Join", fan::vec2(-1, 0))) {
          join(*selected);
        }
        if (gui::button("New channel", fan::vec2(-1, 0))) {
          new_channel();
        }
      }
    }
    gui::end_child();
    gui::pop_style_color();
  }
  void render_toolbar() {
    bool online = status == status_e::online;
    if (sharing) {
      gui::push_style_color(gui::col_button, fan::color(0.6f, 0.05f, 0.05f, 1.f));
      if (gui::button("Stop sharing")) {
        js("stopShare");
      }
      gui::pop_style_color();
    }
    else {
      gui::begin_disabled(!online || !(bridge_flag("canShare") || bridge_flag("canCamera")));
      gui::push_style_color(gui::col_button, fan::color(0.1f, 0.45f, 0.05f, 1.f));
      if (gui::button("Share")) {
        gui::open_popup("##share_menu");
      }
      gui::pop_style_color();
      gui::end_disabled();
    }
    if (gui::begin_popup("##share_menu")) {
      bool in_channel = current.has_value();
      if (bridge_flag("canShare") && gui::selectable("Screen or window")) {
        js("share", {{"camera", false}, {"inChannel", in_channel}});
      }
      if (bridge_flag("canCamera") && gui::selectable("Camera")) {
        js("share", {{"camera", true}, {"inChannel", in_channel}});
      }
      if (bridge_flag("canShareAudio")) {
        bool with_sound = share_audio;
        if (gui::checkbox("With sound", &with_sound)) {
          js("shareAudio", with_sound);
        }
      }
      gui::end_popup();
    }
    if (bridge_flag("canAudio")) {
      gui::same_line();
      if (gui::button(muted ? "Unmute" : "Mute")) {
        js("mute", !muted);
      }
    }
    bool can_draw = draw_ready && watched && *watched != session_id;
    if (!can_draw) {
      pen_on = false;
    }
    if (can_draw) {
      gui::same_line();
      if (pen_on) {
        gui::push_style_color(gui::col_button, accent_color);
      }
      if (gui::button("Pen")) {
        pen_on = !pen_on;
      }
      if (pen_on) {
        gui::pop_style_color();
      }
      if (gui::is_item_hovered()) {
        gui::set_tooltip("Draw on the screen, everyone watching it sees the lines");
      }
      if (pen_on) {
        for (int i = 0; i < (int)std::size(pen_colors); ++i) {
          gui::same_line();
          fan::vec2 at = gui::get_cursor_screen_pos();
          f32_t h = gui::get_frame_height();
          if (gui::invisible_button("##pen_color" + std::to_string(i), fan::vec2(h, h))) {
            pen_color = i;
          }
          auto* list = gui::get_window_draw_list();
          list->AddCircleFilled(at + h / 2.f, h * 0.36f, pen_colors[i]);
          list->AddCircle(at + h / 2.f, h * 0.42f, pen_color == i ? 0xffffffffu : 0x60ffffffu, 0, pen_color == i ? 2.f : 1.f);
        }
        gui::same_line();
        if (gui::button("Clear")) {
          pen_clear();
        }
      }
    }
    if (zoom > 1.f) {
      gui::same_line();
      if (gui::button("Reset zoom")) {
        zoom = 1.f;
        pan = 0;
      }
    }
    if (narrow && current) {
      gui::same_line();
      if (gui::button(show_chat ? "Stream" : "Chat")) {
        show_chat = !show_chat;
      }
    }
    if (watched) {
      std::string who = "watching " + user_name(*watched);
      gui::same_line();
      gui::set_cursor_pos_x(std::max(gui::get_cursor_pos_x(), gui::get_window_size().x - gui::calc_text_size(who).x -
        gui::get_style().WindowPadding.x));
      gui::text_disabled(who);
    }
  }
  void render_stream(fan::vec2 size) {
    gui::push_style_color(gui::col_child_bg, fan::color(0, 0, 0, 1));
    gui::begin_child("##stream", size, gui::child_flags_borders, gui::window_flags_no_scrollbar | gui::window_flags_no_scroll_with_mouse);
    render_toolbar();
    fan::vec2 avail = gui::get_content_region_avail();
    fan::vec2 at = gui::get_cursor_screen_pos();
    std::int32_t video_size[2] = {};
    int view = ecps_video_update((int)(std::uintptr_t)engine.device, video_size);
    std::string_view note;
    if (!ecps_video_supported()) {
      note = "This browser can't decode video (needs WebCodecs, on https or localhost)";
    }
    else if (!current) {
      note = "Join a channel to watch, or share to make one";
    }
    else if (!watched) {
      note = sharing ? "You are sharing, nobody else is" : "Nobody is sharing";
    }
    else if (!view) {
      note = "Waiting for the stream";
    }
    if (avail.x < 1 || avail.y < 1) {
      note = "";
      view = 0;
    }
    if (!note.empty() || !view) {
      gui::set_cursor_screen_pos(at + (avail - gui::calc_text_size(note)) / 2.f);
      gui::text_disabled(note);
      pen_line.reset();
    }
    else {
      fan::vec2 video(video_size[0], video_size[1]);
      f32_t fit = std::min(avail.x / video.x, avail.y / video.y);
      fan::vec2 shown = video * fit * zoom;
      // the picture always covers the view where it is bigger than it
      fan::vec2 limit = fan::vec2(std::max(0.f, (shown.x - avail.x) / 2.f), std::max(0.f, (shown.y - avail.y) / 2.f));
      pan = fan::vec2(std::clamp(pan.x, -limit.x, limit.x), std::clamp(pan.y, -limit.y, limit.y));
      fan::vec2 pos = at + (avail - shown) / 2.f + pan;
      auto* list = gui::get_window_draw_list();
      list->PushClipRect(at, at + avail, true);
      list->AddImage((gui::texture_id_t)view, pos, pos + shown);
      draw_strokes(pos, shown);
      list->PopClipRect();

      gui::set_cursor_screen_pos(at);
      gui::invisible_button("##view", avail);
      bool hovered = gui::is_item_hovered(), active = gui::is_item_active();
      auto& io = gui::get_io();
      fan::vec2 mouse = io.MousePos;
      fan::vec2 picture = (mouse - pos) / shown;
      if (hovered && io.MouseWheel != 0) {
        f32_t next = std::clamp(zoom * std::pow(1.15f, io.MouseWheel), 1.f, 8.f);
        fan::vec2 next_shown = video * fit * next;
        // the point under the mouse stays there
        pan = mouse - picture * next_shown - at - (avail - next_shown) / 2.f;
        zoom = next;
      }
      if (pen_on) {
        if (active && io.MouseClicked[0] && picture.x >= 0 && picture.x <= 1 && picture.y >= 0 && picture.y <= 1) {
          pen_line = pen_line_t{pen_next_id++, *watched, pen_colors[pen_color], {picture}, false, engine.time};
        }
        else if (pen_line && active) {
          fan::vec2 p(std::clamp(picture.x, 0.f, 1.f), std::clamp(picture.y, 0.f, 1.f));
          fan::vec2 d = (p - pen_line->pending.back()) * shown;
          if (d.x * d.x + d.y * d.y >= 4) {
            pen_line->pending.push_back(p);
          }
          if (pen_line->pending.size() >= draw_points_max || (pen_line->pending.size() >= 2 && engine.time - pen_line->sent_at > 0.04)) {
            pen_send(false);
          }
        }
        else if (pen_line) {
          pen_send(true);
          pen_line.reset();
        }
      }
      else {
        if (active && zoom > 1.f) {
          pan += fan::vec2(io.MouseDelta);
        }
        if (hovered && io.MouseDoubleClicked[0]) {
          if (zoom > 1.f) {
            zoom = 1.f;
            pan = 0;
          }
          else {
            js("fullscreen");
          }
        }
      }
    }
    gui::end_child();
    gui::pop_style_color();
  }
  void render_chat(fan::vec2 size) {
    gui::push_style_color(gui::col_child_bg, panel_color);
    gui::begin_child("##chat", size, gui::child_flags_borders);
    f32_t input_height = gui::get_frame_height() + gui::get_style().ItemSpacing.y;
    f32_t banner = chat_editing || chat_reply ? gui::get_frame_height() + gui::get_style().ItemSpacing.y : 0.f;
    gui::begin_child("##messages", fan::vec2(0, -input_height - banner));
    bool near_bottom = gui::get_scroll_y() >= gui::get_scroll_max_y() - 40.f;
    auto& io = gui::get_io();
    for (auto& c : chat) {
      chat_tag_t tag = chat_tag(c.text);
      std::string id = std::to_string(c.id);
      f32_t top = gui::get_cursor_screen_pos().y;
      bool mine = c.from == session_id;
      std::string name = c.name.empty() ? user_name(c.from) : c.name;
      if (tag.kind == chat_tag_t::pin || tag.kind == chat_tag_t::unpin) {
        gui::text_disabled(name + (tag.kind == chat_tag_t::pin ? " pinned: " + tag.quote : " unpinned a message"));
      }
      else {
        gui::text(mine ? fan::color(0.6f, 0.6f, 0.66f, 1.f) : accent_color, name);
        gui::same_line();
        gui::text_disabled(chat_time(c.time));
        if (tag.kind == chat_tag_t::reply) {
          gui::text_disabled("> " + tag.name + ": " + tag.quote);
        }
        gui::text_wrapped(tag.body);
      }
      f32_t bottom = gui::get_cursor_screen_pos().y;
      gui::spacing();
      fan::vec2 mouse = io.MousePos;
      if (gui::is_window_hovered() && mouse.y >= top && mouse.y < bottom && io.MouseClicked[1] && chat_ready) {
        chat_menu = c.id;
        gui::open_popup("##chat_menu");
      }
    }
    if (chat_scroll && near_bottom) {
      gui::set_scroll_here_y();
    }
    chat_scroll = false;
    if (gui::begin_popup("##chat_menu")) {
      auto it = std::ranges::find(chat, chat_menu, &chat_t::id);
      if (it == chat.end()) {
        gui::close_current_popup();
      }
      else {
        chat_t c = *it;
        chat_tag_t tag = chat_tag(c.text);
        bool mine = c.from == session_id;
        if (gui::selectable("Reply")) {
          chat_editing.reset();
          chat_reply = chat_reply_t{c.id, c.name.empty() ? user_name(c.from) : c.name, snippet(tag.body)};
        }
        if (tag.kind == chat_tag_t::none || tag.kind == chat_tag_t::reply) {
          if (gui::selectable("Pin")) {
            send({{"t", "chat"}, {"text", "[pin #" + std::to_string(c.id) + "] " + snippet(tag.body)}});
          }
        }
        if (tag.kind == chat_tag_t::pin && gui::selectable("Unpin")) {
          send({{"t", "chat"}, {"text", "[unpin #" + std::to_string(tag.id) + "]"}});
        }
        std::string link = first_link(tag.body);
        if (!link.empty() && gui::selectable("Open link")) {
          js("openLink", link);
        }
        if (mine && tag.kind != chat_tag_t::pin && tag.kind != chat_tag_t::unpin && gui::selectable("Edit")) {
          chat_reply.reset();
          chat_editing = std::make_pair(c.id, tag.kind == chat_tag_t::reply ? c.text.substr(0, c.text.find('\n') + 1) : std::string());
          chat_input = tag.body;
          chat_focus = true;
        }
        if (mine && gui::selectable("Delete")) {
          std::uint32_t target = c.id;
          ask("Delete this message?", [this, target] { send({{"t", "chatChange"}, {"id", (std::int64_t)target}, {"text", ""}}); });
        }
        gui::end_popup();
      }
    }
    gui::end_child();
    if (chat_editing || chat_reply) {
      gui::text_disabled(chat_editing ? std::string("Editing a message") : "Replying to " + chat_reply->name + ": " + chat_reply->quote);
      gui::same_line();
      if (gui::button("Cancel##chat")) {
        chat_editing.reset();
        chat_reply.reset();
        chat_input.clear();
      }
    }
    gui::begin_disabled(!chat_ready);
    gui::set_next_item_width(-gui::calc_button_width("Send") - gui::get_style().ItemSpacing.x);
    if (chat_focus) {
      gui::set_keyboard_focus_here();
      chat_focus = false;
    }
    bool enter = gui::input_text("##chat_input", &chat_input, gui::input_text_flags_enter_returns_true);
    if (chat_input.empty() && !gui::is_item_active()) {
      gui::get_window_draw_list()->AddText(gui::get_item_rect_min() + fan::vec2(gui::get_style().FramePadding), 0x80ffffffu,
        chat_ready ? "Message (right click a message for more)" : "Chat is not ready");
    }
    gui::same_line();
    if (gui::button("Send") || enter) {
      submit_chat();
      gui::set_keyboard_focus_here(-1);
    }
    gui::end_disabled();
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
  void ask(std::string text, std::function<void()> action) {
    confirm_text = std::move(text);
    confirm_action = std::move(action);
  }
  void confirm_popup() {
    if (!confirm_action) {
      return;
    }
    const char* id = "Are you sure?";
    if (!gui::is_popup_open(id)) {
      gui::open_popup(id);
    }
    gui::set_next_window_pos(engine.viewport_get_size() / 2.f, 0, fan::vec2(0.5f, 0.5f));
    if (gui::begin_popup_modal(id, gui::window_flags_always_auto_resize | gui::window_flags_no_move)) {
      gui::text(confirm_text);
      if (gui::button("Yes", fan::vec2(125, 0))) {
        auto action = std::move(confirm_action);
        confirm_action = nullptr;
        gui::close_current_popup();
        action();
      }
      gui::same_line();
      if (gui::button("No", fan::vec2(125, 0))) {
        confirm_action = nullptr;
        gui::close_current_popup();
      }
      gui::end_popup();
    }
  }
  void render() {
    if (status == status_e::offline && engine.time >= reconnect_at) {
      connect();
    }
    read_bridge();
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
    narrow = avail.x < 760.f;
    f32_t side = narrow ? std::clamp(avail.x * 0.34f, 160.f, 260.f) : std::clamp(avail.x * 0.22f, 220.f, 340.f);
    f32_t chat_width = current && !narrow ? side : 0.f;
    render_channels(fan::vec2(side, avail.y));
    gui::same_line();
    fan::vec2 middle(avail.x - side - spacing - (chat_width ? chat_width + spacing : 0.f), avail.y);
    if (narrow && current && show_chat) {
      render_chat(middle);
    }
    else {
      render_stream(middle);
    }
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
    confirm_popup();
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
  bool pending_create = false;
  std::optional<std::uint16_t> lock_prompt;
  std::string lock_password;
  std::string lock_message;
  bool cancelled = false;
  int tab = 0;
  bool narrow = false;
  bool show_chat = false;

  fan::json bridge;
  bool sharing = false;
  bool muted = false;
  bool share_audio = true;
  std::vector<transfer_t> transfers;

  std::vector<chat_t> chat;
  bool chat_ready = false;
  std::string chat_input;
  bool chat_scroll = false;
  bool chat_focus = false;
  std::uint32_t chat_menu = 0;
  // the message's id and the reply line it keeps
  std::optional<std::pair<std::uint32_t, std::string>> chat_editing;
  struct chat_reply_t {
    std::uint32_t id;
    std::string name, quote;
  };
  std::optional<chat_reply_t> chat_reply;

  struct stroke_t {
    std::uint32_t source = 0;
    std::uint32_t color = 0;
    f32_t width = 1;
    std::vector<std::vector<fan::vec2>> parts;
    f64_t last = 0;
  };
  struct pen_line_t {
    std::uint32_t id;
    std::uint32_t source;
    std::uint32_t color;
    std::vector<fan::vec2> pending;
    bool sent_any;
    f64_t sent_at;
  };
  bool draw_ready = false;
  bool pen_on = false;
  int pen_color = 0;
  std::uint32_t pen_next_id = 1;
  std::optional<pen_line_t> pen_line;
  std::map<std::tuple<std::uint32_t, std::uint32_t, std::uint32_t>, stroke_t> strokes;
  f32_t zoom = 1.f;
  fan::vec2 pan = 0;

  std::string confirm_text;
  std::function<void()> confirm_action;
  std::string channel_name_input;
  std::string channel_password_input;
  std::string password_note;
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
  ecps.name_input = ecps.js("load", "name").get<std::string>();
  ecps.apply_theme();
  ecps.connect();
  ecps.engine.loop([&] {
    ecps.render();
  });
}
