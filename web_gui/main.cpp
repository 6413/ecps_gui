#include <emscripten.h>
#include <imgui.h>
#include <imgui_internal.h>
#include "../client/notify_sounds_shared.h"

import std;
import fan;
import fan.types.json;

using namespace fan::graphics;

#include "../client/gui/theme_shared.h"
#include "icons.h"

extern "C" {
  void ecps_ws_open();
  void ecps_ws_send(const char* text);
  char* ecps_js(const char* cmd, const char* arg);
  void ecps_pip_frame(void* frame);
  char* ecps_link_key();
  int ecps_pip_supported();
  void ecps_pip_toggle();
  int ecps_pip_open();
  int ecps_own_update(int device, int* size);
  int ecps_picture_update(int device, const char* name, int* size);
  void ecps_picture_release(const char* name, int* size);
  void ecps_sound_play(int kind, const float* pcm, int frames);
  void ecps_clipboard_init();
  char* ecps_clipboard_read();
  void ecps_clipboard_write(const char* text);
}

// ImGui takes the clipboard from the platform layer. GLFW's clipboard is an empty stub in this emscripten build, so
// the page's paste event and these functions are the clipboard instead.
static const char* clipboard_read(ImGuiContext*) {
  static std::string text;
  char* out = ecps_clipboard_read();
  text = out ? out : "";
  std::free(out);
  return text.c_str();
}
static void clipboard_write(ImGuiContext*, const char* text) {
  ecps_clipboard_write(text ? text : "");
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
  using theme_t = ecps_theme::theme_t;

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
    auto& base_style = gui::get_style();
    // every theme starts from the style as it was before any theme: Lantern sets colours (text) the others leave
    static ImGuiStyle untouched = base_style;
    base_style = untouched;
    if (theme.style == 1) {
      // Lantern's backdrop: a cool blue-grey, barely coloured (the client's preset)
      theme.background = fan::color(std::pow(0.78f, 2.2f), std::pow(0.89f, 2.2f), 1.f, 1.f);
    }
    const fan::color& A = theme.accent;
    fan::color shown = background_display();
    engine.get_clear_color() = shown;
    fan::color bg(std::pow(shown.r, 2.2f), std::pow(shown.g, 2.2f), std::pow(shown.b, 2.2f), 1.f);
    f32_t opacity = std::max(theme.panel_opacity, theme.contrast);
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
    bool lantern = theme.style == 1;
    if (lantern) {
      // the client's Lantern look, from the same code (theme_shared.h)
      auto set_color = [&](gui::col_t index, fan::color value) { style.Colors[index] = to_display(value); };
      auto set_var = [&](auto index, auto value) {
        const ImGuiDataVarInfo* info = ImGui::GetStyleVarInfo((ImGuiStyleVar)index);
        if (info->Type == ImGuiDataType_Float && info->Count == 1) {
          *(float*)info->GetVarPtr(&style) = (float)value;
        }
      };
      panel_color = to_display(ecps_theme::apply_lantern(opacity, theme.contrast, set_color, set_var));
      // cool grey lights behind the glass, as the client's
      accent_color = fan::color(0.62f, 0.66f, 0.76f, 1.f);
    }
    // fan's Lantern widgets: track sliders with the value beside them, switches, pill buttons and the rest
    gui::set_slider_value_beside(lantern);
    gui::set_switch_checkboxes(lantern);
    gui::set_soft_widgets(lantern);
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
    fan::json v = bridge["voice"];
    if (v.is_object()) {
      voice.supported = v["supported"].get<bool>();
      voice.joined = v["joined"].get<bool>();
      voice.muted = v["muted"].get<bool>();
      voice.deafened = v["deafened"].get<bool>();
      voice.volume = (f32_t)v["volume"].get<f64_t>();
      voice.error = v["error"].get<std::string>();
      voice.members.clear();
      fan::json members = v["members"];
      for (std::size_t i = 0; i < members.size(); ++i) {
        voice.members.push_back((std::uint32_t)members[i].get<std::int64_t>());
      }
      voice.muted_members.clear();
      fan::json muted_members = v["mutedMembers"];
      for (std::size_t i = 0; i < muted_members.size(); ++i) {
        voice.muted_members.push_back((std::uint32_t)muted_members[i].get<std::int64_t>());
      }
      voice.levels.clear();
      fan::json levels = v["levels"];
      for (auto it = levels.begin(); it != levels.end(); ++it) {
        std::string key = it.key();
        char* end = nullptr;
        unsigned long id = std::strtoul(key.c_str(), &end, 10);
        if (end != key.c_str()) {
          voice.levels[(std::uint32_t)id] = (f32_t)it.value().get<f64_t>();
        }
      }
    }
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
    for (auto& t : transfers) {
      if (!t.outgoing && t.state == "offered" && !notified_offers.contains(t.handle)) {
        notified_offers.insert(t.handle);
        play_notify(ecps_notify_sound::notification);
      }
    }
  }
  bool bridge_flag(const char* name) {
    return !bridge.is_null() && bridge[name].get<bool>();
  }
  static void save_value(const char* name, const std::string& value) {
    fan::json entry = fan::json::array();
    entry.push_back(name);
    entry.push_back(value);
    js("save", entry);
  }
  static std::string color_hex(fan::color c) {
    char out[8];
    std::snprintf(out, sizeof(out), "%02x%02x%02x", (int)std::lround(std::clamp(c.r, 0.f, 1.f) * 255.f),
      (int)std::lround(std::clamp(c.g, 0.f, 1.f) * 255.f), (int)std::lround(std::clamp(c.b, 0.f, 1.f) * 255.f));
    return out;
  }
  static fan::color color_from_hex(const std::string& text, fan::color fallback) {
    if (text.size() != 6) {
      return fallback;
    }
    auto byte = [&](int at) {
      char part[3] = {text[(std::size_t)at], text[(std::size_t)at + 1], 0};
      return (f32_t)std::strtoul(part, nullptr, 16) / 255.f;
    };
    return fan::color(byte(0), byte(2), byte(4), 1.f);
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
    suppress_disconnect = true;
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
    chat_command_note.clear();
    // message ids are the channel's own: a new channel's 5 isn't this one's
    translations.clear();
    translations_hidden.clear();
    translation_asked.clear();
    chat_selection.reset();
    // the session is gone: nothing is held on the host any more
    host_flags.clear();
    control_captured = false;
    control_keys.clear();
    control_buttons.clear();
    chat_editing.reset();
    chat_reply.reset();
    draw_ready = false;
    pen_on = false;
    pen_line.reset();
    strokes.clear();
    voice.members.clear();
    voice.muted_members.clear();
    voice.levels.clear();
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
    join_password = password;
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
    if (control_captured || !control_keys.empty() || !control_buttons.empty()) {
      release_host();
    }
    if (ecps_pip_open()) {
      ecps_pip_toggle();
    }
    watched.reset();
    pen_line.reset();
    zoom = 1.f;
    pan = 0;
    video.reset();
  }
  void pick_watched() {
    // came by a link: its stream, unless another one was picked by hand
    if (link_host && !link_opened && std::ranges::contains(streamers, *link_host)) {
      link_opened = true;
      watch(*link_host);
      return;
    }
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
    suppress_disconnect = false;
    notified_offers.clear();
    if (!link_key.empty()) {
      send({{"t", "hello"}, {"link", link_key}});
      return;
    }
    send({{"t", "hello"}, {"password", gateway_password}});
  }
  void on_close() {
    bool was_online = status == status_e::online;
    // the connection dropped (a server update, the network): back into the channel after the reconnect, as the
    // app does. Your own channel went with the session, a new one is opened for the share to go on in
    // a link gets back in by itself, and to its stream
    link_host.reset();
    link_opened = false;
    if (link_key.empty() && was_online && !suppress_disconnect && current && !pending_join && !pending_create) {
      if (is_host()) {
        rejoin_create = sharing;
      }
      else {
        rejoin = std::pair{*current, join_password};
      }
    }
    watch_stop();
    current.reset();
    reset_extras();
    if (status == status_e::denied) {
      return;
    }
    status = status_e::offline;
    if (was_online && !suppress_disconnect) {
      play_notify(ecps_notify_sound::disconnect);
    }
    suppress_disconnect = false;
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
      else if (rejoin_create) {
        send({{"t", "share"}});
      }
      else if (rejoin) {
        send({{"t", "join"}, {"channel", (int)rejoin->first}, {"password", rejoin->second}});
      }
      rejoin_create = false;
      rejoin.reset();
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
      std::uint16_t channel = (std::uint16_t)m["channel"].get<int>();
      auto& list = users[channel];
      std::size_t before = list.size();
      bool known = user_counts.contains(channel);
      list.clear();
      for (std::size_t i = 0; i < m["users"].size(); ++i) {
        fan::json u = m["users"][i];
        list.push_back({u["sessionId"].get<std::uint32_t>(), u["name"].get<std::string>(), u["isHost"].get<bool>()});
      }
      user_counts[channel] = list.size();
      if (known && current && channel == *current && list.size() != before) {
        play_notify(list.size() > before ? ecps_notify_sound::join : ecps_notify_sound::leave);
      }
    }
    else if (t == "joined" || t == "created") {
      current = (std::uint16_t)m["channel"].get<int>();
      selected = current;
      streamers.clear();
      streamers_known = false;
      user_counts.erase(*current);
      watch_stop();
      reset_extras();
      tab = 0;
      auto it = std::ranges::find(channels, *current, &channel_t::id);
      if (link_key.empty() && t == "joined" && it != channels.end() && it->host != 0xffffffff && it->host != session_id) {
        watch(it->host);
      }
    }
    else if (t == "link") {
      link_note.clear();
      link_host = (std::uint32_t)m["session"].get<std::int64_t>();
      pick_watched();
    }
    else if (t == "streamers") {
      if (current && m["channel"].get<int>() == *current) {
        std::vector<std::uint32_t> before = streamers;
        bool known = streamers_known;
        streamers.clear();
        for (std::size_t i = 0; i < m["streamers"].size(); ++i) {
          streamers.push_back(m["streamers"][i].get<std::uint32_t>());
        }
        if (known) {
          bool added = std::ranges::any_of(streamers, [&](std::uint32_t id) { return !std::ranges::contains(before, id); });
          bool removed = std::ranges::any_of(before, [&](std::uint32_t id) { return !std::ranges::contains(streamers, id); });
          if (added) {
            play_notify(ecps_notify_sound::stream_start);
          }
          else if (removed) {
            play_notify(ecps_notify_sound::stream_stop);
          }
        }
        streamers_known = true;
        pick_watched();
      }
    }
    else if (t == "kicked") {
      watch_stop();
      current.reset();
      reset_extras();
      if (!link_key.empty()) {
        link_note = "This link was turned off";
      }
      else {
        error = "the host stopped sharing";
      }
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
    else if (t == "voiceMembers") {
      if (current && (std::uint16_t)m["channel"].get<int>() == *current) {
        voice.members.clear();
        fan::json list = m["members"];
        for (std::size_t i = 0; i < list.size(); ++i) {
          voice.members.push_back((std::uint32_t)list[i].get<std::int64_t>());
        }
      }
    }
    else if (t == "voiceMuted") {
      if (current && (std::uint16_t)m["channel"].get<int>() == *current) {
        voice.muted_members.clear();
        fan::json list = m["muted"];
        for (std::size_t i = 0; i < list.size(); ++i) {
          voice.muted_members.push_back((std::uint32_t)list[i].get<std::int64_t>());
        }
      }
    }
    else if (t == "chat") {
      on_chat(m);
    }
    else if (t == "translation") {
      on_translation(m);
    }
    else if (t == "hostFlag") {
      host_flags[(std::uint16_t)m["channel"].get<int>()] = (std::uint8_t)m["flag"].get<int>();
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
      if (reason == "linkInactive") {
        // the one who made it is away, or turned it off. Tried again every few seconds: they may come back
        link_note = "This link isn't active right now. The stream opens here if that changes";
        link_retry_at = engine.time + 5;
      }
      else if (reason == "passwordRequired" || reason == "wrongPassword") {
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
    bool from_other = c.from != session_id;
    chat.insert(at, std::move(c));
    chat_scroll = true;
    // history comes before chatReady; only new messages make a sound
    if (from_other && chat_ready) {
      play_notify(ecps_notify_sound::message);
    }
    if (from_other && !chat_at_bottom) {
      ++chat_unread;
    }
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
  static std::uint32_t pack_color(fan::color c) {
    auto byte = [](f32_t v) { return (std::uint32_t)std::lround(std::clamp(v, 0.f, 1.f) * 255.f); };
    return (byte(c.a) << 24) | (byte(c.b) << 16) | (byte(c.g) << 8) | byte(c.r);
  }
  // the words picked in a message (offsets into its text): a double click picks a word, a triple click the line, a
  // drag the words between. Ctrl+C or the menu's Copy copies them
  struct chat_selection_t {
    std::uint32_t message = 0;
    std::size_t from = 0, to = 0;
    // where a drag started, the word under the press
    std::size_t anchor_from = 0, anchor_to = 0;
    bool dragging = false;
  };
  std::optional<chat_selection_t> chat_selection;
  // a press in the chat that landed on no word: the selection goes
  bool chat_word_hit = false;
  std::string chat_selected_text;

  // text drawn slanted: the glyphs' top edge moved right, as a font's italic face is
  static void slant_since(ImDrawList* list, int first_vertex, f32_t base_y, f32_t amount) {
    for (int i = first_vertex; i < list->VtxBuffer.Size; ++i) {
      list->VtxBuffer[i].pos.x += (base_y - list->VtxBuffer[i].pos.y) * amount;
    }
  }
  // A message's text with links and mentions lit up, **bold** and *italic*. Words are placed by hand so a clickable
  // link can wrap like the text around it. Lines and spaces are kept; a token longer than the panel runs over its edge.
  void render_rich_text(const std::string& text, std::uint32_t message = 0) {
    fan::vec2 start = gui::get_cursor_screen_pos();
    f32_t width = std::max(gui::get_content_region_avail().x, 1.f);
    f32_t line_height = gui::get_text_line_height_with_spacing();
    f32_t space = gui::calc_text_size(" ").x;
    fan::vec2 at = start;
    auto* list = gui::get_window_draw_list();
    auto& io = gui::get_io();
    std::uint32_t text_color = gui::get_color_u32(gui::col_text);
    std::uint32_t link_color = pack_color(accent_color);
    std::uint32_t mention_color = pack_color(fan::color(0.45f, 0.75f, 1.f, 1.f));
    std::uint32_t selected_color = gui::get_color_u32(gui::col_text_selected_bg);
    bool bold = false, italic = false;
    std::size_t line_start = 0;
    while (true) {
      std::size_t line_end = text.find('\n', line_start);
      std::string line = text.substr(line_start, line_end == std::string::npos ? std::string::npos : line_end - line_start);
      std::size_t word_start = 0;
      f32_t x = 0;
      while (word_start <= line.size()) {
        std::size_t word_end = line.find(' ', word_start);
        std::string word = line.substr(word_start, word_end == std::string::npos ? std::string::npos : word_end - word_start);
        std::size_t abs_from = line_start + word_start, abs_to = abs_from + word.size();
        if (!word.empty()) {
          // markdown markers are not shown, the words under them are bold or slanted. A span can cover several words
          bool code = word.size() > 2 && word.starts_with("`") && word.ends_with("`");
          bool word_bold = bold, word_italic = italic, end_bold = false, end_italic = false;
          if (code) {
            word = word.substr(1, word.size() - 2);
          }
          else {
            for (const char* marker : {"***", "**", "*"}) {
              std::string_view m = marker;
              if (word.size() > m.size() && word.starts_with(m)) {
                word = word.substr(m.size());
                word_bold |= m.size() >= 2;
                word_italic |= m.size() != 2;
                bold |= m.size() >= 2;
                italic |= m.size() != 2;
                break;
              }
            }
            for (const char* marker : {"***", "**", "*"}) {
              std::string_view m = marker;
              if (word.size() > m.size() && word.ends_with(m)) {
                word.resize(word.size() - m.size());
                end_bold = m.size() >= 2;
                end_italic = m.size() != 2;
                break;
              }
            }
          }
          fan::vec2 size = gui::calc_text_size(word);
          if (x > 0 && x + size.x > width) {
            at.x = start.x;
            at.y += line_height;
            x = 0;
          }
          bool link = word.starts_with("http://") || word.starts_with("https://");
          bool mention = word.starts_with("@");
          fan::vec2 pos = at + fan::vec2(x, 0);
          bool hovered = gui::is_mouse_hovering_rect(pos, pos + fan::vec2(size.x + space, line_height)) && gui::is_window_hovered();
          bool link_hover = link && gui::is_mouse_hovering_rect(pos, pos + size);
          if (message) {
            render_word_selection(message, text, line_start, line, abs_from, abs_to, hovered && !link_hover);
            if (chat_selection && chat_selection->message == message && abs_from < chat_selection->to && abs_to > chat_selection->from) {
              list->AddRectFilled(pos, pos + fan::vec2(size.x + space, line_height), selected_color);
            }
          }
          std::uint32_t color = link ? (link_hover ? 0xffffffffu : link_color) : mention ? mention_color : text_color;
          int first_vertex = list->VtxBuffer.Size;
          list->AddText(pos, color, word.c_str());
          if (word_bold) {
            list->AddText(pos + fan::vec2(1.f, 0.f), color, word.c_str());
          }
          if (word_italic) {
            slant_since(list, first_vertex, pos.y + size.y, 0.2f);
          }
          if (link) {
            list->AddLine(pos + fan::vec2(0, size.y), pos + fan::vec2(size.x, size.y), link_hover ? 0xffffffffu : link_color, 1.f);
            if (link_hover && io.MouseClicked[0]) {
              js("openLink", word);
            }
          }
          x += size.x + space + (word_bold ? 1.f : 0.f);
          if (end_bold) {
            bold = false;
          }
          if (end_italic) {
            italic = false;
          }
        }
        if (word_end == std::string::npos) {
          break;
        }
        word_start = word_end + 1;
      }
      at.x = start.x;
      at.y += line_height;
      if (line_end == std::string::npos) {
        break;
      }
      line_start = line_end + 1;
    }
    gui::dummy(fan::vec2(0, std::max(at.y - start.y, line_height)));
  }
  // a press, a drag or a double or triple click on one of a message's words
  void render_word_selection(std::uint32_t message, const std::string& text, std::size_t line_start, const std::string& line,
    std::size_t from, std::size_t to, bool hovered) {
    auto& io = gui::get_io();
    if (hovered && io.MouseClicked[0]) {
      chat_word_hit = true;
      int clicks = io.MouseClickedCount[0];
      if (clicks >= 3) {
        chat_selection = chat_selection_t{message, line_start, line_start + line.size(), line_start, line_start + line.size(), false};
      }
      else if (clicks == 2) {
        chat_selection = chat_selection_t{message, from, to, from, to, false};
      }
      else {
        // a plain press picks nothing yet: a drag from here picks the words it crosses
        chat_selection = chat_selection_t{message, 0, 0, from, to, true};
      }
    }
    if (hovered && io.MouseDown[0] && chat_selection && chat_selection->message == message && chat_selection->dragging &&
      (from != chat_selection->anchor_from || chat_selection->to > chat_selection->from)) {
      chat_selection->from = std::min(from, chat_selection->anchor_from);
      chat_selection->to = std::max(to, chat_selection->anchor_to);
    }
    if (chat_selection && chat_selection->message == message && chat_selection->to > chat_selection->from) {
      chat_selected_text = text.substr(chat_selection->from, chat_selection->to - chat_selection->from);
    }
  }
  static bool chat_code_block(const std::string& text) {
    return text.starts_with("```");
  }
  void render_chat_code(const std::string& text, const std::string& id) {
    std::string code = text;
    std::size_t first = code.find('\n');
    if (first != std::string::npos && code.substr(3, first - 3).find_first_of(" \t") == std::string::npos) {
      // the fence's first line is the language name
      code = code.substr(first + 1);
    }
    else if (first != std::string::npos) {
      code = code.substr(3);
    }
    else {
      code = code.substr(3);
    }
    std::size_t close = code.rfind("```");
    if (close != std::string::npos) {
      code = code.substr(0, close);
    }
    while (!code.empty() && (code.back() == '\n' || code.back() == '\r')) {
      code.pop_back();
    }
    gui::font_scope_t mono(gui::get_font_size(), gui::font::mono);
    if (gui::button("Copy##code" + id)) {
      ecps_clipboard_write(code.c_str());
    }
    gui::same_line();
    gui::text_disabled(std::to_string(1 + (std::size_t)std::count(code.begin(), code.end(), '\n')) + " lines");
    f32_t height = std::min(gui::get_text_line_height_with_spacing() *
      (f32_t)(1 + std::count(code.begin(), code.end(), '\n')) + gui::get_style().WindowPadding.y * 2.f, 400.f);
    gui::push_style_color(gui::col_child_bg, fan::color(0.f, 0.f, 0.f, 0.25f));
    if (gui::begin_child("##code" + id, fan::vec2(0, height), 1,
      gui::window_flags_horizontal_scrollbar | gui::window_flags_no_scroll_with_mouse)) {
      gui::text(code);
    }
    gui::end_child();
    gui::pop_style_color();
  }
  // the picture a "[file] name.png (size)" line names, empty for other lines and other files
  static std::string chat_picture_name(const std::string& text) {
    static const std::string prefix = "[file] ";
    if (!text.starts_with(prefix)) {
      return {};
    }
    std::size_t open = text.find(" (", prefix.size());
    if (open == std::string::npos || open == prefix.size()) {
      return {};
    }
    std::string name = text.substr(prefix.size(), open - prefix.size());
    std::string extension = name.substr(name.find_last_of('.') == std::string::npos ? name.size() : name.find_last_of('.'));
    for (auto& c : extension) {
      c = (char)std::tolower((unsigned char)c);
    }
    if (extension != ".png" && extension != ".jpg" && extension != ".jpeg" && extension != ".gif" && extension != ".bmp" &&
      extension != ".webp") {
      return {};
    }
    return name;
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
    // commands, as in the app. // sends a message that starts with /
    if (!chat_editing && text[0] == '/' && !(text.size() > 1 && text[1] == '/')) {
      std::string command = text.substr(1, text.find_first_of(" \t") - 1);
      std::string rest = text.size() > command.size() + 1 ? text.substr(command.size() + 1) : std::string();
      rest.erase(0, rest.find_first_not_of(" \t"));
      if (command == "send" || command == "file") {
        // a browser can't open a file by its path: the file picker opens, the files go to everyone here
        js("sendToEveryone");
        chat_command_note = rest.empty() ? "" : "A browser can't open a file by its path, pick it in the window that opened";
        chat_input.clear();
      }
      else if (command == "help") {
        chat_command_note = "Commands: /send or /file picks files to send to everyone here. Start with // to send a "
          "message that begins with /";
        chat_input.clear();
      }
      else {
        chat_command_note = "Unknown command /" + command + ". Type /help for the list, or start with // to send it as a message";
      }
      chat_focus = true;
      return;
    }
    chat_command_note.clear();
    if (text.size() > 1 && text[0] == '/' && text[1] == '/') {
      text.erase(0, 1);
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

  // ---- translating messages ----
  static constexpr const char* translation_backend_names[] = {"Google Translate", "Lingva API", "MyMemory API", "Dummy (Rate Limit Test)"};
  static constexpr const char* translation_backend_ids[] = {"google", "lingva", "mymemory", "dummy"};
  struct language_t {
    const char* code;
    const char* name;
  };
  static constexpr language_t translation_languages[] = {
    {"en", "English"}, {"fi", "Finnish"}, {"sv", "Swedish"}, {"de", "German"}, {"fr", "French"},
    {"es", "Spanish"}, {"it", "Italian"}, {"pt", "Portuguese"}, {"nl", "Dutch"}, {"pl", "Polish"},
    {"ru", "Russian"}, {"uk", "Ukrainian"}, {"tr", "Turkish"}, {"ar", "Arabic"}, {"hi", "Hindi"},
    {"zh", "Chinese"}, {"ja", "Japanese"}, {"ko", "Korean"}, {"vi", "Vietnamese"}, {"th", "Thai"},
    {"id", "Indonesian"}, {"cs", "Czech"}, {"da", "Danish"}, {"no", "Norwegian"}, {"el", "Greek"},
    {"hu", "Hungarian"}, {"ro", "Romanian"}, {"bg", "Bulgarian"}, {"he", "Hebrew"}, {"fa", "Persian"},
    {"et", "Estonian"}, {"is", "Icelandic"}, {"sk", "Slovak"}, {"sl", "Slovenian"}, {"hr", "Croatian"},
    {"sr", "Serbian"}, {"lt", "Lithuanian"}, {"lv", "Latvian"},
  };
  static std::string language_base(std::string code) {
    code.resize(std::min(code.find_first_of("-_"), code.size()));
    std::ranges::transform(code, code.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    return code;
  }
  static std::string language_name(const std::string& code) {
    std::string base = language_base(code);
    for (auto& l : translation_languages) {
      if (base == l.code) {
        return l.name;
      }
    }
    return code;
  }
  // a person's name as saved and compared
  static std::string translation_key(const std::string& name) {
    std::size_t from = name.find_first_not_of(" \t\r\n"), to = name.find_last_not_of(" \t\r\n");
    std::string key = from == std::string::npos ? std::string() : name.substr(from, to - from + 1);
    std::ranges::transform(key, key.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    return key;
  }
  void load_translation() {
    fan::json saved = js("load", "translation");
    if (saved.is_string() && !saved.get<std::string>().empty()) {
      fan::json t = fan::json::parse(saved.get<std::string>());
      if (t.is_object()) {
        translation_backend = std::clamp(t.value("backend", 0), 0, (int)std::size(translation_backend_ids) - 1);
        translation_source = t.value("source", std::string("auto"));
        translation_target = t.value("target", std::string());
        translation_lingva = t.value("lingva", translation_lingva);
        translation_all = t.value("all", false);
        translation_all_since = t.value("allSince", (std::int64_t)0);
        if (t.contains("users") && t["users"].is_object()) {
          for (auto it = t["users"].begin(); it != t["users"].end(); ++it) {
            translation_users[it.key()] = it.value().get<std::int64_t>();
          }
        }
        if (t.contains("declined") && t["declined"].is_array()) {
          for (std::size_t i = 0; i < t["declined"].size(); ++i) {
            translation_declined.insert(t["declined"][i].get<std::string>());
          }
        }
      }
    }
    if (translation_target.empty()) {
      // the browser's own language, as the app takes the system's
      fan::json language = js("language");
      translation_target = language.is_string() ? language_base(language.get<std::string>()) : "en";
      if (translation_target.empty()) {
        translation_target = "en";
      }
    }
  }
  void save_translation() {
    fan::json users = fan::json::object();
    for (auto& [key, since] : translation_users) {
      users[key] = since;
    }
    fan::json declined = fan::json::array();
    for (auto& key : translation_declined) {
      declined.push_back(key);
    }
    fan::json t = {{"backend", translation_backend}, {"source", translation_source}, {"target", translation_target},
      {"lingva", translation_lingva}, {"all", translation_all}, {"allSince", translation_all_since}, {"users", users},
      {"declined", declined}};
    save_value("translation", t.dump());
  }
  bool translation_same_language() const {
    return translation_source != "auto" && language_base(translation_source) == language_base(translation_target);
  }
  // the words of a message that can be translated: not pins, pictures, files or code
  std::string translatable(const chat_t& c) {
    chat_tag_t tag = chat_tag(c.text);
    if (tag.kind == chat_tag_t::pin || tag.kind == chat_tag_t::unpin || tag.body.starts_with("[file]") ||
      !chat_picture_name(tag.body).empty() || chat_code_block(tag.body)) {
      return {};
    }
    return tag.body.find_first_not_of(" \t\r\n") == std::string::npos ? std::string() : tag.body;
  }
  void request_translation(const chat_t& c, bool asked) {
    std::string text = translatable(c);
    if (text.empty()) {
      return;
    }
    translations_hidden.erase(c.id);
    if (translation_same_language()) {
      translations[c.id] = translation_t{false, {}, {}, "From and Translate to are the same language: nothing needs translating."};
      return;
    }
    translations[c.id] = translation_t{};
    if (asked) {
      translation_asked.insert(c.id);
    }
    send({{"t", "translate"}, {"id", (std::int64_t)c.id}, {"text", text}, {"backend", translation_backend_ids[translation_backend]},
      {"source", translation_source}, {"target", translation_target}, {"lingva", translation_lingva}});
  }
  bool translation_auto_for(const chat_t& c) {
    if (translations_hidden.contains(c.id) || translatable(c).empty()) {
      return false;
    }
    // with every message translated, your own are too
    if (translation_all && c.time >= translation_all_since) {
      return true;
    }
    if (c.from == session_id) {
      return false;
    }
    auto it = translation_users.find(translation_key(c.name.empty() ? user_name(c.from) : c.name));
    return it != translation_users.end() && c.time >= it->second;
  }
  void on_translation(const fan::json& m) {
    std::uint32_t id = (std::uint32_t)m.value("id", (std::int64_t)0);
    auto it = translations.find(id);
    if (it == translations.end()) {
      return;
    }
    translation_t& t = it->second;
    t.pending = false;
    t.error = m.value("error", std::string());
    t.text = m.value("text", std::string());
    t.detected = m.value("detected", std::string());
    auto chat_it = std::ranges::find(chat, id, &chat_t::id);
    if (t.error.empty() && chat_it != chat.end()) {
      // already in the language it was translated to: nothing to show under it
      std::string original = translation_key(translatable(*chat_it));
      if (translation_key(t.text) == original || (!t.detected.empty() && language_base(t.detected) == language_base(translation_target))) {
        t.text.clear();
      }
    }
    bool asked = translation_asked.erase(id) > 0;
    if (asked && t.error.empty() && chat_it != chat.end() && chat_it->from != session_id) {
      std::string name = chat_it->name.empty() ? user_name(chat_it->from) : chat_it->name;
      std::string key = translation_key(name);
      if (!key.empty() && !translation_users.contains(key) && !translation_declined.contains(key)) {
        translation_suggest = name;
      }
    }
    chat_scroll = chat_at_bottom;
  }
  // under a message: its translation, that it is coming, or why it failed with a way to try again
  void render_translation(const chat_t& c) {
    auto it = translations.find(c.id);
    if (it == translations.end()) {
      return;
    }
    const translation_t& t = it->second;
    if (t.pending) {
      gui::text_disabled("Translating...");
    }
    else if (!t.error.empty()) {
      gui::push_style_color(gui::col_text, fan::color(1.f, 0.55f, 0.45f, 1.f));
      gui::text_wrapped("Translation failed: " + t.error);
      gui::pop_style_color();
      if (gui::button("Retry##translation" + std::to_string(c.id))) {
        request_translation(c, false);
      }
    }
    else if (!t.text.empty()) {
      gui::text_disabled("Translated" + (t.detected.empty() ? std::string() : " from " + language_name(t.detected)));
      gui::push_style_color(gui::col_text, fan::color(0.78f, 0.84f, 0.95f, 1.f));
      gui::text_wrapped(t.text);
      gui::pop_style_color();
    }
  }
  void render_translation_suggest() {
    if (!translation_suggest) {
      return;
    }
    const char* id = "Translate?##translate_suggest";
    if (!gui::is_popup_open(id)) {
      gui::open_popup(id);
    }
    gui::set_next_window_pos(engine.viewport_get_size() / 2.f, 0, fan::vec2(0.5f, 0.5f));
    if (gui::begin_popup_modal(id, gui::window_flags_always_auto_resize | gui::window_flags_no_move)) {
      std::string name = *translation_suggest;
      gui::text("Always translate messages from " + name + "?");
      gui::text_disabled("Their messages will show the translation under the original. You can stop this in Settings > Chat.");
      if (gui::button("Always translate##translate_suggest_yes", fan::vec2(160, 0))) {
        translation_users[translation_key(name)] = (std::int64_t)std::time(nullptr);
        save_translation();
        translation_suggest.reset();
        gui::close_current_popup();
      }
      gui::same_line();
      if (gui::button("Not now##translate_suggest_no", fan::vec2(160, 0))) {
        translation_declined.insert(translation_key(name));
        save_translation();
        translation_suggest.reset();
        gui::close_current_popup();
      }
      gui::end_popup();
    }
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
    bool is_full = bridge_flag("fullscreen");
    f32_t icon = gui::get_frame_height();
    gui::set_cursor_pos_x(std::max(gui::get_cursor_pos_x(), gui::get_window_size().x - width - gui::calc_button_width("Set") -
      icon * 2.f - gui::get_style().ItemSpacing.x * 4.f - gui::get_style().WindowPadding.x));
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
    if (web_icons::button("##settings", web_icons::icon_e::gear, "Settings")) {
      settings_open = true;
      settings_search_focus = true;
    }
    gui::same_line();
    if (web_icons::button("##fullscreen", is_full ? web_icons::icon_e::exit_fullscreen : web_icons::icon_e::fullscreen,
      is_full ? "Exit full screen" : "Full screen")) {
      js("fullscreen");
    }
    if (!error.empty() || !name_note.empty()) {
      gui::text(fan::color(1.f, 0.45f, 0.4f, 1.f), error.empty() ? name_note : error);
    }
    gui::end_child();
  }
  void render_users() {
    if (!streamers.empty()) {
      if (gui::selectable("* Nobody##watch", !watched, 0, fan::vec2(gui::get_content_region_avail().x, 0))) {
        watch(std::nullopt);
      }
      if (gui::is_item_hovered()) {
        gui::set_tooltip("Stop watching the stream");
      }
    }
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
      if (std::ranges::contains(voice.members, u.session_id)) {
        gui::same_line();
        bool voice_muted = std::ranges::contains(voice.muted_members, u.session_id);
        gui::text_disabled(voice_muted ? "mic muted" : "voice");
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
  // a gain shown as a percentage (1 = 100%), like the client and call apps show volume
  static bool percent_slider(const char* id, f32_t* value, f32_t max = 1.f) {
    f32_t shown = *value * 100.f;
    f32_t shown_min = 0.f;
    f32_t shown_max = max * 100.f;
    bool changed = gui::slider_scalar(id, gui::get_imgui_data_type<f32_t>(), &shown, &shown_min, &shown_max, "%.0f%%",
      gui::slider_flags_always_clamp);
    if (changed) {
      *value = shown / 100.f;
    }
    return changed;
  }
  static std::string format_bytes(f64_t bytes) {    static constexpr const char* units[] = {"B", "KB", "MB", "GB", "TB"};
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
      // a link leads to this channel only, leaving it would come straight back
      if (link_key.empty()) {
        gui::same_line();
        gui::set_cursor_pos_x(gui::get_window_size().x - gui::calc_button_width("Leave") - gui::get_style().WindowPadding.x);
        if (gui::button("Leave")) {
          error.clear();
          fresh_session();
        }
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
    // the app's mini player: the browser's own picture-in-picture window, on top of other programs
    if (watched && *watched != session_id && ecps_pip_supported()) {
      gui::same_line();
      bool open = ecps_pip_open() != 0;
      if (open) {
        gui::push_style_color(gui::col_button, accent_color);
      }
      if (gui::button("Mini player")) {
        ecps_pip_toggle();
      }
      if (open) {
        gui::pop_style_color();
      }
      if (gui::is_item_hovered()) {
        gui::set_tooltip("The stream in a small window that stays on top of other programs");
      }
    }
    if (narrow && current) {
      gui::same_line();
      std::string label = show_chat ? "Stream" : chat_unread > 0 ? "Chat (" + std::to_string(chat_unread) + ")" : "Chat";
      if (gui::button(label)) {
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
  void render_voice_bar() {
    if (!current) {
      return;
    }
    auto right_click = [&](std::uint32_t id) {
      voice_menu = id;
      voice_menu_volume = 1.f;
      fan::json saved = js("load", "voiceUser." + user_name(id));
      if (saved.is_string()) {
        std::string text = saved.get<std::string>();
        char* end = nullptr;
        f32_t value = std::strtof(text.c_str(), &end);
        if (end != text.c_str()) {
          voice_menu_volume = value;
        }
      }
      gui::open_popup("##voice_menu");
    };
    if (!voice.supported && !voice.joined) {
      gui::text_disabled("Voice chat needs a microphone and WebCodecs in this browser");
      return;
    }
    if (!voice.joined) {
      if (gui::button("Join voice")) {
        fan::json arg = fan::json::object();
        arg["muted"] = true;
        js("voiceJoin", arg);
      }
      if (gui::is_item_hovered()) {
        gui::set_tooltip("Talk in this channel; the microphone starts muted");
      }
      if (!voice.members.empty()) {
        gui::same_line();
        gui::text_disabled(std::to_string(voice.members.size()) + (voice.members.size() == 1 ? " person in voice" : " people in voice"));
      }
    }
    else {
      if (gui::button(voice.muted ? "Unmute mic" : "Mute mic")) {
        js("voiceMute", !voice.muted);
      }
      gui::same_line();
      if (gui::button(voice.deafened ? "Hear others" : "Mute others")) {
        js("voiceDeafen", !voice.deafened);
      }
      gui::same_line();
      if (gui::button("Leave voice")) {
        js("voiceLeave");
      }
      gui::same_line();
      gui::set_next_item_width(110.f);
      if (percent_slider("##voice_volume", &voice.volume)) {
        js("voiceVolume", voice.volume);
      }
      if (gui::is_item_hovered()) {
        gui::set_tooltip("How loud you hear the voice chat");
      }
    }
    if (!voice.error.empty()) {
      gui::text(fan::color(1.f, 0.55f, 0.4f, 1.f), voice.error);
    }
    bool first = true;
    for (std::uint32_t id : voice.members) {
      if (!first) {
        gui::same_line();
      }
      first = false;
      bool member_muted = std::ranges::contains(voice.muted_members, id);
      f32_t level = voice.levels.contains(id) ? voice.levels[id] : 0.f;
      std::string label = user_name(id) + (id == session_id ? " (you)" : "");
      f32_t height = gui::get_frame_height();
      f32_t muted_width = member_muted ? gui::calc_text_size("muted").x + 8.f : 0.f;
      f32_t width = gui::calc_text_size(label).x + 30.f + muted_width;
      fan::vec2 at = gui::get_cursor_screen_pos();
      gui::invisible_button("##voice_member" + std::to_string(id), fan::vec2(width, height));
      bool hovered = gui::is_item_hovered();
      if (hovered && gui::get_io().MouseClicked[1]) {
        right_click(id);
      }
      if (hovered) {
        gui::set_tooltip(member_muted ? "Microphone muted" : "Talking");
      }
      auto* list = gui::get_window_draw_list();
      std::uint32_t background = member_muted ? 0x40101010u : (level > 0.06f ? 0x5038c060u : 0x30ffffffu);
      list->AddRectFilled(at, at + fan::vec2(width, height), hovered ? 0x50ffffffu : background, height * 0.5f);
      list->AddCircleFilled(at + fan::vec2(11.f, height * 0.5f), 4.f, member_muted ? 0xff505050u :
        (level > 0.06f ? 0xff40d060u : 0xff707070u));
      list->AddText(at + fan::vec2(20.f, (height - gui::get_font_size()) * 0.5f), 0xffe0e0e0u, label.c_str());
      if (member_muted) {
        list->AddText(at + fan::vec2(width - muted_width, (height - gui::get_font_size()) * 0.5f), 0xff808080u, "muted");
      }
    }
    if (gui::begin_popup("##voice_menu")) {
      auto it = std::ranges::find(voice.members, voice_menu);
      if (it == voice.members.end()) {
        gui::close_current_popup();
      }
      else {
        gui::text(user_name(voice_menu));
        gui::set_next_item_width(160.f);
        if (percent_slider("##user_volume", &voice_menu_volume)) {
          fan::json arg = fan::json::object();
          arg["session"] = (std::int64_t)voice_menu;
          arg["name"] = user_name(voice_menu);
          arg["volume"] = (f64_t)voice_menu_volume;
          js("voiceUserVolume", arg);
        }
        gui::end_popup();
      }
    }
  }
  // ---- your own share in the corner of the stream watched ----
  // As in the app: on by default while you share and watch someone. Drag it anywhere in the stream area, the wheel
  // over it makes it bigger or smaller around the mouse, a right click hides or resets it. Place and size are kept
  bool own_preview = true;
  // its center as a part of the stream area, and its width as a part of the area's width
  fan::vec2 own_center = fan::vec2(0.84f, 0.84f);
  f32_t own_width = 0.26f;
  bool own_drag = false;
  fan::vec2 own_drag_offset = 0;
  void save_own_preview() {
    save_value("ownPreview", fan::json({{"on", own_preview}, {"x", own_center.x}, {"y", own_center.y}, {"w", own_width}}).dump());
  }
  void load_own_preview() {
    fan::json saved = js("load", "ownPreview");
    if (saved.is_string() && !saved.get<std::string>().empty()) {
      fan::json o = fan::json::parse(saved.get<std::string>());
      if (o.is_object()) {
        own_preview = o.value("on", true);
        own_center = fan::vec2((f32_t)o.value("x", 0.84), (f32_t)o.value("y", 0.84));
        own_width = (f32_t)o.value("w", 0.26);
      }
    }
  }
  // true while the mouse is over it, the stream under it then gets nothing
  bool render_own_preview(fan::vec2 area_at, fan::vec2 area) {
    std::int32_t size[2] = {};
    int view = sharing && own_preview && watched && *watched != session_id ? ecps_own_update((int)(std::uintptr_t)engine.device, size) : 0;
    if (!view || size[0] <= 0 || size[1] <= 0) {
      own_drag = false;
      return false;
    }
    auto& io = gui::get_io();
    fan::vec2 picture(size[0], size[1]);
    own_width = std::clamp(own_width, 0.1f, 0.6f);
    fan::vec2 shown(area.x * own_width, area.x * own_width * picture.y / picture.x);
    fan::vec2 center = area_at + own_center * area;
    fan::vec2 min = center - shown / 2.f;
    // it stays inside the stream area
    min.x = std::clamp(min.x, area_at.x, std::max(area_at.x, area_at.x + area.x - shown.x));
    min.y = std::clamp(min.y, area_at.y, std::max(area_at.y, area_at.y + area.y - shown.y));
    fan::vec2 max = min + shown;
    auto* list = gui::get_window_draw_list();
    list->AddRectFilled(min - 2.f, max + 2.f, 0xc0000000u, 4.f);
    list->AddImage((gui::texture_id_t)view, min, max);
    bool hovered = gui::is_window_hovered() && gui::is_mouse_hovering_rect(min, max) && !gui::is_any_popup_open();
    if (hovered || own_drag) {
      list->AddRect(min - 2.f, max + 2.f, pack_color(accent_color), 4.f, 0, 2.f);
    }
    if (hovered && io.MouseClicked[0]) {
      own_drag = true;
      own_drag_offset = fan::vec2(io.MousePos) - (min + shown / 2.f);
    }
    if (own_drag) {
      if (!io.MouseDown[0]) {
        own_drag = false;
        save_own_preview();
      }
      else {
        own_center = (fan::vec2(io.MousePos) - own_drag_offset - area_at) / area;
      }
    }
    if (hovered && io.MouseWheel != 0) {
      // bigger or smaller around the mouse: the point under it stays there
      fan::vec2 under = (fan::vec2(io.MousePos) - min) / shown;
      f32_t next = std::clamp(own_width * std::pow(1.12f, io.MouseWheel), 0.1f, 0.6f);
      fan::vec2 next_shown(area.x * next, area.x * next * picture.y / picture.x);
      fan::vec2 next_min = fan::vec2(io.MousePos) - under * next_shown;
      own_center = (next_min + next_shown / 2.f - area_at) / area;
      own_width = next;
      save_own_preview();
    }
    if (hovered && io.MouseClicked[1]) {
      gui::open_popup("##own_preview_menu");
    }
    if (gui::begin_popup("##own_preview_menu")) {
      if (gui::selectable("Hide your own preview")) {
        own_preview = false;
        save_own_preview();
      }
      if (gui::selectable("Reset its place and size")) {
        own_center = fan::vec2(0.84f, 0.84f);
        own_width = 0.26f;
        save_own_preview();
      }
      gui::end_popup();
    }
    return hovered;
  }

  // ---- driving the host's mouse and keyboard ----
  // As in the app (client/gui/input.h): only the channel's host's own screen, only while the host allows it (its
  // InputControl flag). Clicking the picture gives it the mouse and keyboard, clicking anywhere else takes them back
  static constexpr std::uint8_t input_control_flag = 0x01;
  bool can_control_host() const {
    auto* c = current_channel();
    if (!c || !watched || c->host != *watched || c->host == session_id) {
      return false;
    }
    auto it = host_flags.find(c->id);
    return it != host_flags.end() && (it->second & input_control_flag);
  }
  // ImGui's keys to the scancodes the host injects, as fan's table (window/input_common_impl.cpp). The extended
  // ones carry 0xE0 in the high byte, which both a Windows and a Linux host take
  static std::uint16_t host_scancode(ImGuiKey key) {
    static const std::pair<ImGuiKey, std::uint16_t> table[] = {
      {ImGuiKey_Escape, 0x01}, {ImGuiKey_1, 0x02}, {ImGuiKey_2, 0x03}, {ImGuiKey_3, 0x04}, {ImGuiKey_4, 0x05},
      {ImGuiKey_5, 0x06}, {ImGuiKey_6, 0x07}, {ImGuiKey_7, 0x08}, {ImGuiKey_8, 0x09}, {ImGuiKey_9, 0x0A},
      {ImGuiKey_0, 0x0B}, {ImGuiKey_Minus, 0x0C}, {ImGuiKey_Equal, 0x0D}, {ImGuiKey_Backspace, 0x0E},
      {ImGuiKey_Tab, 0x0F}, {ImGuiKey_Q, 0x10}, {ImGuiKey_W, 0x11}, {ImGuiKey_E, 0x12}, {ImGuiKey_R, 0x13},
      {ImGuiKey_T, 0x14}, {ImGuiKey_Y, 0x15}, {ImGuiKey_U, 0x16}, {ImGuiKey_I, 0x17}, {ImGuiKey_O, 0x18},
      {ImGuiKey_P, 0x19}, {ImGuiKey_LeftBracket, 0x1A}, {ImGuiKey_RightBracket, 0x1B}, {ImGuiKey_Enter, 0x1C},
      {ImGuiKey_LeftCtrl, 0x1D}, {ImGuiKey_A, 0x1E}, {ImGuiKey_S, 0x1F}, {ImGuiKey_D, 0x20}, {ImGuiKey_F, 0x21},
      {ImGuiKey_G, 0x22}, {ImGuiKey_H, 0x23}, {ImGuiKey_J, 0x24}, {ImGuiKey_K, 0x25}, {ImGuiKey_L, 0x26},
      {ImGuiKey_Semicolon, 0x27}, {ImGuiKey_Apostrophe, 0x28}, {ImGuiKey_GraveAccent, 0x29},
      {ImGuiKey_LeftShift, 0x2A}, {ImGuiKey_Backslash, 0x2B}, {ImGuiKey_Z, 0x2C}, {ImGuiKey_X, 0x2D},
      {ImGuiKey_C, 0x2E}, {ImGuiKey_V, 0x2F}, {ImGuiKey_B, 0x30}, {ImGuiKey_N, 0x31}, {ImGuiKey_M, 0x32},
      {ImGuiKey_Comma, 0x33}, {ImGuiKey_Period, 0x34}, {ImGuiKey_Slash, 0x35}, {ImGuiKey_RightShift, 0x36},
      {ImGuiKey_KeypadMultiply, 0x37}, {ImGuiKey_LeftAlt, 0x38}, {ImGuiKey_Space, 0x39},
      {ImGuiKey_CapsLock, 0x3A}, {ImGuiKey_F1, 0x3B}, {ImGuiKey_F2, 0x3C}, {ImGuiKey_F3, 0x3D},
      {ImGuiKey_F4, 0x3E}, {ImGuiKey_F5, 0x3F}, {ImGuiKey_F6, 0x40}, {ImGuiKey_F7, 0x41}, {ImGuiKey_F8, 0x42},
      {ImGuiKey_F9, 0x43}, {ImGuiKey_F10, 0x44}, {ImGuiKey_F11, 0x57}, {ImGuiKey_F12, 0x58},
      {ImGuiKey_NumLock, 0x45}, {ImGuiKey_ScrollLock, 0x46}, {ImGuiKey_Keypad7, 0x47}, {ImGuiKey_Keypad8, 0x48},
      {ImGuiKey_Keypad9, 0x49}, {ImGuiKey_KeypadSubtract, 0x4A}, {ImGuiKey_Keypad4, 0x4B},
      {ImGuiKey_Keypad5, 0x4C}, {ImGuiKey_Keypad6, 0x4D}, {ImGuiKey_KeypadAdd, 0x4E}, {ImGuiKey_Keypad1, 0x4F},
      {ImGuiKey_Keypad2, 0x50}, {ImGuiKey_Keypad3, 0x51}, {ImGuiKey_Keypad0, 0x52},
      {ImGuiKey_KeypadDecimal, 0x53}, {ImGuiKey_KeypadEnter, 0xE01C}, {ImGuiKey_RightCtrl, 0xE01D},
      {ImGuiKey_KeypadDivide, 0xE035}, {ImGuiKey_RightAlt, 0xE038}, {ImGuiKey_Home, 0xE047},
      {ImGuiKey_UpArrow, 0xE048}, {ImGuiKey_PageUp, 0xE049}, {ImGuiKey_LeftArrow, 0xE04B},
      {ImGuiKey_RightArrow, 0xE04D}, {ImGuiKey_End, 0xE04F}, {ImGuiKey_DownArrow, 0xE050},
      {ImGuiKey_PageDown, 0xE051}, {ImGuiKey_Insert, 0xE052}, {ImGuiKey_Delete, 0xE053},
      {ImGuiKey_LeftSuper, 0xE05B}, {ImGuiKey_RightSuper, 0xE05C}, {ImGuiKey_Menu, 0xE05D},
      {ImGuiKey_PrintScreen, 0xE037},
    };
    for (auto& [k, code] : table) {
      if (k == key) {
        return code;
      }
    }
    return 0;
  }
  // nothing held down here may stay down on the host
  void release_host() {
    for (std::uint16_t code : control_keys) {
      send({{"t", "hostKey"}, {"scancode", (int)code}, {"down", false}});
    }
    for (int button : control_buttons) {
      send({{"t", "hostButton"}, {"button", button}, {"down", false}, {"x", -1}, {"y", -1}});
    }
    control_keys.clear();
    control_buttons.clear();
    control_captured = false;
    control_last = fan::vec2i(-1, -1);
  }
  // the stream picture has the mouse: where on the host's screen, its buttons, the wheel and the keys go there
  void drive_host(bool hovered, fan::vec2 picture, fan::vec2 video) {
    auto& io = gui::get_io();
    bool over = hovered && picture.x >= 0 && picture.x < 1 && picture.y >= 0 && picture.y < 1;
    fan::vec2i at(-1, -1);
    if (over) {
      at = fan::vec2i(std::min((int)(picture.x * video.x), (int)video.x - 1), std::min((int)(picture.y * video.y), (int)video.y - 1));
    }
    // the order the host's mouse api numbers them: left, right, middle
    for (int button = 0; button < 3; ++button) {
      auto held = std::ranges::find(control_buttons, button);
      if (held != control_buttons.end() && io.MouseReleased[button]) {
        control_buttons.erase(held);
        send({{"t", "hostButton"}, {"button", button}, {"down", false}, {"x", at.x}, {"y", at.y}});
      }
      else if (io.MouseClicked[button] && over) {
        control_captured = true;
        control_buttons.push_back(button);
        send({{"t", "hostButton"}, {"button", button}, {"down", true}, {"x", at.x}, {"y", at.y}});
      }
    }
    if (!control_captured) {
      return;
    }
    if (over) {
      if (at.x != control_last.x || at.y != control_last.y) {
        control_last = at;
        send({{"t", "hostPointer"}, {"x", at.x}, {"y", at.y}});
      }
      // the wheel is buttons 3 (up) and 4 (down) to the host
      if (io.MouseWheel != 0) {
        int button = io.MouseWheel > 0 ? 3 : 4;
        send({{"t", "hostButton"}, {"button", button}, {"down", true}, {"x", at.x}, {"y", at.y}});
      }
    }
    // typing into this page's own fields stays here
    for (auto it = control_keys.begin(); it != control_keys.end();) {
      bool still = false;
      for (int k = ImGuiKey_NamedKey_BEGIN; k < ImGuiKey_NamedKey_END; ++k) {
        if (host_scancode((ImGuiKey)k) == *it && ImGui::IsKeyDown((ImGuiKey)k)) {
          still = true;
          break;
        }
      }
      if (!still) {
        send({{"t", "hostKey"}, {"scancode", (int)*it}, {"down", false}});
        it = control_keys.erase(it);
      }
      else {
        ++it;
      }
    }
    if (!io.WantTextInput) {
      for (int k = ImGuiKey_NamedKey_BEGIN; k < ImGuiKey_NamedKey_END; ++k) {
        std::uint16_t code = host_scancode((ImGuiKey)k);
        if (code && ImGui::IsKeyPressed((ImGuiKey)k, false)) {
          control_keys.push_back(code);
          send({{"t", "hostKey"}, {"scancode", (int)code}, {"down", true}});
        }
      }
    }
  }
  // after the frame: a press outside the picture, the host taking control back, or another stream ends it
  void update_host_control(bool over_picture) {
    if (!control_captured && control_keys.empty() && control_buttons.empty()) {
      return;
    }
    auto& io = gui::get_io();
    bool pressed_elsewhere = !over_picture && (io.MouseClicked[0] || io.MouseClicked[1] || io.MouseClicked[2]);
    if (pressed_elsewhere || !can_control_host() || pen_on) {
      release_host();
    }
  }

  void render_stream(fan::vec2 size) {
    gui::push_style_color(gui::col_child_bg, fan::color(0, 0, 0, 1));
    gui::begin_child("##stream", size, gui::child_flags_borders, gui::window_flags_no_scrollbar | gui::window_flags_no_scroll_with_mouse);
    render_toolbar();
    render_voice_bar();
    fan::vec2 avail = gui::get_content_region_avail();
    fan::vec2 at = gui::get_cursor_screen_pos();
    std::int32_t video_size[2] = {};
    video.update(engine.device);
    if (video.take_keyframe_request()) {
      send({{"t", "keyframe"}});
    }
    auto view = (std::uintptr_t)video.view();
    video_size[0] = (std::int32_t)video.size().x;
    video_size[1] = (std::int32_t)video.size().y;
    if (view) {
      int frames = (int)video.frames();
      f64_t now = engine.time;
      if (stats_at == 0) {
        stats_at = now;
        stats_frames = frames;
      }
      else if (now - stats_at > 0.5) {
        stats_fps = (f32_t)((frames - stats_frames) / (now - stats_at));
        stats_at = now;
        stats_frames = frames;
      }
    }
    std::string_view note;
    if (!link_note.empty()) {
      note = link_note;
    }
    else if (!fan::web::video_decoder_t::supported()) {
      note = "This browser can't decode video (needs WebCodecs, on https or localhost)";
    }
    else if (!current && !link_key.empty()) {
      note = "Opening the stream";
    }
    else if (!current) {
      note = "Join a channel to watch, or share to make one";
    }
    else if (!watched) {
      note = sharing ? "You are sharing, nobody else is" : "Nobody is sharing";
    }
    else if (link_host && !std::ranges::contains(streamers, *link_host)) {
      note = "The stream has not started yet, it shows here when it does";
    }
    else if (!view) {
      note = video.error().empty() ? std::string_view("Waiting for the stream") : std::string_view(video_error = video.error());
    }
    bool over_picture = false;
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
      bool own_hovered = render_own_preview(at, avail);
      list->PopClipRect();
      if (avail.x > 320.f) {
        std::string stats = std::to_string(video_size[0]) + "x" + std::to_string(video_size[1]) + "   " +
          std::to_string((int)std::lround(stats_fps)) + " fps";
        fan::vec2 stats_size = gui::calc_text_size(stats);
        list->AddText(at + avail - stats_size - fan::vec2(10.f, 10.f), 0xa0ffffffu, stats.c_str());
      }

      gui::set_cursor_screen_pos(at);
      gui::invisible_button("##view", avail);
      // your own preview on top of it takes the mouse while it is over it
      bool hovered = gui::is_item_hovered() && !own_hovered && !own_drag, active = gui::is_item_active() && !own_drag;
      auto& io = gui::get_io();
      fan::vec2 mouse = io.MousePos;
      fan::vec2 picture = (mouse - pos) / shown;
      over_picture = hovered && picture.x >= 0 && picture.x < 1 && picture.y >= 0 && picture.y < 1;
      if (can_control_host()) {
        // what clicking does: the host's own mouse and keyboard, as in the app
        std::string hint = control_captured ? "Using " + user_name(*watched) + "'s mouse and keyboard. Click outside the picture to stop" :
          "Click the picture to use " + user_name(*watched) + "'s mouse and keyboard";
        fan::vec2 hint_size = gui::calc_text_size(hint);
        fan::vec2 hint_at = at + fan::vec2((avail.x - hint_size.x) / 2.f, 8.f);
        list->AddRectFilled(hint_at - fan::vec2(8.f, 4.f), hint_at + hint_size + fan::vec2(8.f, 4.f), 0xa0000000u, 6.f);
        list->AddText(hint_at, 0xe0ffffffu, hint.c_str());
      }
      if (hovered && io.MouseWheel != 0 && !control_captured) {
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
      else if (can_control_host()) {
        drive_host(hovered, picture, video);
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
    update_host_control(over_picture);
    gui::end_child();
    gui::pop_style_color();
  }
  void render_chat(fan::vec2 size) {
    gui::push_style_color(gui::col_child_bg, panel_color);
    gui::begin_child("##chat", size, gui::child_flags_borders);
    if (chat_unread > 0) {
      gui::text(fan::color(1.f, 0.5f, 0.45f, 1.f), std::to_string(chat_unread) +
        (chat_unread == 1 ? " new message" : " new messages"));
    }
    f32_t input_height = gui::get_frame_height() + gui::get_style().ItemSpacing.y;
    f32_t banner = chat_editing || chat_reply ? gui::get_frame_height() + gui::get_style().ItemSpacing.y : 0.f;
    if (!chat_command_note.empty()) {
      f32_t width = std::max(gui::get_content_region_avail().x, 1.f);
      banner += gui::calc_text_size(chat_command_note, nullptr, false, width).y + gui::get_style().ItemSpacing.y;
    }
    gui::begin_child("##messages", fan::vec2(0, -input_height - banner));
    bool near_bottom = gui::get_scroll_y() >= gui::get_scroll_max_y() - 40.f;
    chat_at_bottom = near_bottom;
    if (near_bottom) {
      chat_unread = 0;
    }
    auto& io = gui::get_io();
    chat_word_hit = false;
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
        std::string picture_name = chat_picture_name(tag.body);
        if (!picture_name.empty()) {
          gui::text_wrapped(tag.body);
          std::int32_t picture_size[2] = {};
          int view = ecps_picture_update((int)(std::uintptr_t)engine.device, picture_name.c_str(), picture_size);
          if (view) {
            fan::vec2 size(picture_size[0], picture_size[1]);
            f32_t width = std::max(gui::get_content_region_avail().x, 1.f);
            f32_t fit = std::min({1.f, width / size.x, 300.f / size.y});
            fan::vec2 shown = size * fit;
            fan::vec2 at = gui::get_cursor_screen_pos();
            auto* list = gui::get_window_draw_list();
            list->AddImage((gui::texture_id_t)view, at, at + shown);
            gui::set_cursor_screen_pos(at);
            gui::invisible_button("##picture" + id, shown);
            if (gui::is_item_clicked()) {
              picture_viewer = picture_viewer_t{picture_name, size, 1.f, 0, c.id, c.from};
            }
            if (gui::is_item_hovered()) {
              gui::set_tooltip("Click to view, right click for more");
            }
          }
        }
        else if (chat_code_block(tag.body)) {
          render_chat_code(tag.body, id);
        }
        else {
          render_rich_text(tag.body, c.id);
        }
        if (!translations.contains(c.id) && translation_auto_for(c)) {
          request_translation(c, false);
        }
        render_translation(c);
      }
      f32_t bottom = gui::get_cursor_screen_pos().y;
      gui::spacing();
      fan::vec2 mouse = io.MousePos;
      if (gui::is_window_hovered() && mouse.y >= top && mouse.y < bottom && io.MouseClicked[1] && chat_ready) {
        chat_menu = c.id;
        gui::open_popup("##chat_menu");
      }
    }
    // the picked words: a press elsewhere in the chat lets them go, a drag ends with the button, Ctrl+C copies them
    if (io.MouseClicked[0] && gui::is_window_hovered() && !chat_word_hit) {
      chat_selection.reset();
    }
    if (chat_selection && !io.MouseDown[0]) {
      chat_selection->dragging = false;
      if (chat_selection->to <= chat_selection->from) {
        chat_selection.reset();
      }
    }
    if (chat_selection && !control_captured && !io.WantTextInput && ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_C)) {
      ecps_clipboard_write(chat_selected_text.c_str());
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
        // the picked words of this message, else all of it
        bool picked = chat_selection && chat_selection->message == c.id && chat_selection->to > chat_selection->from;
        if (!tag.body.empty() && gui::selectable(picked ? "Copy selection" : "Copy")) {
          ecps_clipboard_write(picked ? chat_selected_text.c_str() : tag.body.c_str());
        }
        if (!translatable(c).empty()) {
          auto shown = translations.find(c.id);
          if (shown != translations.end() && !shown->second.pending && shown->second.error.empty()) {
            if (gui::selectable("Hide translation")) {
              translations.erase(c.id);
              translations_hidden.insert(c.id);
            }
          }
          else if (shown == translations.end() && gui::selectable("Translate this message")) {
            request_translation(c, true);
          }
          std::string author = c.name.empty() ? user_name(c.from) : c.name;
          std::string key = translation_key(author);
          if (!mine && !key.empty()) {
            if (translation_users.contains(key)) {
              if (gui::selectable("Stop translating " + author)) {
                translation_users.erase(key);
                save_translation();
              }
            }
            else if (gui::selectable("Always translate messages from " + author)) {
              translation_users[key] = c.time;
              translation_declined.erase(key);
              save_translation();
            }
          }
        }
        std::string picture_name = chat_picture_name(tag.body);
        if (!picture_name.empty()) {
          if (gui::selectable("View")) {
            picture_viewer = picture_viewer_t{picture_name, 0, 1.f, 0, c.id, c.from};
          }
          if (gui::selectable("Copy picture")) {
            js("copyPicture", picture_name);
          }
          if (gui::selectable("Save a copy")) {
            js("savePicture", picture_name);
          }
          if (gui::selectable("Open in another program")) {
            js("openPicture", picture_name);
          }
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
    if (!chat_command_note.empty()) {
      gui::text_wrapped(chat_command_note);
    }
    gui::begin_disabled(!chat_ready);
    gui::set_next_item_width(-gui::calc_button_width("Send") - gui::get_frame_height() - gui::get_style().ItemSpacing.x * 2.f);
    if (chat_focus) {
      gui::set_keyboard_focus_here();
      chat_focus = false;
    }
    bool enter = gui::input_text("##chat_input", &chat_input, gui::input_text_flags_enter_returns_true);
    if (chat_input.empty() && !gui::is_item_active()) {
      gui::get_window_draw_list()->AddText(gui::get_item_rect_min() + fan::vec2(gui::get_style().FramePadding), 0x80ffffffu,
        chat_ready ? "Message" : "Chat is not ready");
    }
    gui::same_line();
    if (web_icons::button("##send_picture", web_icons::icon_e::send_file, "Send a picture, or drop one on the page")) {
      js("sendPicture");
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
  void render_picture_viewer() {
    if (!picture_viewer) {
      return;
    }
    if (!gui::is_popup_open("##picture_viewer")) {
      gui::open_popup("##picture_viewer");
    }
    gui::set_next_window_pos(engine.viewport_get_size() / 2.f, 0, fan::vec2(0.5f, 0.5f));
    gui::set_next_window_size(engine.viewport_get_size() * 0.96f);
    if (!gui::begin_popup("##picture_viewer", gui::window_flags_no_title_bar | gui::window_flags_no_move |
      gui::window_flags_no_resize | gui::window_flags_no_scrollbar | gui::window_flags_no_collapse)) {
      picture_viewer.reset();
      return;
    }
    bool close = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    if (gui::button("Close##viewer")) {
      close = true;
    }
    fan::vec2 avail = gui::get_content_region_avail();
    fan::vec2 at = gui::get_cursor_screen_pos();
    std::int32_t picture_size[2] = {};
    int view = ecps_picture_update((int)(std::uintptr_t)engine.device, picture_viewer->name.c_str(), picture_size);
    if (!view) {
      gui::text_disabled("Loading picture...");
    }
    else {
      fan::vec2 picture(picture_size[0], picture_size[1]);
      f32_t fit = std::min(avail.x / picture.x, avail.y / picture.y);
      fan::vec2 shown = picture * fit * picture_viewer->zoom;
      fan::vec2 limit = fan::vec2(std::max(0.f, (shown.x - avail.x) / 2.f), std::max(0.f, (shown.y - avail.y) / 2.f));
      picture_viewer->pan = fan::vec2(std::clamp(picture_viewer->pan.x, -limit.x, limit.x),
        std::clamp(picture_viewer->pan.y, -limit.y, limit.y));
      fan::vec2 pos = at + (avail - shown) / 2.f + picture_viewer->pan;
      auto* list = gui::get_window_draw_list();
      list->PushClipRect(at, at + avail, true);
      list->AddImage((gui::texture_id_t)view, pos, pos + shown);
      list->PopClipRect();
      gui::set_cursor_screen_pos(at);
      gui::invisible_button("##viewer_view", avail);
      bool hovered = gui::is_item_hovered(), active = gui::is_item_active();
      auto& io = gui::get_io();
      fan::vec2 mouse = io.MousePos;
      fan::vec2 point = (mouse - pos) / shown;
      if (hovered && io.MouseWheel != 0) {
        f32_t next = std::clamp(picture_viewer->zoom * std::pow(1.2f, io.MouseWheel), 1.f, 12.f);
        fan::vec2 next_shown = picture * fit * next;
        picture_viewer->pan = mouse - point * next_shown - at - (avail - next_shown) / 2.f;
        picture_viewer->zoom = next;
      }
      if (active && io.MouseDown[0] && (io.MouseDelta.x != 0 || io.MouseDelta.y != 0)) {
        picture_viewer->pan += fan::vec2(io.MouseDelta.x, io.MouseDelta.y);
      }
      if (hovered && io.MouseDoubleClicked[0]) {
        picture_viewer->zoom = 1.f;
        picture_viewer->pan = 0;
      }
      if (hovered && io.MouseClicked[1]) {
        gui::open_popup("##picture_viewer_menu");
      }
      if (gui::begin_popup("##picture_viewer_menu")) {
        if (gui::selectable("Reply")) {
          chat_editing.reset();
          chat_reply = chat_reply_t{picture_viewer->message_id, user_name(picture_viewer->from), picture_viewer->name};
          close = true;
        }
        if (gui::selectable("Copy")) {
          js("copyPicture", picture_viewer->name);
        }
        if (gui::selectable("Save a copy")) {
          js("savePicture", picture_viewer->name);
        }
        if (gui::selectable("Open in another program")) {
          js("openPicture", picture_viewer->name);
        }
        gui::end_popup();
      }
    }
    if (close) {
      gui::close_current_popup();
      picture_viewer.reset();
    }
    gui::end_popup();
  }
  // a setting shows while the search is empty or one of its words has what was typed in it
  bool settings_match(std::initializer_list<std::string_view> words) const {
    if (settings_search.empty()) {
      return true;
    }
    auto lower = [](std::string_view s) {
      std::string out(s);
      std::ranges::transform(out, out.begin(), [](unsigned char c) { return (char)std::tolower(c); });
      return out;
    };
    std::string needle = lower(settings_search);
    return std::ranges::any_of(words, [&](std::string_view w) { return lower(w).find(needle) != std::string::npos; });
  }
  void render_settings() {
    if (!settings_open) {
      return;
    }
    if (!gui::is_popup_open("Settings##settings")) {
      gui::open_popup("Settings##settings");
    }
    gui::set_next_window_pos(engine.viewport_get_size() / 2.f, 0, fan::vec2(0.5f, 0.5f));
    gui::set_next_window_size(fan::vec2(600.f, 560.f));
    if (gui::begin_popup_modal("Settings##settings", gui::window_flags_no_move)) {
      auto save_theme = [&] {
        save_value("themeAccent", color_hex(theme.accent));
        save_value("themeBrightness", std::to_string(theme.background_brightness));
        save_value("themeOpacity", std::to_string(theme.panel_opacity));
        save_value("themeContrast", std::to_string(theme.contrast));
        save_value("themeGlow", std::to_string(theme.glow));
        save_value("themeStyle", std::to_string(theme.style));
      };
      // the search finds settings in every section, as the app's
      gui::set_next_item_width(-1.f);
      if (settings_search_focus) {
        gui::set_keyboard_focus_here();
        settings_search_focus = false;
      }
      gui::input_text("##settings_search", &settings_search);
      if (settings_search.empty() && !gui::is_item_active()) {
        gui::get_window_draw_list()->AddText(gui::get_item_rect_min() + fan::vec2(gui::get_style().FramePadding), 0x80ffffffu,
          "Search settings");
      }
      f32_t bottom = gui::get_frame_height() + gui::get_style().ItemSpacing.y * 2.f;
      gui::begin_child("##settings_body", fan::vec2(0, -bottom));
      bool any = false;
      // a section's title shows above the first of its settings that matches
      auto section = [&](const char* title, bool& shown) {
        if (!shown) {
          if (any) {
            gui::separator();
          }
          gui::text_disabled(title);
          shown = true;
          any = true;
        }
      };

      bool name_shown = false;
      if (settings_match({"name", "nickname", "user"})) {
        section("Name", name_shown);
        gui::set_next_item_width(260.f);
        gui::input_text("##settings_name", &name_input);
        gui::same_line();
        if (gui::button("Set name##settings") && status == status_e::online) {
          send({{"t", "name"}, {"name", name_input}});
          save_value("name", name_input);
        }
      }

      bool theme_shown = false;
      bool theme_changed = false;
      if (settings_match({"theme", "accent", "color", "colour"})) {
        section("Theme", theme_shown);
        theme_changed |= gui::color_edit3("Accent", &theme.accent);
      }
      if (settings_match({"theme", "backdrop", "background", "brightness"})) {
        section("Theme", theme_shown);
        gui::set_next_item_width(300.f);
        theme_changed |= gui::slider("Backdrop", &theme.background_brightness, 0.02f, 0.4f);
      }
      if (settings_match({"theme", "panels", "opacity", "transparent"})) {
        section("Theme", theme_shown);
        gui::set_next_item_width(300.f);
        theme_changed |= gui::slider("Panels", &theme.panel_opacity, 0.3f, 1.f);
      }
      if (settings_match({"theme", "contrast"})) {
        section("Theme", theme_shown);
        gui::set_next_item_width(300.f);
        theme_changed |= gui::slider("Contrast", &theme.contrast, 0.f, 1.f);
      }
      if (settings_match({"theme", "glow", "light"})) {
        section("Theme", theme_shown);
        gui::set_next_item_width(300.f);
        theme_changed |= gui::slider("Glow", &theme.glow, 0.f, 1.5f);
      }
      if (theme_changed) {
        apply_theme();
      }
      if (gui::is_item_deactivated_after_edit() || theme_changed) {
        save_theme();
      }
      struct preset_t {
        const char* name;
        fan::color accent;
        f32_t brightness, opacity, contrast;
        int style = 0;
      };
      static const preset_t presets[] = {
        {"Blue", fan::color(0.1f, 0.35f, 1.f, 1.f), 0.14f, 0.72f, 0.f},
        {"Violet", fan::color(0.36f, 0.18f, 1.f, 1.f), 0.15f, 0.72f, 0.f},
        {"Emerald", fan::color(0.07f, 0.68f, 0.26f, 1.f), 0.11f, 0.72f, 0.f},
        {"Crimson", fan::color(1.f, 0.12f, 0.15f, 1.f), 0.14f, 0.72f, 0.f},
        {"Amber", fan::color(1.f, 0.47f, 0.06f, 1.f), 0.13f, 0.72f, 0.f},
        {"Graphite", fan::color(0.53f, 0.57f, 0.69f, 1.f), 0.09f, 0.8f, 0.f},
        {"Dark", fan::color(0.35f, 0.4f, 0.5f, 1.f), 0.03f, 1.f, 0.f},
        {"High contrast", fan::color(1.f, 0.7f, 0.f, 1.f), 0.02f, 1.f, 1.f},
        // the client's Lantern: charcoal glass, light grey for what is chosen
        {"Lantern", fan::color(0.04f, 0.47f, 0.9f, 1.f), 0.1f, 0.88f, 0.f, 1},
      };
      if (settings_match({"theme", "presets", "blue", "violet", "emerald", "crimson", "amber", "graphite", "dark", "high contrast", "lantern"})) {
        section("Theme", theme_shown);
        int index = 0;
        for (auto& preset : presets) {
          if (index && index % 4) {
            gui::same_line();
          }
          if (gui::button(preset.name, fan::vec2(118.f, 0))) {
            theme.accent = preset.accent;
            theme.background_brightness = preset.brightness;
            theme.panel_opacity = preset.opacity;
            theme.contrast = preset.contrast;
            theme.style = preset.style;
            // Lantern's lights are dimmer, as the client's preset
            theme.glow = preset.style == 1 ? 0.45f : 1.f;
            apply_theme();
            save_theme();
          }
          ++index;
        }
      }

      bool sound_shown = false;
      if (settings_match({"sound", "alerts", "volume", "notification"})) {
        section("Sound", sound_shown);
        gui::set_next_item_width(300.f);
        if (percent_slider("Alerts volume##alerts", &notify_volume)) {
          notify_built_volume = -1.f;
        }
        if (gui::is_item_deactivated_after_edit()) {
          save_value("notifyVolume", std::to_string(notify_volume));
        }
      }
      if (settings_match({"sound", "voice", "volume"})) {
        section("Sound", sound_shown);
        gui::set_next_item_width(300.f);
        if (percent_slider("Voice volume##voice_settings", &voice.volume)) {
          js("voiceVolume", voice.volume);
        }
      }
      if (settings_match({"sound", "voice", "mute", "microphone", "deafen", "others"})) {
        section("Sound", sound_shown);
        bool voice_muted = voice.muted;
        gui::begin_disabled(!voice.joined);
        if (gui::checkbox("Mute my microphone", &voice_muted) && voice.joined) {
          js("voiceMute", voice_muted);
        }
        gui::same_line();
        bool voice_deafened = voice.deafened;
        if (gui::checkbox("Mute others", &voice_deafened) && voice.joined) {
          js("voiceDeafen", voice_deafened);
        }
        gui::end_disabled();
      }

      bool stream_shown = false;
      if (settings_match({"stream", "own preview", "corner", "preview"})) {
        section("Stream", stream_shown);
        if (gui::checkbox("Own preview in the corner", &own_preview)) {
          save_own_preview();
        }
        if (gui::is_item_hovered()) {
          gui::set_tooltip("While you share and watch someone, your own screen shows small in the corner of theirs");
        }
      }

      bool chat_shown = false;
      if (settings_match({"chat", "translate", "translation", "backend", "google", "lingva", "mymemory", "service"})) {
        section("Chat", chat_shown);
        gui::text_disabled("Right-click a message and choose Translate this message. The page then offers to always translate that person.");
        gui::set_next_item_width(300.f);
        if (gui::begin_combo("Translate with##translation_backend", translation_backend_names[translation_backend])) {
          for (int i = 0; i < (int)std::size(translation_backend_names); ++i) {
            if (gui::selectable(translation_backend_names[i], translation_backend == i)) {
              translation_backend = i;
              save_translation();
            }
          }
          gui::end_combo();
        }
        if (translation_backend == 0 && gui::is_item_hovered()) {
          gui::set_tooltip("Free Google Translate endpoint. Busy networks can be refused; Lingva or MyMemory may work then.");
        }
        if (translation_backend == 1) {
          gui::set_next_item_width(300.f);
          gui::input_text("Lingva address##translation_lingva_url", &translation_lingva);
          if (gui::is_item_deactivated_after_edit()) {
            save_translation();
          }
        }
      }
      if (settings_match({"chat", "translate", "translation", "language", "from", "to"})) {
        section("Chat", chat_shown);
        auto language_combo = [&](const char* label, std::string& code, bool with_auto) {
          gui::set_next_item_width(300.f);
          std::string preview = code == "auto" ? std::string("Detect the language") : language_name(code);
          if (gui::begin_combo(label, preview)) {
            if (with_auto && gui::selectable("Detect the language", code == "auto")) {
              code = "auto";
              save_translation();
            }
            for (auto& l : translation_languages) {
              if (gui::selectable(l.name, language_base(code) == l.code)) {
                code = l.code;
                save_translation();
              }
            }
            gui::end_combo();
          }
        };
        language_combo("From##translation_source", translation_source, true);
        language_combo("Translate to##translation_target", translation_target, false);
        if (translation_same_language()) {
          gui::text_disabled("From and Translate to are the same language: nothing needs translating.");
        }
      }
      if (settings_match({"chat", "translate", "translation", "auto", "all", "every"})) {
        section("Chat", chat_shown);
        if (gui::checkbox("Auto-translate all messages", &translation_all)) {
          translation_all_since = (std::int64_t)std::time(nullptr);
          save_translation();
        }
        if (gui::is_item_hovered()) {
          gui::set_tooltip("Translate every new message in every channel. Off by default: right-click one message to translate it.");
        }
      }
      if (settings_match({"chat", "translate", "translation", "always", "people", "users"})) {
        section("Chat", chat_shown);
        gui::text_disabled("Always translated");
        if (translation_users.empty()) {
          gui::text_disabled("  Nobody yet");
        }
        std::optional<std::string> stop;
        for (auto& [key, since] : translation_users) {
          gui::text("  " + key);
          gui::same_line();
          if (gui::button("Stop##translation_stop" + key)) {
            stop = key;
          }
        }
        if (stop) {
          translation_users.erase(*stop);
          save_translation();
        }
        gui::text_disabled("Only messages that are translated are sent to the service. The original stays in the chat.");
      }
      if (!any) {
        gui::text_disabled("No setting has \"" + settings_search + "\" in it");
      }
      gui::end_child();
      gui::separator();
      if (gui::button("Close##settings", fan::vec2(140.f, 0))) {
        settings_open = false;
        settings_search.clear();
        gui::close_current_popup();
      }
      gui::end_popup();
    }
  }
  // large, very soft lights drifting behind the panels, like the client's glass backdrop
  void render_backdrop() {
    auto* list = gui::get_background_draw_list();
    fan::vec2 vs = engine.viewport_get_size();
    f32_t t = (f32_t)engine.time;
    auto glow = [&](fan::vec2 center, f32_t radius, fan::color color, f32_t strength) {
      std::uint32_t rgb = ((std::uint32_t)std::lround(std::clamp(color.b, 0.f, 1.f) * 255.f) << 16) |
        ((std::uint32_t)std::lround(std::clamp(color.g, 0.f, 1.f) * 255.f) << 8) |
        (std::uint32_t)std::lround(std::clamp(color.r, 0.f, 1.f) * 255.f);
      for (int ring = 40; ring >= 1; --ring) {
        f32_t r = radius * (f32_t)ring / 40.f;
        std::uint32_t alpha = (std::uint32_t)(strength * (f32_t)(41 - ring) * 0.18f);
        list->AddCircleFilled(center, r, (alpha << 24) | rgb, 64);
      }
    };
    glow(vs * fan::vec2(0.2f, 0.28f) + fan::vec2(std::sin(t * 0.06f), std::cos(t * 0.045f)) * vs.x * 0.06f,
      vs.x * 0.42f, accent_color, 1.4f * theme.glow);
    glow(vs * fan::vec2(0.78f, 0.72f) + fan::vec2(std::cos(t * 0.05f + 2.f), std::sin(t * 0.07f + 1.f)) * vs.x * 0.05f,
      vs.x * 0.36f, fan::color(0.35f, 0.55f, 1.f, 1.f), 1.1f * theme.glow);
  }
  void render() {
    if (status == status_e::offline && engine.time >= reconnect_at) {
      connect();
    }
    if (link_retry_at && engine.time >= link_retry_at) {
      link_retry_at = 0;
      if (status == status_e::online && !current) {
        suppress_disconnect = true;
        connect();
      }
    }
    read_bridge();
    render_backdrop();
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
    render_translation_suggest();
    render_settings();
    render_picture_viewer();
    gui::end();
  }

  engine_t engine;
  fan::web::video_decoder_t video;
  std::string video_error;
  // opened with a stream link: its key, whose stream it is once inside, and what to say while there is none
  std::string link_key;
  std::optional<std::uint32_t> link_host;
  bool link_opened = false;
  f64_t link_retry_at = 0;
  std::string link_note;
  theme_t theme;
  fan::color panel_color;
  fan::color accent_color;
  status_e status = status_e::connecting;
  f64_t reconnect_at = 0;
  f64_t retry = 0.5;
  bool suppress_disconnect = false;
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
  // the channel to go back into after a dropped connection (see on_close), and the password it was joined with
  std::optional<std::pair<std::uint16_t, std::string>> rejoin;
  bool rejoin_create = false;
  std::string join_password;
  std::optional<std::uint16_t> lock_prompt;
  std::string lock_password;
  std::string lock_message;
  bool cancelled = false;
  int tab = 0;
  bool narrow = false;
  bool show_chat = false;
  bool settings_open = false;
  std::string settings_search;
  bool settings_search_focus = false;

  fan::json bridge;
  bool sharing = false;
  bool muted = false;
  bool share_audio = true;
  std::vector<transfer_t> transfers;

  // the voice chat: who is in it, who muted, and how loud each one is right now (from the decoded packets)
  struct voice_t {
    bool supported = false;
    bool joined = false;
    bool muted = false;
    bool deafened = false;
    f32_t volume = 1.f;
    std::vector<std::uint32_t> members;
    std::vector<std::uint32_t> muted_members;
    std::map<std::uint32_t, f32_t> levels;
    std::string error;
  } voice;
  std::uint32_t voice_menu = 0;
  f32_t voice_menu_volume = 1.f;

  // notification sounds: the samples are made at 48 kHz from the client's note tables, the volume is baked in
  f32_t notify_volume = 1.f;
  f32_t notify_built_volume = -1.f;
  std::vector<f32_t> notify_pcm[ecps_notify_sound::kind_count];
  std::map<std::uint16_t, std::size_t> user_counts;
  std::set<std::int64_t> notified_offers;
  bool streamers_known = false;
  void play_notify(ecps_notify_sound::kind_e kind) {
    if (notify_volume <= 0.f) {
      return;
    }
    if (notify_built_volume != notify_volume) {
      for (int k = 0; k < ecps_notify_sound::kind_count; ++k) {
        notify_pcm[k] = ecps_notify_sound::pcm((ecps_notify_sound::kind_e)k, notify_volume);
      }
      notify_built_volume = notify_volume;
    }
    auto& samples = notify_pcm[kind];
    if (!samples.empty()) {
      ecps_sound_play((int)kind, samples.data(), (int)(samples.size() / 2));
    }
  }

  std::vector<chat_t> chat;
  bool chat_ready = false;
  std::string chat_input;
  bool chat_scroll = false;
  bool chat_focus = false;
  int chat_unread = 0;
  bool chat_at_bottom = true;
  std::uint32_t chat_menu = 0;
  // the message's id and the reply line it keeps
  std::optional<std::pair<std::uint32_t, std::string>> chat_editing;
  struct chat_reply_t {
    std::uint32_t id;
    std::string name, quote;
  };
  std::optional<chat_reply_t> chat_reply;
  // what a chat command said (/help, a wrong one), under the input
  std::string chat_command_note;

  // ---- translating messages, as the app does (client/gui/chat.h) ----
  // Off by default: every message shows as it was written. A right click on one translates it, and after that the
  // page offers to always translate that person. The original stays, the translation is drawn under it. The
  // gateway asks the service (the browser may not), only for the messages that are translated
  struct translation_t {
    bool pending = true;
    std::string text, detected, error;
  };
  std::unordered_map<std::uint32_t, translation_t> translations;
  // the ones the user hid again, so the automatic translation doesn't bring them back
  std::unordered_set<std::uint32_t> translations_hidden;
  int translation_backend = 0;
  std::string translation_source = "auto";
  std::string translation_target;
  std::string translation_lingva = "https://lingva.ml";
  bool translation_all = false;
  // since when (unix seconds), so turning it on doesn't send a long history to the service
  std::int64_t translation_all_since = 0;
  std::map<std::string, std::int64_t> translation_users;
  std::set<std::string> translation_declined;
  std::optional<std::string> translation_suggest;
  // the hosts' flags by channel (InputControl: they let their viewers drive the mouse and keyboard), and what this
  // page holds down on the host while it has the mouse
  std::unordered_map<std::uint16_t, std::uint8_t> host_flags;
  bool control_captured = false;
  std::vector<std::uint16_t> control_keys;
  std::vector<int> control_buttons;
  fan::vec2i control_last = fan::vec2i(-1, -1);
  // translated because the user asked for that one: a success offers to always translate the person
  std::unordered_set<std::uint32_t> translation_asked;
  struct picture_viewer_t {
    std::string name;
    fan::vec2 size = 0;
    f32_t zoom = 1.f;
    fan::vec2 pan = 0;
    std::uint32_t message_id = 0;
    std::uint32_t from = 0;
  };
  std::optional<picture_viewer_t> picture_viewer;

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
  f64_t stats_at = 0;
  int stats_frames = 0;
  f32_t stats_fps = 0;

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
  EMSCRIPTEN_KEEPALIVE void ecps_on_video(const std::uint8_t* data, int size, int keyframe) {
    app->video.decode({data, (std::size_t)size}, keyframe != 0);
  }
  EMSCRIPTEN_KEEPALIVE void ecps_on_text(const char* text) { app->on_text(text); }
}

int main() {
  ecps_clipboard_init();
  ecps_web_t ecps;
  app = &ecps;
  ecps.video.on_picture = ecps_pip_frame;
  char* link = ecps_link_key();
  ecps.link_key = link ? link : "";
  std::free(link);
  ImGuiPlatformIO& platform = ImGui::GetPlatformIO();
  platform.Platform_GetClipboardTextFn = clipboard_read;
  platform.Platform_SetClipboardTextFn = clipboard_write;
  ecps.name_input = ecps.js("load", "name").get<std::string>();
  fan::json notify_saved = ecps.js("load", "notifyVolume");
  if (notify_saved.is_string()) {
    std::string text = notify_saved.get<std::string>();
    char* end = nullptr;
    f32_t value = std::strtof(text.c_str(), &end);
    if (end != text.c_str()) {
      ecps.notify_volume = value;
    }
  }
  auto load_float = [&](const char* name, f32_t& out) {
    fan::json saved = ecps.js("load", name);
    if (saved.is_string()) {
      std::string text = saved.get<std::string>();
      char* end = nullptr;
      f32_t value = std::strtof(text.c_str(), &end);
      if (end != text.c_str()) {
        out = value;
      }
    }
  };
  load_float("themeBrightness", ecps.theme.background_brightness);
  load_float("themeOpacity", ecps.theme.panel_opacity);
  load_float("themeContrast", ecps.theme.contrast);
  load_float("themeGlow", ecps.theme.glow);
  {
    f32_t style = 0.f;
    load_float("themeStyle", style);
    ecps.theme.style = (int)style;
  }
  fan::json accent = ecps.js("load", "themeAccent");
  if (accent.is_string()) {
    ecps.theme.accent = ecps.color_from_hex(accent.get<std::string>(), ecps.theme.accent);
  }
  ecps.apply_theme();
  ecps.load_translation();
  ecps.load_own_preview();
  ecps.connect();
  ecps.engine.loop([&] {
    ecps.render();
  });
}
