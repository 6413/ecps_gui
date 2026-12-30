// Chat implementation, out of line so a chat edit does not recompile the whole client.
#include "gui_std.h" // precompiled, first
#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <netdb.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
#include "ecps_app.h"

// fan's HTTP client needs libcurl, which its GCC build leaves out. The normal ECPS build is clang (and Windows is
// MSVC), so translation works there; a GCC build says so instead of failing to link.
#if defined(FAN_NETWORK) && (defined(__clang__) || !defined(__GNUC__) || defined(FAN_NETWORK_ENABLE_CURL_ON_GCC))
  #define ECPS_CHAT_TRANSLATION_HTTP 1
#endif

// ---- translation: the small parts around the backends ------------------------------------------------------------
static std::string chat_translation_url_encode(const std::string& text) {
  static const char* hex = "0123456789ABCDEF";
  std::string out;
  out.reserve(text.size() * 3);
  for (unsigned char c : text) {
    if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
      out += (char)c;
    }
    else {
      out += '%';
      out += hex[c >> 4];
      out += hex[c & 0x0f];
    }
  }
  return out;
}

// Google and MyMemory return the usual HTML entities in text that had quotes or ampersands
static std::string chat_translation_unescape(const std::string& text) {
  std::string out;
  out.reserve(text.size());
  for (std::size_t i = 0; i < text.size(); ++i) {
    if (text[i] != '&') {
      out += text[i];
      continue;
    }
    std::size_t close = text.find(';', i + 1);
    if (close == std::string::npos || close - i > 10) {
      out += text[i];
      continue;
    }
    std::string entity = text.substr(i + 1, close - i - 1);
    if (entity == "amp") {
      out += '&';
    }
    else if (entity == "lt") {
      out += '<';
    }
    else if (entity == "gt") {
      out += '>';
    }
    else if (entity == "quot") {
      out += '"';
    }
    else if (entity == "apos" || entity == "#39") {
      out += '\'';
    }
    else if (entity == "nbsp") {
      out += ' ';
    }
    else if (!entity.empty() && entity[0] == '#') {
      std::uint32_t code = 0;
      bool valid = true;
      std::size_t at = 1;
      int base = 10;
      if (at < entity.size() && (entity[at] == 'x' || entity[at] == 'X')) {
        base = 16;
        ++at;
      }
      if (at >= entity.size()) {
        valid = false;
      }
      for (; valid && at < entity.size(); ++at) {
        char c = entity[at];
        int digit = std::isdigit((unsigned char)c) ? c - '0' :
          (base == 16 && std::isxdigit((unsigned char)c) ? std::tolower((unsigned char)c) - 'a' + 10 : -1);
        if (digit < 0 || digit >= base) {
          valid = false;
          break;
        }
        code = code * (std::uint32_t)base + (std::uint32_t)digit;
      }
      if (valid && code && code <= 0x10ffff) {
        if (code < 0x80) {
          out += (char)code;
        }
        else if (code < 0x800) {
          out += (char)(0xc0 | (code >> 6));
          out += (char)(0x80 | (code & 0x3f));
        }
        else if (code < 0x10000) {
          out += (char)(0xe0 | (code >> 12));
          out += (char)(0x80 | ((code >> 6) & 0x3f));
          out += (char)(0x80 | (code & 0x3f));
        }
        else {
          out += (char)(0xf0 | (code >> 18));
          out += (char)(0x80 | ((code >> 12) & 0x3f));
          out += (char)(0x80 | ((code >> 6) & 0x3f));
          out += (char)(0x80 | (code & 0x3f));
        }
      }
      else {
        out += text.substr(i, close - i + 1);
      }
    }
    else {
      out += text.substr(i, close - i + 1);
    }
    i = close;
  }
  return out;
}

// MyMemory takes at most about 500 characters per request. A line is cut at spaces and the pieces are joined again
// with one space; the line breaks themselves are kept.
static std::vector<std::string> chat_translation_split_line(const std::string& line, std::size_t max_bytes) {
  std::vector<std::string> pieces;
  std::string rest = line;
  while (rest.size() > max_bytes) {
    std::size_t cut = max_bytes;
    while (cut > 1 && ((unsigned char)rest[cut] & 0xc0) == 0x80) {
      --cut;
    }
    std::size_t space = rest.rfind(' ', cut);
    if (space != std::string::npos && space > max_bytes / 2) {
      cut = space;
    }
    pieces.push_back(rest.substr(0, cut));
    rest = rest.substr(cut);
    while (!rest.empty() && rest.front() == ' ') {
      rest.erase(rest.begin());
    }
  }
  if (!rest.empty() || pieces.empty()) {
    pieces.push_back(rest);
  }
  return pieces;
}

static std::string chat_translation_base_code(const std::string& code) {
  std::string base = code;
  for (std::size_t i = 0; i < base.size(); ++i) {
    if (base[i] == '-' || base[i] == '_') {
      base.resize(i);
      break;
    }
  }
  for (auto& c : base) {
    c = (char)std::tolower((unsigned char)c);
  }
  return base;
}

static bool chat_translation_same_language(const std::string& a, const std::string& b) {
  return !a.empty() && !b.empty() && chat_translation_base_code(a) == chat_translation_base_code(b);
}

// the address a phone on the same network can open: the first private IPv4 of this computer
static std::string phone_upload_local_ip() {
#if defined(_WIN32)
  WSADATA wsa;
  if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
    return "127.0.0.1";
  }
#endif
  std::string fallback;
  char host[256] = {};
  if (gethostname(host, sizeof(host)) == 0) {
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* result = nullptr;
    if (getaddrinfo(host, nullptr, &hints, &result) == 0) {
      for (auto* it = result; it; it = it->ai_next) {
        auto* ipv4 = (sockaddr_in*)it->ai_addr;
        char text[64] = {};
        if (!inet_ntop(AF_INET, &ipv4->sin_addr, text, sizeof(text))) {
          continue;
        }
        std::string ip = text;
        if (ip.rfind("127.", 0) == 0 || ip.rfind("169.254.", 0) == 0) {
          continue;
        }
        if (ip.rfind("192.168.", 0) == 0 || ip.rfind("10.", 0) == 0) {
          fallback = ip;
          break;
        }
        if (fallback.empty()) {
          fallback = ip;
        }
      }
      freeaddrinfo(result);
    }
  }
  return fallback.empty() ? "127.0.0.1" : fallback;
}

fan::event::runv_t<render_thread_t::ecps_gui_t::chat_translation_fetched_t>
render_thread_t::ecps_gui_t::chat_translation_fetch(std::string text, int backend, std::string source, std::string target,
  std::string lingva_url) {
  chat_translation_fetched_t out;
  if (text.empty()) {
    co_return out;
  }

  if (backend == chat_translation_backend_dummy) {
    // A backend for trying the feature without a network. Every sixth message pretends the service is rate limited,
    // so the error path and Retry are easy to see too.
    static std::atomic<int> calls{0};
    int n = calls.fetch_add(1);
    if (n % 6 == 5) {
      out.error = fan::tr("Dummy backend: rate limited. Try again in a moment.");
      co_return out;
    }
    out.detected = source == "auto" ? "en" : source;
    out.text = "[" + target + "] " + text;
    co_return out;
  }

#if defined(ECPS_CHAT_TRANSLATION_HTTP)
  // A few free services don't like a burst. Two requests can be in flight, and they leave about 400 ms apart.
  static std::atomic<std::int64_t> next_slot{0};
  constexpr std::int64_t slot_ns = 400'000'000;
  std::int64_t now_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
    std::chrono::steady_clock::now().time_since_epoch()).count();
  std::int64_t slot = next_slot.load();
  while (true) {
    std::int64_t when = std::max(now_ns, slot);
    if (next_slot.compare_exchange_weak(slot, when + slot_ns)) {
      if (when > now_ns) {
        co_await fan::co_sleep((std::uint64_t)((when - now_ns) / 1'000'000));
      }
      break;
    }
  }

  fan::network::http::config_t config;
  config.timeout_seconds = 15;
  config.user_agent = "ECPS chat translation";

  if (backend == chat_translation_backend_google) {
    std::string url = "https://clients5.google.com/translate_a/t?client=dict-chrome-ex&sl=" + source + "&tl=" + target +
      "&q=" + chat_translation_url_encode(text);
    auto response = co_await fan::network::http::get(url, config);
    if (!response) {
      out.error = response.error();
      co_return out;
    }
    if (response->status_code != 200) {
      out.error = fan::trf("Google Translate returned HTTP {}", response->status_code);
      co_return out;
    }
    if (response->body.empty() || response->body.front() == '<') {
      out.error = fan::tr("Google Translate refused the request. Try Lingva or MyMemory.");
      co_return out;
    }
    auto parsed = ecps_parse_json(response->body);
    if (!parsed) {
      out.error = fan::tr("Google Translate sent an answer this version cannot read");
      co_return out;
    }
    const fan::json& root = *parsed;
    if (root.is_array() && !root.empty() && root[0].is_array() && !root[0].empty()) {
      const fan::json& first = root[0];
      if (first[0].is_array()) {
        // some answers are split into sentences: [[["one", ...], ["two", ...]]]
        for (const auto& part : first) {
          if (part.is_array() && !part.empty() && part[0].is_string()) {
            out.text += part[0].get<std::string>();
            if (part.size() > 1 && part[1].is_string() && out.detected.empty()) {
              out.detected = part[1].get<std::string>();
            }
          }
        }
      }
      else if (first[0].is_string()) {
        out.text = first[0].get<std::string>();
        if (first.size() > 1 && first[1].is_string()) {
          out.detected = first[1].get<std::string>();
        }
      }
    }
    if (out.text.empty()) {
      out.error = fan::tr("Google Translate returned no text");
      co_return out;
    }
    out.text = chat_translation_unescape(out.text);
    co_return out;
  }

  if (backend == chat_translation_backend_mymemory) {
    std::string result;
    std::size_t line_start = 0;
    bool first_line = true;
    auto translate_piece = [&](const std::string& piece) -> fan::event::runv_t<std::expected<std::string, std::string>> {
      std::string pair = (source == "auto" ? std::string("autodetect") : source) + "|" + target;
      std::string url = "https://api.mymemory.translated.net/get?q=" + chat_translation_url_encode(piece) +
        "&langpair=" + chat_translation_url_encode(pair);
      auto response = co_await fan::network::http::get(url, config);
      if (!response) {
        co_return std::unexpected(response.error());
      }
      if (response->status_code != 200) {
        co_return std::unexpected(fan::trf("MyMemory returned HTTP {}", response->status_code));
      }
      auto parsed = ecps_parse_json(response->body);
      if (!parsed) {
        co_return std::unexpected(std::string(fan::tr("MyMemory sent an answer this version cannot read")));
      }
      const fan::json& root = *parsed;
      int status = 200;
      if (root.contains("responseStatus")) {
        const auto& value = root["responseStatus"];
        if (value.is_number()) {
          status = (int)value.get<double>();
        }
        else if (value.is_string()) {
          try {
            status = std::stoi(value.get<std::string>());
          }
          catch (...) {
            status = 200;
          }
        }
      }
      if (status != 200) {
        std::string detail;
        if (root.contains("responseDetails") && root["responseDetails"].is_string()) {
          detail = root["responseDetails"].get<std::string>();
        }
        if (detail.empty() && root.contains("responseData") && root["responseData"].is_object() &&
          root["responseData"].contains("translatedText") && root["responseData"]["translatedText"].is_string()) {
          detail = root["responseData"]["translatedText"].get<std::string>();
        }
        co_return std::unexpected(detail.empty() ? std::string(fan::tr("MyMemory refused the request")) : detail);
      }
      std::string translated;
      if (root.contains("responseData") && root["responseData"].is_object() &&
        root["responseData"].contains("translatedText") && root["responseData"]["translatedText"].is_string()) {
        translated = root["responseData"]["translatedText"].get<std::string>();
      }
      if (translated.rfind("MYMEMORY WARNING", 0) == 0) {
        co_return std::unexpected(translated);
      }
      if (translated.empty()) {
        co_return std::unexpected(std::string(fan::tr("MyMemory returned no text")));
      }
      if (out.detected.empty() && root.contains("responseData") && root["responseData"].is_object() &&
        root["responseData"].contains("detectedLanguage") && root["responseData"]["detectedLanguage"].is_string()) {
        out.detected = root["responseData"]["detectedLanguage"].get<std::string>();
      }
      co_return chat_translation_unescape(translated);
    };
    while (true) {
      std::size_t line_end = text.find('\n', line_start);
      std::string line = text.substr(line_start, line_end == std::string::npos ? std::string::npos : line_end - line_start);
      if (!first_line) {
        result += '\n';
      }
      first_line = false;
      if (!line.empty()) {
        auto pieces = chat_translation_split_line(line, 450);
        bool first_piece = true;
        for (const auto& piece : pieces) {
          auto translated = co_await translate_piece(piece);
          if (!translated) {
            out.error = translated.error();
            co_return out;
          }
          if (!first_piece) {
            result += ' ';
          }
          result += *translated;
          first_piece = false;
        }
      }
      if (line_end == std::string::npos) {
        break;
      }
      line_start = line_end + 1;
    }
    out.text = std::move(result);
    co_return out;
  }

  if (backend == chat_translation_backend_lingva) {
    if (lingva_url.empty()) {
      out.error = fan::tr("No Lingva address is set");
      co_return out;
    }
    if (lingva_url.find("://") == std::string::npos) {
      lingva_url = "https://" + lingva_url;
    }
    while (!lingva_url.empty() && lingva_url.back() == '/') {
      lingva_url.pop_back();
    }
    std::string url = lingva_url + "/api/v1/" + source + "/" + target + "/" + chat_translation_url_encode(text);
    auto response = co_await fan::network::http::get(url, config);
    if (!response) {
      out.error = response.error();
      co_return out;
    }
    if (response->status_code != 200) {
      out.error = fan::trf("Lingva returned HTTP {} (the public server may be down)", response->status_code);
      co_return out;
    }
    auto parsed = ecps_parse_json(response->body);
    if (!parsed) {
      out.error = fan::tr("Lingva sent an answer this version cannot read");
      co_return out;
    }
    const fan::json& root = *parsed;
    if (root.contains("translation") && root["translation"].is_string()) {
      out.text = root["translation"].get<std::string>();
    }
    if (out.text.empty() && root.contains("error") && root["error"].is_string()) {
      out.error = root["error"].get<std::string>();
      co_return out;
    }
    if (out.text.empty()) {
      out.error = fan::tr("Lingva returned no text");
      co_return out;
    }
    out.text = chat_translation_unescape(out.text);
    co_return out;
  }
#endif

  out.error = fan::tr("This build has no HTTP support. Build the client with clang.");
  co_return out;
}

void render_thread_t::ecps_gui_t::update_phone_upload() {
    auto joined = [this](std::uint16_t id) {
      ecps_backend_t::Protocol_ChannelID_t channel_id;
      channel_id.i = id;
      return ecps_backend.is_channel_joined(channel_id);
    };
    std::uint16_t selected = selected_channel_id.i;
    ecps_backend.web_upload_channel.store(joined(selected) ? selected : (std::uint16_t)-1);
    if (phone_upload_enabled) {
      ecps_backend.web_upload_enabled.store(true);
      if (phone_upload_token.empty()) {
        std::random_device device;
        std::mt19937 generator(device());
        std::uniform_int_distribution<int> digit(0, 15);
        const char* hex = "0123456789abcdef";
        for (int i = 0; i < 24; ++i) {
          phone_upload_token += hex[digit(generator)];
        }
      }
      if (phone_upload_url.empty()) {
        // each step in the log: a phone upload that stopped the program can be followed to where
        fan::print("phone upload: looking up this computer's address");
        phone_upload_url = "http://" + phone_upload_local_ip() + ":52123/" + phone_upload_token;
        fan::print("phone upload: address found");
      }
      if (!phone_upload_started) {
        phone_upload_started = true;
        std::string token = phone_upload_token;
        backend_queue([token]() -> fan::event::task_t {
          fan::print("phone upload: starting the page on port 52123");
          ecps_backend.start_web_upload(52123, token);
          fan::print(ecps_backend.web_upload_enabled.load() ? "phone upload: page started" : "phone upload: the page could not start");
          co_return;
        });
      }
    }
    else {
      ecps_backend.stop_web_upload();
    }
    for (auto& upload : ecps_backend.take_web_uploads()) {
      ecps_backend_t::Protocol_ChannelID_t channel_id;
      channel_id.i = upload.first;
      if (ecps_backend.is_channel_joined(channel_id)) {
        chat_send_files(channel_id, { upload.second });
      }
    }
  }

void render_thread_t::ecps_gui_t::render_emoji_picker() {
    if (!recent_emojis_loaded) {
      recent_emojis_loaded = true;
      if (config.contains("recent_emojis") && config["recent_emojis"].is_array()) {
        for (const auto& value : config["recent_emojis"]) {
          if (value.is_number()) {
            recent_emojis.push_back(value.get<std::uint32_t>());
          }
        }
      }
    }
    fan::vec2 screen = gui::get_io().DisplaySize;
    gui::set_next_window_size(fan::vec2(std::min(gui::get_frame_height() * 13.f, screen.x - 16.f), std::min(gui::get_frame_height() * 12.f, screen.y - 16.f)));
    if (!gui::begin_popup("##emoji_picker")) {
      return;
    }
    struct category_t {
      const char* name;
      std::uint32_t icon; // its tab: the names cut down to "S..." in a picker this narrow
      std::vector<std::pair<std::uint32_t, std::uint32_t>> ranges;
    };
    static const std::vector<category_t> categories = {
      {"Smileys", 0x1F600, {{0x1F600, 0x1F64F}, {0x1F910, 0x1F92F}, {0x1F970, 0x1F97A}, {0x1FAE0, 0x1FAE8}}},
      {"People", 0x1F44B, {{0x1F446, 0x1F450}, {0x1F466, 0x1F487}, {0x1F90C, 0x1F90F}, {0x1F918, 0x1F91F}, {0x1F930, 0x1F93A},
        {0x1F9B0, 0x1F9B9}, {0x1F9CD, 0x1F9DF}, {0x1FAF0, 0x1FAF8}, {0x1F440, 0x1F445}}},
      {"Nature", 0x1F33F, {{0x1F330, 0x1F344}, {0x1F400, 0x1F43F}, {0x1F980, 0x1F9AE}, {0x1FAB0, 0x1FABD}, {0x1F300, 0x1F32C}}},
      {"Food", 0x1F355, {{0x1F345, 0x1F37F}, {0x1F950, 0x1F96F}, {0x1F9C0, 0x1F9CB}, {0x1FAD0, 0x1FADB}, {0x2615, 0x2615}}},
      {"Activities", 0x26BD, {{0x1F380, 0x1F3D3}, {0x1F93C, 0x1F94F}, {0x26BD, 0x26BE}, {0x1FA80, 0x1FA8F}}},
      {"Travel", 0x2708, {{0x1F680, 0x1F6FF}, {0x1F3D4, 0x1F3F0}, {0x1F5FA, 0x1F5FF}}},
      {"Objects", 0x1F4A1, {{0x1F4A0, 0x1F4FF}, {0x1F500, 0x1F579}, {0x1F9E0, 0x1F9FF}, {0x1FA70, 0x1FA7C}, {0x1FA90, 0x1FAAF}}},
      {"Symbols", 0x2764, {{0x2764, 0x2764}, {0x1F493, 0x1F49F}, {0x2600, 0x27BF}, {0x2B00, 0x2BFF}, {0x1F7E0, 0x1F7EB}}},
    };
    f32_t cell = gui::get_frame_height() * 1.25f;
    auto grid = [&](const std::vector<std::uint32_t>& codes) {
      f32_t width = gui::get_content_region_avail().x;
      int columns = std::max(1, (int)(width / cell));
      int index = 0;
      auto* list = gui::get_window_draw_list();
      for (std::uint32_t code : codes) {
        if (index % columns != 0) {
          gui::same_line(0, 0);
        }
        ++index;
        std::string emoji = utf8_of_codepoint(code);
        fan::vec2 at = gui::get_cursor_screen_pos();
        gui::push_id((int)code);
        bool clicked = gui::invisible_button("##emoji", fan::vec2(cell, cell));
        gui::pop_id();
        if (gui::is_item_hovered()) {
          list->add_rect_filled(at, at + fan::vec2(cell, cell), gui::widget_palette.surface_hover, 6.f);
          for (const auto& [name, value] : emoji_shortcodes()) {
            if (value == code) {
              gui::set_tooltip(std::string(":") + name + ":");
              break;
            }
          }
        }
        fan::vec2 text = gui::calc_text_size(emoji);
        list->add_text(at + (fan::vec2(cell, cell) - text) * 0.5f, 0xffffffffu, emoji.c_str());
        if (clicked) {
          chat_input += emoji;
          // the newest first, each once, the last 24
          recent_emojis.erase(std::remove(recent_emojis.begin(), recent_emojis.end(), code), recent_emojis.end());
          recent_emojis.insert(recent_emojis.begin(), code);
          if (recent_emojis.size() > 24) {
            recent_emojis.resize(24);
          }
          fan::json saved = fan::json::array();
          for (std::uint32_t value : recent_emojis) {
            saved.push_back(value);
          }
          write_to_config("recent_emojis", saved);
        }
      }
    };
    if (!recent_emojis.empty()) {
      gui::text_disabled(fan::tr("Recent"));
      grid(recent_emojis);
      gui::separator();
    }
    // as much around each icon as there is room for: they were cut off
    f32_t tab_room = gui::get_content_region_avail().x / categories.size() - gui::get_style().ItemInnerSpacing.x - gui::get_font_size() - 2.f;
    fan::vec2 tab_padding(std::clamp(std::floor(tab_room * 0.5f), 1.f, gui::get_style().FramePadding.x), gui::get_style().FramePadding.y);
    gui::push_style_var(gui::style_var_frame_padding, tab_padding);
    bool categories_open = gui::begin_tab_bar("##emoji_categories");
    gui::pop_style_var();
    if (categories_open) {
      for (const auto& category : categories) {
        gui::push_style_var(gui::style_var_frame_padding, tab_padding);
        bool open = gui::begin_tab_item(utf8_of_codepoint(category.icon) + "##" + category.name, nullptr, gui::tab_item_flags_no_tooltip);
        gui::pop_style_var();
        if (gui::is_item_hovered()) {
          gui::set_tooltip(category.name);
        }
        if (open) {
          gui::text_disabled(category.name);
          // only what the font has: codes in a range without an emoji, or one this font size doesn't carry, are left out
          std::vector<std::uint32_t> codes;
          for (const auto& [first, last] : category.ranges) {
            for (std::uint32_t code = first; code <= last; ++code) {
              if (gui::has_glyph(code)) {
                codes.push_back(code);
              }
            }
          }
          gui::begin_child("##emoji_grid", fan::vec2(0, 0), false);
          grid(codes);
          gui::end_child();
          gui::end_tab_item();
        }
      }
      gui::end_tab_bar();
    }
    gui::end_popup();
  }

void render_thread_t::ecps_gui_t::render_phone_upload_popup() {
    if (phone_upload_popup_requested) {
      phone_upload_popup_requested = false;
      fan::print("phone upload: window opened");
      gui::open_popup("##phone_upload");
    }
    // a set width: an auto sized popup is 0 wide on its first frame, and the wrapped text has nothing to wrap at
    if (gui::is_popup_open("##phone_upload")) {
      gui::set_next_window_size(fan::vec2(gui::get_font_size() * 24.f, 0.f));
    }
    if (!gui::begin_popup("##phone_upload")) {
      return;
    }
    gui::text(fan::tr("Send a picture from your phone"));
    if (gui::settings_switch(fan::tr("Phone upload"), &phone_upload_enabled,
      fan::tr("Pictures taken or picked on the phone go to the channel open in ECPS"))) {
      if (!phone_upload_enabled) {
        ecps_backend.stop_web_upload();
      }
      save_ui_config();
    }
    if (phone_upload_enabled) {
      if (phone_upload_url.empty()) {
        update_phone_upload();
      }
      gui::text_wrapped_disabled(fan::tr("Open this on the phone. Both must be on the same Wi-Fi:"));
      gui::text_wrapped(phone_upload_url);
      if (gui::button(fan::tr("Copy link##phone_upload_copy"))) {
        owner->engine.window.set_clipboard(phone_upload_url);
        gui::notify(fan::tr("Link copied"), gui::notice_e::done);
      }
      if (!ecps_backend.is_channel_joined(selected_channel_id)) {
        settings_warning(fan::tr("Join a channel first: the pictures go to the open channel."));
      }
      settings_hint(fan::tr("If the page does not open, allow ECPS through Windows Firewall."));
    }
    gui::end_popup();
  }


std::string render_thread_t::ecps_gui_t::chat_translation_system_language() {
    const char* names[] = { "LC_ALL", "LC_MESSAGES", "LANGUAGE", "LANG" };
    for (const char* name : names) {
      const char* value = std::getenv(name);
      if (!value || !*value) {
        continue;
      }
      std::string code = value;
      auto stop = code.find_first_of(".:@");
      if (stop != std::string::npos) {
        code.resize(stop);
      }
      auto dash = code.find('-');
      if (dash != std::string::npos) {
        code.resize(dash);
      }
      auto underscore = code.find('_');
      if (underscore != std::string::npos) {
        code.resize(underscore);
      }
      for (auto& c : code) {
        c = (char)std::tolower((unsigned char)c);
      }
      if (code == "c" || code == "posix") {
        continue;
      }
      for (const auto& language : chat_translation_languages()) {
        if (code == language.code) {
          return code;
        }
      }
      if (code.size() > 2) {
        code.resize(2);
        for (const auto& language : chat_translation_languages()) {
          if (code == language.code) {
            return code;
          }
        }
      }
    }
    return "en";
  }

void render_thread_t::ecps_gui_t::chat_translation_load() {
    if (chat_translation_loaded) {
      return;
    }
    chat_translation_loaded = true;
    chat_translation_target = chat_translation_system_language();
    std::int64_t now = (std::int64_t)std::time(nullptr);
    // only messages from here on are translated by themselves: a saved setting must not send a whole history to a
    // free service the moment a channel opens
    chat_translation_auto_since = now - 30;
    auto known_language = [](const std::string& code, bool allow_auto) {
      if (allow_auto && code == "auto") {
        return true;
      }
      for (const auto& language : chat_translation_languages()) {
        if (code == language.code) {
          return true;
        }
      }
      return false;
    };
    if (config.contains("translation") && config["translation"].is_object()) {
      const fan::json& saved = config["translation"];
      chat_translation_backend = std::clamp((int)saved.value("backend", 0.0), 0, (int)chat_translation_backend_count - 1);
      if (saved.contains("source") && saved["source"].is_string()) {
        chat_translation_source = saved["source"].get<std::string>();
      }
      if (saved.contains("target") && saved["target"].is_string()) {
        chat_translation_target = saved["target"].get<std::string>();
      }
      chat_translation_auto_all = saved.value("auto_all", false);
      if (saved.contains("lingva_url") && saved["lingva_url"].is_string()) {
        std::string url = saved["lingva_url"].get<std::string>();
        if (!url.empty()) {
          chat_translation_lingva_url = std::move(url);
        }
      }
      if (saved.contains("users") && saved["users"].is_array()) {
        for (const auto& item : saved["users"]) {
          if (!item.is_string()) {
            continue;
          }
          std::string name = item.get<std::string>();
          std::string key = chat_translation_user_key(name);
          if (key.empty()) {
            continue;
          }
          chat_translation_users.insert(key);
          chat_translation_user_labels[key] = name;
          chat_translation_user_since[key] = now - 30;
        }
      }
      if (saved.contains("declined") && saved["declined"].is_array()) {
        for (const auto& item : saved["declined"]) {
          if (item.is_string()) {
            std::string key = chat_translation_user_key(item.get<std::string>());
            if (!key.empty()) {
              chat_translation_declined.insert(std::move(key));
            }
          }
        }
      }
    }
    if (chat_translation_source != "auto" && !known_language(chat_translation_source, false)) {
      chat_translation_source = "auto";
    }
    if (!known_language(chat_translation_target, false)) {
      chat_translation_target = chat_translation_system_language();
    }
    if (chat_translation_auto_all) {
      chat_translation_auto_since = now - 30;
    }
  }

void render_thread_t::ecps_gui_t::chat_translation_save() {
    fan::json saved = fan::json::object();
    saved["backend"] = chat_translation_backend;
    saved["source"] = chat_translation_source;
    saved["target"] = chat_translation_target;
    saved["auto_all"] = chat_translation_auto_all;
    saved["lingva_url"] = chat_translation_lingva_url;
    std::vector<std::pair<std::string, std::string>> people;
    for (const auto& [key, label] : chat_translation_user_labels) {
      if (chat_translation_users.contains(key)) {
        people.emplace_back(label, key);
      }
    }
    for (const auto& key : chat_translation_users) {
      if (!chat_translation_user_labels.contains(key)) {
        people.emplace_back(key, key);
      }
    }
    std::sort(people.begin(), people.end());
    fan::json users = fan::json::array();
    for (const auto& person : people) {
      users.push_back(person.first);
    }
    saved["users"] = users;
    fan::json declined = fan::json::array();
    std::vector<std::string> declined_keys(chat_translation_declined.begin(), chat_translation_declined.end());
    std::sort(declined_keys.begin(), declined_keys.end());
    for (const auto& key : declined_keys) {
      declined.push_back(key);
    }
    saved["declined"] = declined;
    write_to_config("translation", saved);
  }

bool render_thread_t::ecps_gui_t::chat_translation_auto_for(const ecps_backend_t::chat_message_t& message) const {
    // one's own messages only when everything is translated
    if (!chat_translation_auto_all && message.from == (std::uint32_t)ecps_backend.session_id.i) {
      return false;
    }
    std::string key = chat_translation_user_key(message.name);
    if (key.empty()) {
      return false;
    }
    bool on = false;
    std::int64_t since = 0;
    if (chat_translation_auto_all) {
      on = true;
      since = chat_translation_auto_since;
    }
    else if (auto it = chat_translation_user_since.find(key); it != chat_translation_user_since.end()) {
      on = true;
      since = it->second;
    }
    else if (chat_translation_users.contains(key)) {
      on = true;
    }
    if (!on) {
      return false;
    }
    // server clocks can be a few seconds off: a message sent just before the switch still counts
    return message.time == 0 || message.time + 5 >= since;
  }

std::string render_thread_t::ecps_gui_t::chat_translation_key(const ecps_backend_t::Protocol_ChannelID_t& channel_id,
  const ecps_backend_t::chat_message_t& message, const std::string& text) const {
    return std::to_string((unsigned)channel_id.i) + ":" + std::to_string(message.id) + ":" +
      std::to_string(chat_translation_backend) + ":" + chat_translation_source + ":" + chat_translation_target + ":" +
      std::to_string(std::hash<std::string>{}(text));
  }

void render_thread_t::ecps_gui_t::chat_translation_ensure(const ecps_backend_t::Protocol_ChannelID_t& channel_id,
  const ecps_backend_t::chat_message_t& message, const std::string& text, bool manual, bool force) {
    chat_translation_load();
    if (text.empty()) {
      return;
    }
    if (!manual && chat_translation_source != "auto" && chat_translation_source == chat_translation_target) {
      return;
    }
    std::string key = chat_translation_key(channel_id, message, text);
    std::lock_guard<std::mutex> lock(chat_translation_mutex);
    auto found = chat_translation_entries.find(key);
    if (found != chat_translation_entries.end()) {
      if (found->second.in_flight) {
        return;
      }
      bool retry = force || (manual && !found->second.error.empty());
      if (!retry) {
        if (manual) {
          found->second.manual = true;
        }
        return;
      }
      found->second = chat_translation_entry_t{};
    }
    chat_translation_entry_t& entry = chat_translation_entries[key];
    entry.pending = true;
    entry.manual = manual;
    entry.text = text;
    entry.backend = chat_translation_backend;
    entry.source = chat_translation_source;
    entry.target = chat_translation_target;
    entry.created = std::chrono::steady_clock::now();
    chat_translation_queue.push_back(key);
  }

void render_thread_t::ecps_gui_t::chat_translation_pump() {
    chat_translation_load();
    while (chat_translation_inflight.load(std::memory_order_relaxed) < 2) {
      bool have_request = false;
      std::string key;
      chat_translation_entry_t request;
      {
        std::lock_guard<std::mutex> lock(chat_translation_mutex);
        while (!chat_translation_queue.empty()) {
          key = chat_translation_queue.front();
          chat_translation_queue.pop_front();
          auto found = chat_translation_entries.find(key);
          if (found == chat_translation_entries.end() || !found->second.pending || found->second.in_flight) {
            continue;
          }
          found->second.in_flight = true;
          request = found->second;
          have_request = true;
          break;
        }
      }
      if (!have_request) {
        break;
      }
      chat_translation_inflight.fetch_add(1, std::memory_order_relaxed);
      std::string lingva_url = chat_translation_lingva_url;
      backend_queue([this, key, request, lingva_url]() -> fan::event::task_t {
        chat_translation_fetched_t fetched;
        try {
          fetched = co_await chat_translation_fetch(request.text, request.backend, request.source, request.target, lingva_url);
        }
        catch (const std::exception& e) {
          fetched.error = e.what();
        }
        catch (...) {
          fetched.error = fan::tr("Translation failed");
        }
        {
          std::lock_guard<std::mutex> lock(chat_translation_mutex);
          auto found = chat_translation_entries.find(key);
          if (found != chat_translation_entries.end()) {
            found->second.pending = false;
            found->second.in_flight = false;
            found->second.translated = std::move(fetched.text);
            found->second.detected = std::move(fetched.detected);
            found->second.error = std::move(fetched.error);
          }
        }
        chat_translation_inflight.fetch_sub(1, std::memory_order_relaxed);
        co_return;
      });
    }
  }

render_thread_t::ecps_gui_t::chat_translation_view_t render_thread_t::ecps_gui_t::chat_translation_view(
  const ecps_backend_t::Protocol_ChannelID_t& channel_id, const ecps_backend_t::chat_message_t& message,
  const std::string& text) {
    chat_translation_view_t view;
    std::string key = chat_translation_key(channel_id, message, text);
    std::lock_guard<std::mutex> lock(chat_translation_mutex);
    auto found = chat_translation_entries.find(key);
    if (found == chat_translation_entries.end()) {
      return view;
    }
    view.found = true;
    view.pending = found->second.pending;
    view.manual = found->second.manual;
    view.hidden = found->second.hidden;
    view.translated = found->second.translated;
    view.detected = found->second.detected;
    view.error = found->second.error;
    return view;
  }

void render_thread_t::ecps_gui_t::render_chat_translation(const ecps_backend_t::Protocol_ChannelID_t& channel_id,
  const ecps_backend_t::chat_message_t& message, const std::string& text) {
    chat_translation_view_t view = chat_translation_view(channel_id, message, text);
    if (!view.found || view.hidden) {
      return;
    }
    if (!view.error.empty()) {
      if (!view.manual) {
        return;
      }
      std::string line = fan::trf("Translation failed: {}", view.error);
      gui::text_wrapped_disabled(line);
      chat_add_line(line, "\n", true, gui::get_item_rect_min(), gui::get_item_rect_max());
      return;
    }
    if (view.pending) {
      if (!view.manual) {
        return;
      }
      std::string line = fan::tr("Translating...");
      gui::text_disabled(line);
      chat_add_line(line, "\n", true, gui::get_item_rect_min(), gui::get_item_rect_max());
      return;
    }
    if (view.translated.empty()) {
      return;
    }
    bool same_text = view.translated == text;
    bool same_language = chat_translation_same_language(view.detected, chat_translation_target);
    if (same_text || same_language) {
      if (!view.manual) {
        return;
      }
      std::string line = same_language && !view.detected.empty()
        ? fan::trf("Already in {}", chat_translation_language_name(chat_translation_target)) : std::string(fan::tr("No translation needed"));
      gui::text_wrapped_disabled(line);
      chat_add_line(line, "\n", true, gui::get_item_rect_min(), gui::get_item_rect_max());
      return;
    }
    std::string label = view.detected.empty() ? std::string(fan::tr("Translated")) : fan::trf("Translated from {}", chat_translation_language_name(view.detected));
    gui::dummy(fan::vec2(0, 2.f));
    fan::vec2 label_at = gui::get_cursor_screen_pos();
    gui::text(fan::color(0.58f, 0.68f, 0.88f, 1.f), label);
    chat_add_line(label, "\n", true, gui::get_item_rect_min(), gui::get_item_rect_max());
    chat_plain_lines(view.translated, std::to_string(message.id) + "_tr");
    fan::vec2 bottom = gui::get_cursor_screen_pos();
    gui::get_window_draw_list()->add_rect_filled(fan::vec2(label_at.x - 7.f, label_at.y),
      fan::vec2(label_at.x - 5.f, bottom.y - 2.f), accent_alpha(accent_u32, 0x90), 1.f);
  }

void render_thread_t::ecps_gui_t::chat_translation_offer_always(const std::string& name) {
    std::string key = chat_translation_user_key(name);
    if (key.empty()) {
      return;
    }
    chat_translation_users.insert(key);
    chat_translation_user_labels[key] = name;
    chat_translation_user_since[key] = (std::int64_t)std::time(nullptr) - 10;
    chat_translation_declined.erase(key);
    chat_translation_save();
  }

void render_thread_t::ecps_gui_t::render_chat_translation_suggest() {
    if (chat_translate_suggest_requested) {
      chat_translate_suggest_requested = false;
      gui::open_popup("##translate_suggest");
    }
    if (gui::is_popup_open("##translate_suggest")) {
      gui::set_next_window_size(fan::vec2(gui::get_font_size() * 26.f, 0.f));
    }
    if (!gui::begin_popup("##translate_suggest")) {
      return;
    }
    std::string actual = chat_translate_suggest_name;
    std::string name = actual.empty() ? std::string(fan::tr("this person")) : actual;
    gui::text(fan::trf("Always translate messages from {}?", name));
    gui::text_wrapped_disabled(fan::tr("Their messages will show the translation under the original. You can stop this in Settings > Chat."));
    if (gui::primary_button(fan::tr("Always translate##translate_suggest_yes"))) {
      if (!actual.empty()) {
        chat_translation_offer_always(actual);
      }
      gui::close_current_popup();
    }
    gui::same_line();
    if (gui::button(fan::tr("Not now##translate_suggest_no"))) {
      if (!chat_translate_suggest_user.empty()) {
        chat_translation_declined.insert(chat_translate_suggest_user);
        chat_translation_save();
      }
      gui::close_current_popup();
    }
    gui::end_popup();
  }

void render_thread_t::ecps_gui_t::render_chat_settings_tab() {
    chat_translation_load();
    gui::push_style_var(gui::style_var_item_spacing, fan::vec2(8.f, settings_space(2.f)));
    gui::push_style_var(gui::style_var_frame_padding, fan::vec2(gui::get_style().FramePadding.x,
      std::max(gui::get_style().FramePadding.y, gui::get_font_size() * 0.22f)));
    gui::push_style_var(gui::style_var_frame_rounding, 5.f);

    settings_section_icon(icon_e::chat, fan::tr("PICTURES YOU SEND"));
    if (gui::settings_switch(fan::tr("Compress pictures"), &picture_compress,
      fan::tr("On: pictures go as WebP at the quality below, much smaller and faster to send. Off: lossless, exactly as they are"))) {
      picture_compress_asked = true; // picked here: the first send doesn't ask
      save_ui_config();
    }
    if (picture_compress) {
      gui::settings_row(fan::tr("Quality"), [&] {
        gui::set_next_item_width(-1.f);
        if (gui::slider("##picture_quality", &picture_quality, 1, 100)) {
          picture_quality = std::clamp(picture_quality, 1, 100);
        }
        if (gui::is_item_deactivated_after_edit()) {
          save_ui_config();
        }
      });
      settings_hint(fan::tr("100 is nearly lossless, 80 looks the same to most eyes. GIFs and WebPs go as they are, and so does a picture the WebP would not make smaller."));
    }

    settings_section_icon(icon_e::chat, fan::tr("TRANSLATION"));
#if !defined(ECPS_CHAT_TRANSLATION_HTTP)
    settings_warning(fan::tr("This build has no HTTP client: translation needs a clang build."));
#endif
    if (gui::settings_switch(fan::tr("Auto-translate all messages"), &chat_translation_auto_all,
      fan::tr("Translate every new message in every channel. Off by default: right-click one message to translate it."))) {
      chat_translation_auto_since = (std::int64_t)std::time(nullptr) - 10;
      chat_translation_save();
    }

    int backend = std::clamp(chat_translation_backend, 0, (int)chat_translation_backend_count - 1);
    gui::settings_row(fan::tr("Backend"), [&] {
      if (gui::begin_combo("##translation_backend", chat_translation_backend_name(backend))) {
        for (int i = 0; i < (int)chat_translation_backend_count; ++i) {
          gui::push_id(i);
          if (gui::selectable(chat_translation_backend_name(i), i == backend)) {
            chat_translation_backend = i;
            chat_translation_save();
          }
          gui::pop_id();
        }
        gui::end_combo();
      }
    });

    auto language_combo = [&](const char* id, std::string& code, bool allow_auto) {
      std::string preview = allow_auto && code == "auto" ? std::string(fan::tr("Detect automatically")) : chat_translation_language_name(code);
      if (gui::begin_combo(id, preview)) {
        if (allow_auto) {
          if (gui::selectable(fan::tr("Detect automatically"), code == fan::tr("auto"))) {
            code = "auto";
            chat_translation_save();
          }
        }
        for (const auto& language : chat_translation_languages()) {
          gui::push_id(language.code);
          if (gui::selectable(fan::tr(language.name), code == language.code)) {
            code = language.code;
            chat_translation_save();
          }
          gui::pop_id();
        }
        gui::end_combo();
      }
    };
    gui::settings_row(fan::tr("From"), [&] { language_combo("##translation_source", chat_translation_source, true); });
    gui::settings_row(fan::tr("Translate to"), [&] { language_combo("##translation_target", chat_translation_target, false); });
    if (chat_translation_source != "auto" && chat_translation_source == chat_translation_target) {
      settings_warning(fan::tr("From and Translate to are the same language: nothing needs translating."));
    }

    if (backend == chat_translation_backend_google) {
      settings_hint(fan::tr("Free Google Translate endpoint. Busy networks can be refused; Lingva or MyMemory may work then."));
    }
    else if (backend == chat_translation_backend_lingva) {
      gui::settings_row(fan::tr("Lingva server"), [&] {
        gui::input_text("##translation_lingva_url", &chat_translation_lingva_url);
        if (gui::is_item_deactivated_after_edit()) {
          chat_translation_save();
        }
      });
      settings_hint(fan::tr("Public Lingva servers come and go. An address of your own can be used here if the default one is down."));
    }
    else if (backend == chat_translation_backend_mymemory) {
      settings_hint(fan::tr("Free MyMemory: about 5,000 characters a day. Longer messages are sent in pieces."));
    }
    else {
      settings_hint(fan::tr("Test backend: no network. Every sixth message pretends the service is rate limited."));
    }
    settings_hint(fan::tr("Only messages that are translated are sent to the service. The original stays in the chat."));
    settings_hint(fan::tr("Right-click a message and choose Translate this message. ECPS then offers to always translate that person."));

    std::vector<std::pair<std::string, std::string>> people;
    for (const auto& [key, label] : chat_translation_user_labels) {
      if (chat_translation_users.contains(key)) {
        people.emplace_back(label, key);
      }
    }
    if (!people.empty()) {
      std::sort(people.begin(), people.end());
      gui::spacing();
      gui::text_disabled(fan::tr("Always translated"));
      std::vector<std::string> removed;
      for (const auto& [label, key] : people) {
        gui::push_id(key);
        gui::text(label);
        gui::same_line(0, 8.f);
        if (gui::button(fan::tr("Stop##translation_stop"))) {
          removed.push_back(key);
        }
        gui::pop_id();
      }
      for (const auto& key : removed) {
        chat_translation_users.erase(key);
        chat_translation_user_labels.erase(key);
        chat_translation_user_since.erase(key);
      }
      if (!removed.empty()) {
        chat_translation_save();
      }
    }
    gui::pop_style_var(3);
  }

void render_thread_t::ecps_gui_t::render_chat_tab(ecps_backend_t::Protocol_ChannelID_t channel_id) {
    chat_tab_seen_at = std::chrono::steady_clock::now();
    chat_url_clicked = false;
    chat_translation_load();
    chat_translation_pump();
    if (!ecps_backend.chat_known(channel_id)) {
      gui::text_wrapped_disabled(fan::tr("Connecting to the chat... If this stays, the server is too old for chat and needs updating."));
      return;
    }

    // a pasted picture was saved off the render thread: it waits above the input now
    for (auto& image : clipboard_image_take()) {
      chat_pending_files.push_back(std::move(image));
      chat_focus_input = true;
    }

    // dropped or attached files wait above the input for Enter or Send
    if (!chat_dropped_files.empty()) {
      chat_pending_files.insert(chat_pending_files.end(), chat_dropped_files.begin(), chat_dropped_files.end());
      chat_dropped_files.clear();
      chat_focus_input = true;
    }

    auto messages = ecps_backend.chat_of(channel_id);
    chat_viewer_list.clear(); // the messages put their pictures in as they are drawn
    render_chat_pins(channel_id, messages);
    bool replying = chat_reply_id != 0 && chat_reply_channel == (std::uint32_t)channel_id.i;
    // the input grows with its lines, up to six
    std::size_t input_lines = std::clamp<std::size_t>(1 + (std::size_t)std::count(chat_input.begin(), chat_input.end(), '\n'), 1, 6);
    f32_t input_box = input_lines * gui::get_text_line_height() + gui::get_style().FramePadding.y * 2;
    constexpr f32_t field_gap = 8.f; // between the last message and the field
    f32_t input_height = input_box + gui::get_style().ItemSpacing.y * 2 + field_gap;
    if (!chat_pending_files.empty()) {
      input_height += chat_pending_height + gui::get_style().ItemSpacing.y;
    }
    if (replying) {
      input_height += gui::get_frame_height() + gui::get_style().ItemSpacing.y;
    }
    fan::vec2 avail = gui::get_content_region_avail();
    chat_lines.clear();
    if (gui::begin_child("##chat_log", fan::vec2(0, std::max(avail.y - input_height, 80.f)), false)) {
      if (messages.empty()) {
        gui::empty_state(icon_e::chat, fan::tr("No messages yet"), fan::tr("Text, pasted text and files go to everyone in this channel."));
      }
      std::uint32_t last_from = (std::uint32_t)-1;
      std::int64_t last_time = 0;
      bool first_group = true;
      std::int64_t last_day = -1;
      f32_t text_indent = chat_text_indent();
      std::vector<chat_pin_t> pins = chat_pins(messages);
      std::uint32_t hovered_now = 0;
      // also while a button is held down: otherwise pressing one made the log "not hovered", the toolbar went away
      // before the mouse came up, and the click never finished
      bool log_hovered = gui::is_window_hovered(gui::hovered_flags_child_windows | gui::hovered_flags_allow_when_blocked_by_active_item);
      for (const auto& message : messages) {
        // a run of messages from the same person within a few minutes shares one name line
        chat_line_message = message.id;
        chat_line_number = 0;
        chat_tag_t tag = chat_parse_tag(message.text);
        bool translatable = (tag.kind == chat_tag_t::none || tag.kind == chat_tag_t::reply) &&
          tag.body.rfind("[file] ", 0) != 0 && tag.body.find_first_not_of(" \t\r\n") != std::string::npos;
        if (translatable && chat_translation_auto_for(message)) {
          chat_translation_ensure(channel_id, message, tag.body, false);
        }
        // another day: its name in the middle of a line
        if (std::int64_t day = chat_day(message.time); day != last_day) {
          last_day = day;
          last_from = (std::uint32_t)-1;
          std::string label = chat_day_label(message.time);
          gui::dummy(fan::vec2(0.f, gui::get_font_size() * 0.3f));
          fan::vec2 at = gui::get_cursor_screen_pos();
          f32_t width = gui::get_content_region_avail().x;
          fan::vec2 size = gui::calc_text_size(label);
          f32_t x = at.x + (width - size.x) * 0.5f;
          f32_t mid = at.y + size.y * 0.5f;
          auto* list = gui::get_window_draw_list();
          list->add_line(fan::vec2(at.x, mid), fan::vec2(x - 10.f, mid), gui::tone::line, 1.f);
          list->add_line(fan::vec2(x + size.x + 10.f, mid), fan::vec2(at.x + width, mid), gui::tone::line, 1.f);
          list->add_text(fan::vec2(x, at.y), gui::get_color_u32(gui::col_text_disabled), label.c_str());
          gui::dummy(fan::vec2(width, size.y));
          first_group = true;
        }
        // a pin or unpin is a short grey line of its own, a click on a pin goes to the message
        if (tag.kind == chat_tag_t::pin || tag.kind == chat_tag_t::unpin) {
          gui::spacing();
          std::string line = tag.kind == chat_tag_t::pin ? fan::trf("{} pinned: {}", message.name, tag.quote) : fan::trf("{} unpinned a message", message.name);
          gui::text_disabled(line);
          if (tag.kind == chat_tag_t::pin && gui::is_item_hovered()) {
            gui::set_mouse_cursor(gui::mouse_cursor_hand);
            gui::set_tooltip(fan::tr("Go to the message"));
            if (fan::window::is_mouse_clicked(0)) {
              chat_jump_id = tag.id;
              chat_url_clicked = true;
            }
          }
          chat_add_line(line, "\n", true, gui::get_item_rect_min(), gui::get_item_rect_max());
          last_from = (std::uint32_t)-1;
          continue;
        }
        if (message.from != last_from || message.time - last_time > 300) {
          // a blank line between messages, so a new message never reads as another line of the last one
          if (!first_group) {
            gui::dummy(fan::vec2(0.f, gui::get_text_line_height() * 0.6f));
          }
          first_group = false;
          gui::spacing();
          bool mine = ecps_backend.is_own_chat(channel_id, message.from, message.id, message.time);
          // their picture in the column at the left, the name beside it: it or the name opens their profile
          std::uint32_t profile_id = ecps_backend.profile_of_message(channel_id, message.id);
          f32_t avatar_size = chat_avatar_size();
          fan::vec2 avatar_at = gui::get_cursor_screen_pos();
          bool open_card = render_avatar("##avatar" + std::to_string(message.id), profile_id, message.name, avatar_size, mine);
          gui::set_cursor_screen_pos(avatar_at + fan::vec2(text_indent, 0.f));
          {
            gui::text_scale_t bold(1.f, gui::font::bold);
            gui::text(fan::color(0.9f, 0.9f, 0.9f, 1.f), message.name);
          }
          fan::vec2 name_min = gui::get_item_rect_min();
          if (gui::is_item_hovered()) {
            gui::set_mouse_cursor(gui::mouse_cursor_hand);
            open_card |= fan::window::is_mouse_clicked(0);
          }
          if (open_card) {
            open_profile(profile_id, message.from, false, message.name, mine);
          }
          std::string time = chat_time_label(message.time);
          // right after the name: at the far edge it was under the message's buttons
          gui::same_line(0, 8.f);
          gui::text_disabled(time);
          chat_add_line(message.name + "  " + time, "\n", true, name_min, gui::get_item_rect_max());
        }
        last_from = message.from;
        last_time = message.time;
        if (chat_jump_id == message.id) {
          gui::set_scroll_here_y();
          chat_jump_id = 0;
          chat_flash_id = message.id;
          chat_flash_at = std::chrono::steady_clock::now();
        }
        bool pinned = std::find_if(pins.begin(), pins.end(), [&](const chat_pin_t& p) { return p.id == message.id; }) != pins.end();
        fan::vec2 top = gui::get_cursor_screen_pos();
        f32_t row_right = top.x + gui::get_content_region_avail().x;
        // the text a little in from the name, so where one person's run starts is easy to see
        gui::indent(text_indent);
        if (tag.kind == chat_tag_t::reply) {
          render_chat_reply_quote(tag);
        }
        render_chat_text(tag.body, message.id, message.from);
        if (translatable) {
          render_chat_translation(channel_id, message, tag.body);
        }
        if (chat_reply_request == message.id) {
          chat_reply_request = 0;
          chat_reply_id = message.id;
          chat_reply_channel = (std::uint32_t)channel_id.i;
          chat_reply_name = message.name;
          chat_reply_quote = chat_snippet(tag.body);
          chat_edit_id = 0;
          chat_focus_input = true;
        }
        if (message.edited) {
          gui::text_disabled(fan::tr("(edited)"));
        }
        gui::unindent(text_indent);
        if (chat_hover_id == message.id) {
          render_chat_message_buttons(channel_id, message, tag, pinned, top);
        }
        fan::vec2 bottom(row_right, gui::get_cursor_screen_pos().y);
        top.x += text_indent - 8.f; // the marks beside the words, not beside the picture
        auto* list = gui::get_window_draw_list();
        // the message a reply is being written to, lit while the input says Replying to. A translucent overlay and
        // a border, drawn after the text like the flash so the words stay readable
        if (replying && chat_reply_channel == (std::uint32_t)channel_id.i && message.id == chat_reply_id) {
          list->add_rect_filled(top - fan::vec2(0, 2.f), bottom, 0x30ff6699u, 4.f);
          list->add_rect(top - fan::vec2(0, 2.f), bottom, 0xa0ff6699u, 4.f, 0, 1.5f);
          list->add_rect_filled(fan::vec2(top.x - 2.f, top.y), fan::vec2(top.x + 1.f, bottom.y - 3.f), 0xffff6699u, 2.f);
        }
        // the toolbar can reach below a one-line message, so the mouse on it still counts as over the message
        fan::vec2 hover_bottom(bottom.x, std::max(bottom.y, top.y + gui::get_frame_height()));
        if (log_hovered && gui::is_mouse_hovering_rect(top - fan::vec2(0, 2.f), hover_bottom)) {
          hovered_now = message.id;
          // only a thin line at the left, a filled background over the whole message was too loud
          if (!pinned) {
            list->add_rect_filled(fan::vec2(top.x, top.y), fan::vec2(top.x + 2.f, bottom.y - 3.f), 0x30ffffffu, 1.f);
          }
        }
        if (pinned) {
          list->add_rect_filled(fan::vec2(top.x, top.y), fan::vec2(top.x + 2.f, bottom.y - 3.f), 0xff40b0ffu, 1.f);
        }
        if (chat_flash_id == message.id) {
          f32_t t = std::chrono::duration<f32_t>(std::chrono::steady_clock::now() - chat_flash_at).count();
          if (t < 1.6f) {
            std::uint32_t alpha = (std::uint32_t)(0x50 * (1.f - t / 1.6f));
            list->add_rect_filled(top - fan::vec2(0, 2.f), bottom, (alpha << 24) | (accent_hover_u32 & 0x00ffffffu), 4.f);
          }
          else {
            chat_flash_id = 0;
          }
        }
      }
      // new messages, or another channel opened: down to the newest
      std::uint64_t revision = ecps_backend.chat_revision.load();
      // a picture that came in grows the log: followed down only when the log was near the bottom already
      bool picture_down = chat_scroll_down && gui::get_scroll_y() >= gui::get_scroll_max_y() - 700.f;
      chat_scroll_down = false;
      // scrolled up to read, new messages leave the log where it is (one's own still goes down)
      bool near_bottom = gui::get_scroll_y() >= gui::get_scroll_max_y() - 60.f;
      bool channel_changed = chat_seen_channel != (std::uint32_t)channel_id.i;
      bool new_messages = revision != chat_seen_revision;
      bool mine_last = !messages.empty() && messages.back().from == (std::uint32_t)ecps_backend.session_id.i;
      if (channel_changed) {
        chat_new_below = 0;
        chat_newest_id = 0;
      }
      // was at the bottom and not scrolled up since: a line that grew the log (a translation) keeps it at the bottom
      f32_t scroll_y = gui::get_scroll_y();
      bool follow = chat_at_bottom && !channel_changed && scroll_y >= chat_last_scroll_y - 1.f && scroll_y < gui::get_scroll_max_y();
      bool going_down = picture_down || channel_changed || chat_jump_latest || follow || (new_messages && (near_bottom || mine_last));
      chat_at_bottom = going_down || scroll_y >= gui::get_scroll_max_y() - 2.f;
      chat_last_scroll_y = scroll_y;
      if (going_down) {
        gui::set_scroll_here_y();
        chat_new_below = 0;
        chat_jump_latest = false;
      }
      else if (new_messages) {
        for (const auto& message : messages) {
          chat_new_below += message.id > chat_newest_id;
        }
      }
      else if (near_bottom) {
        chat_new_below = 0;
      }
      chat_seen_revision = revision;
      chat_seen_channel = (std::uint32_t)channel_id.i;
      if (!messages.empty()) {
        chat_newest_id = std::max(chat_newest_id, messages.back().id);
      }
      if (!near_bottom && !channel_changed) {
        std::string label = chat_new_below > 0 ? (chat_new_below == 1 ? fan::trf("{} new message", 1) : fan::trf("{} new messages", chat_new_below))
          : std::string(fan::tr("Jump to latest"));
        fan::vec2 window_at = gui::get_window_pos();
        fan::vec2 window_size = gui::get_window_size();
        if (gui::jump_down_button("##chat_jump_latest", label, window_at + fan::vec2(window_size.x * 0.5f, window_size.y - 10.f), chat_new_below > 0)) {
          chat_jump_latest = true;
        }
      }
      // the click came after the message it points to was drawn this frame (a reply points to an earlier one), so it
      // gets one more frame to find it. A message no longer kept here goes nowhere
      if (chat_jump_id != 0 && !chat_jump_retried) {
        chat_jump_retried = true;
      }
      else {
        chat_jump_id = 0;
        chat_jump_retried = false;
      }
      chat_hover_id = hovered_now;
      chat_update_mark(messages);
      render_chat_message_menu(channel_id, messages, pins);
    }
    gui::end_child();

    render_chat_pending_files();

    bool editing = chat_edit_id != 0 && chat_edit_channel == (std::uint32_t)channel_id.i;
    if (editing) {
      gui::align_text_to_frame_padding();
      gui::text_disabled(fan::tr("Editing your message"));
      gui::same_line();
      gui::set_cursor_pos_x(gui::get_cursor_pos_x() + std::max(0.f, gui::get_content_region_avail().x - gui::get_frame_height()));
      // Escape in the input leaves it, the words typed so far go
      if (gui::icon_button("##chat_edit_cancel", icon_e::close, fan::tr("Stop editing (Esc)"), gui::get_frame_height()) ||
        (chat_input_active && owner->engine.window.is_key_clicked(fan::key_escape))) {
        owner->engine.use_settings_key();
        chat_edit_id = 0;
        chat_input.clear();
        editing = false;
      }
    }
    if (replying) {
      gui::align_text_to_frame_padding();
      gui::text_disabled(fan::tr("Replying to"));
      gui::same_line(0, 4.f);
      gui::text(fan::color(0.95f, 0.8f, 0.45f, 1.f), chat_reply_name);
      gui::same_line(0, 8.f);
      f32_t room = gui::get_content_region_avail().x - gui::get_frame_height() - 12.f;
      gui::text_disabled(gui::fit_title(chat_reply_quote, std::max(room, 40.f)));
      gui::same_line();
      gui::set_cursor_pos_x(gui::get_cursor_pos_x() + std::max(0.f, gui::get_content_region_avail().x - gui::get_frame_height()));
      // Escape in the input drops the reply too
      if (gui::icon_button("##chat_reply_cancel", icon_e::close, fan::tr("Stop replying (Esc)"), gui::get_frame_height()) ||
        (chat_input_active && owner->engine.window.is_key_clicked(fan::key_escape))) {
        owner->engine.use_settings_key();
        chat_reply_id = 0;
        replying = false;
      }
    }

    // ---- the input: attach, text, send (phone upload was taken out of the window)
    if (!chat_command_note.empty()) {
      gui::text_wrapped(chat_command_note.c_str());
    }
    // one rounded field: attach, the words, emojis and send are inside it
    fan::vec2 field_at = gui::get_cursor_screen_pos() + fan::vec2(0.f, field_gap);
    f32_t field_width = gui::get_content_region_avail().x;
    f32_t field_button = gui::get_frame_height();
    {
      auto* list = gui::get_window_draw_list();
      fan::vec2 end = field_at + fan::vec2(field_width, input_box);
      f32_t round = std::min(field_button * 0.5f, 14.f);
      list->add_rect_filled(field_at, end, gui::tone::field, round);
      list->add_rect(field_at, end, chat_input_active ? accent_alpha(gui::widget_palette.accent_hover, 0xc0) : gui::tone::border, round, 0, 1.f);
    }
    // a button with no box of its own, at the bottom of the field when that has grown
    auto field_icon = [&](const char* id, f32_t x, const char* tip, auto&& draw) {
      fan::vec2 at(field_at.x + x, field_at.y + input_box - field_button);
      gui::set_cursor_screen_pos(at);
      bool clicked = gui::invisible_button(id, fan::vec2(field_button, field_button));
      bool hovered = gui::is_item_hovered();
      auto* list = gui::get_window_draw_list();
      if (hovered) {
        list->add_rect_filled(at + fan::vec2(4.f), at + fan::vec2(field_button - 4.f), 0x10ffffffu, field_button * 0.28f);
        gui::set_tooltip(tip);
      }
      draw(list, at + fan::vec2(field_button * 0.5f), hovered);
      return clicked;
    };
    if (field_icon("##chat_attach", 2.f, fan::tr("Send a file to everyone here"), [&](gui::draw_list_t* list, fan::vec2 c, bool hovered) {
      gui::draw_icon(list, icon_e::plus, c, field_button * 0.5f, hovered ? 0xffffffffu : 0xffa0a0a0u);
    })) {
      fan::graphics::open_file("", [this, channel_id](std::string_view path) {
        chat_dropped_files.push_back(std::string(path));
      });
    }
    // the emoji picker: a face in the button, a grid of emojis in the popup, a click adds one to the message
    if (field_icon("##chat_emoji", field_width - field_button * 2.f - 2.f, fan::tr("Emojis (or type :fire:, :thumbsup:, :joy: ...)"),
      [&](gui::draw_list_t* list, fan::vec2 c, bool hovered) {
      std::string face = utf8_of_codepoint(0x1F600);
      fan::vec2 text = gui::calc_text_size(face);
      list->add_text(c - text * 0.5f, hovered ? 0xffffffffu : 0xb0ffffffu, face.c_str());
    })) {
      gui::open_popup("##emoji_picker");
    }
    render_emoji_picker();
    gui::set_cursor_screen_pos(field_at + fan::vec2(field_button + 2.f, 0.f));
    f32_t words_width = std::max(field_width - field_button * 3.f - 6.f, 40.f);

    // Ctrl+V with files on the clipboard sends the files, the text field doesn't get their paths
    bool ctrl = owner->engine.window.is_key_down(fan::key_left_control) || owner->engine.window.is_key_down(fan::key_right_control);
    bool pasting = chat_input_active && ctrl && owner->engine.window.is_key_clicked(fan::key_v);
    std::string before = chat_input;
    std::vector<std::string> pasted_files;
    bool pasted_image = false;
    if (pasting) {
      pasted_files = chat_clipboard_files();
      if (pasted_files.empty()) {
        // a screenshot or a copied picture: saving it happens in the background, so the stream keeps drawing
        clipboard_image_begin();
        pasted_image = clipboard_has_image();
      }
    }

    if (chat_focus_input) {
      gui::set_keyboard_focus_here();
      chat_focus_input = false;
    }
    // Enter sends, Shift+Enter is a new line: with Shift held the field takes Enter as a line of its own
    bool shift = owner->engine.window.is_key_down(fan::key_left_shift) || owner->engine.window.is_key_down(fan::key_right_shift);
    gui::input_text_flags_t input_flags = shift ? 0 :
      (gui::input_text_flags_enter_returns_true | gui::input_text_flags_ctrl_enter_for_new_line);
    input_flags |= gui::input_text_flags_caret_at_end;
    // with Shift held the field returns true for any change (Enter-returns-true is off then): only without it is it a send
    // Ctrl+Alt+Enter sends the text as a code block. Read before the field, which takes Ctrl+Enter as a new line
    bool alt = owner->engine.window.is_key_down(fan::key_left_alt) || owner->engine.window.is_key_down(fan::key_right_alt);
    bool send_as_code = chat_input_active && ctrl && alt && !shift && owner->engine.window.is_key_clicked(fan::key_enter);
    gui::push_style_color(gui::col_frame_bg, fan::color(0.f, 0.f, 0.f, 0.f));
    gui::push_style_var(gui::style_var_frame_border_size, 0.f);
    bool enter = gui::input_text_multiline("##chat_input", &chat_input, fan::vec2(words_width, input_box), input_flags) && !shift;
    chat_input_active = gui::is_item_active();
    gui::pop_style_var();
    gui::pop_style_color();
    if (chat_input.empty()) {
      std::string hint = fan::tr("Write a message");
      for (const auto& channel : ecps_backend.available_channels) {
        if (channel.channel_id.i == channel_id.i) {
          hint = fan::trf("Message {}", channel.name);
        }
      }
      gui::get_window_draw_list()->add_text(field_at + fan::vec2(field_button + 2.f, 0.f) + fan::vec2(gui::get_style().FramePadding),
        gui::get_color_u32(gui::col_text_disabled), gui::fit_title(hint, words_width - gui::get_style().FramePadding.x * 2.f).c_str());
    }
    if (send_as_code) {
      chat_input = before;
      while (!chat_input.empty() && (chat_input.back() == '\n' || chat_input.back() == '\r')) {
        chat_input.pop_back();
      }
      if (!chat_input.empty() && chat_input.find("```") == std::string::npos) {
        chat_input = "```\n" + chat_input + "\n```";
      }
      enter = !chat_input.empty();
    }
    // pasted files wait above the input, like dropped ones. A picture isn't ready yet: it joins them when the
    // background read finishes (render_chat_tab takes it in)
    if (!pasted_files.empty() || pasted_image) {
      chat_input = before;
      chat_pending_files.insert(chat_pending_files.end(), pasted_files.begin(), pasted_files.end());
    }
    // pasted text too long for a message waits as a file too
    else if (chat_input.size() > chat_inline_max && chat_has_text_content(chat_input)) {
      chat_pending_files.push_back(chat_text_to_file(chat_input));
      chat_input.clear();
      // the field keeps its own copy of the text while it is being typed in: without letting go of it, it hands the
      // same text back next frame and every frame made one more file. Focus comes back to it right after
      gui::clear_active_id();
      chat_focus_input = true;
    }

    // a paper plane, in the accent once there is something to send
    bool can_send = !chat_input.empty() || !chat_pending_files.empty();
    bool send = field_icon("##chat_send", field_width - field_button - 2.f, fan::tr("Send"), [&](gui::draw_list_t* list, fan::vec2 c, bool hovered) {
      f32_t s = field_button * 0.24f;
      std::uint32_t ink = can_send ? gui::widget_palette.accent_hover : hovered ? 0xffffffffu : 0xff707070u;
      fan::vec2 nose = c + fan::vec2(s, 0.f);
      fan::vec2 notch = c + fan::vec2(-s * 0.55f, 0.f);
      list->add_triangle_filled(nose, notch, c + fan::vec2(-s, -s * 0.95f), ink);
      list->add_triangle_filled(nose, c + fan::vec2(-s, s * 0.95f), notch, ink);
    });
    if (enter || send) {
      chat_input = chat_expand_shortcodes(chat_input);
    }
    bool has_text = chat_has_text_content(chat_input);
    if (editing && (enter || send) && has_text) {
      // new words for the message that was picked. Nothing left in it is the Delete button's job
      backend_queue([channel_id, id = chat_edit_id, text = chat_edit_prefix + chat_input]() -> fan::event::task_t {
        return ecps_backend.change_chat(channel_id, id, text);
      });
      chat_edit_id = 0;
      chat_input.clear();
      chat_focus_input = true;
    }
    else if ((enter || send) && has_text && chat_input.size() > 1 && chat_input[0] == '/' && chat_input[1] != '/') {
      // a /command: /send <path> [more paths], quotes around a path with spaces. // at the start sends a normal message
      std::string line = chat_input;
      while (!line.empty() && (line.back() == '\n' || line.back() == '\r' || line.back() == ' ')) {
        line.pop_back();
      }
      std::size_t space = line.find_first_of(" \t");
      std::string command = line.substr(1, space == std::string::npos ? std::string::npos : space - 1);
      std::string rest = space == std::string::npos ? std::string() : line.substr(space + 1);
      chat_command_note.clear();
      if (command == "send" || command == "file") {
        std::vector<std::string> paths;
        std::size_t i = 0;
        while (i < rest.size()) {
          while (i < rest.size() && (rest[i] == ' ' || rest[i] == '\t' || rest[i] == '\n' || rest[i] == '\r')) {
            ++i;
          }
          if (i >= rest.size()) {
            break;
          }
          if (rest[i] == '"' || rest[i] == '\'') {
            char quote = rest[i++];
            std::size_t end = rest.find(quote, i);
            paths.push_back(rest.substr(i, end == std::string::npos ? std::string::npos : end - i));
            i = end == std::string::npos ? rest.size() : end + 1;
          }
          else {
            // without quotes the whole rest of the line is one path when it is a file, so spaces work too
            std::string whole = rest.substr(i);
            std::error_code ec;
            if (paths.empty() && std::filesystem::is_regular_file(std::filesystem::path(whole), ec)) {
              paths.push_back(whole);
              break;
            }
            std::size_t end = rest.find_first_of(" \t\n\r", i);
            paths.push_back(rest.substr(i, end == std::string::npos ? std::string::npos : end - i));
            i = end == std::string::npos ? rest.size() : end;
          }
        }
        std::vector<std::string> good;
        std::string missing;
        for (auto& p : paths) {
          std::error_code ec;
          if (!p.empty() && p[0] == '~') {
            const char* home = std::getenv("HOME");
#if defined(_WIN32)
            if (!home) {
              home = std::getenv("USERPROFILE");
            }
#endif
            if (home) {
              p = std::string(home) + p.substr(1);
            }
          }
          if (std::filesystem::is_regular_file(std::filesystem::path(p), ec)) {
            good.push_back(p);
          }
          else {
            missing += (missing.empty() ? "" : ", ") + p;
          }
        }
        if (paths.empty()) {
          chat_command_note = fan::tr("Usage: /send <file path>  (quotes around a path with spaces, several paths are fine)");
        }
        else if (!missing.empty()) {
          chat_command_note = fan::trf("No such file: {}", missing);
        }
        else {
          chat_send_files(channel_id, good);
          chat_input.clear();
        }
      }
      else if (command == "help") {
        chat_command_note = fan::tr("Commands: /send <file path> sends a file to everyone here. Start with // to send a message that begins with /");
        chat_input.clear();
      }
      else {
        chat_command_note = fan::trf("Unknown command /{}. Type /help for the list, or start with // to send it as a message", command);
      }
      chat_focus_input = true;
    }
    else if ((enter || send) && (has_text || !chat_pending_files.empty())) {
      chat_command_note.clear();
      if (has_text && chat_input.size() > 1 && chat_input[0] == '/' && chat_input[1] == '/') {
        chat_input.erase(0, 1);
      }
      if (replying && has_text) {
        // the tag line goes in front, a ] in the name would end the tag early
        std::string name = chat_reply_name;
        std::replace(name.begin(), name.end(), ']', ')');
        chat_send_text(channel_id, "[reply #" + std::to_string(chat_reply_id) + " " + name + "] " + chat_reply_quote + "\n" + chat_input);
        chat_reply_id = 0;
      }
      else {
        chat_send_text(channel_id, chat_input);
      }
      chat_input.clear();
      if (!chat_pending_files.empty()) {
        chat_send_files(channel_id, chat_pending_files);
        chat_pending_files.clear();
      }
      chat_focus_input = true;
    }
    render_chat_translation_suggest();
    render_picture_compress_ask();
  }

void render_thread_t::ecps_gui_t::render_picture_compress_ask() {
    static bool shown = false;
    if (picture_ask_requested) {
      picture_ask_requested = false;
      gui::open_dialog("##picture_compress_ask");
    }
    auto send_waiting = [this] {
      auto channel = picture_ask_channel;
      std::vector<std::string> paths;
      paths.swap(picture_ask_paths);
      if (!paths.empty()) {
        chat_send_files(channel, paths);
      }
    };
    // modal: a click outside doesn't close it, it is answered with one of its buttons
    if (!gui::begin_dialog("##picture_compress_ask", icon_e::camera, fan::tr("Compress the pictures you send?"),
      fan::tr("Compressed pictures go as WebP: much smaller and faster to send, they look the same to most eyes. "
      "Lossless sends them exactly as they are. Asked only this once, change it any time in Settings > Chat."))) {
      // closed some other way: these go as Settings > Chat says. Picked there meanwhile, it isn't asked again
      if (shown) {
        shown = false;
        bool asked = picture_compress_asked;
        picture_compress_asked = true;
        send_waiting();
        picture_compress_asked = asked;
      }
      return;
    }
    shown = true;
    auto answer = [&](bool compress) {
      picture_compress = compress;
      picture_compress_asked = true;
      save_ui_config();
      shown = false;
      gui::close_current_popup();
      send_waiting();
    };
    switch (gui::dialog_buttons(fan::tr("Compress"), fan::tr("Lossless"))) {
      case gui::dialog_answer_e::yes: answer(true); break;
      case gui::dialog_answer_e::no: answer(false); break;
      default: break;
    }
    gui::end_dialog();
  }

void render_thread_t::ecps_gui_t::chat_update_mark(const std::vector<ecps_backend_t::chat_message_t>& messages) {
    fan::vec2 m = gui::get_io().MousePos;
    bool over_text = gui::is_window_hovered(gui::hovered_flags_child_windows) && !gui::is_any_item_hovered();
    if (over_text && !chat_url_clicked && fan::window::is_mouse_clicked(0)) {
      chat_mark_from = chat_mark_to = chat_hit(m);
      chat_marking = true;
      chat_has_mark = false;
      // a double click marks the word under the mouse, a triple click the whole line
      int clicks = gui::get_io().MouseClickedCount[0];
      int at_line = chat_line_index(chat_mark_from.key);
      if (clicks >= 2 && at_line >= 0) {
        const std::string& text = chat_lines[at_line].text;
        std::size_t from = 0;
        std::size_t to = text.size();
        if (clicks == 2 && !chat_lines[at_line].whole) {
          auto word = [&](std::size_t i) {
            unsigned char c = (unsigned char)text[i];
            return c >= 0x80 || std::isalnum(c) || c == '_' || c == '\'' || c == '-';
          };
          std::size_t at = std::min(chat_mark_from.at, text.size());
          // clicked just past the end of a word: that word
          if ((at == text.size() || !word(at)) && at > 0 && word(at - 1)) {
            --at;
          }
          if (at < text.size() && word(at)) {
            from = at;
            to = at;
            while (from > 0 && word(from - 1)) {
              --from;
            }
            while (to < text.size() && word(to)) {
              ++to;
            }
          }
          else {
            from = at;
            to = std::min(at + 1, text.size());
          }
        }
        chat_mark_from.at = from;
        chat_mark_to.at = to;
        chat_has_mark = to > from;
        chat_marking = false;
      }
    }
    if (chat_marking) {
      if (fan::window::is_mouse_down(0)) {
        chat_mark_to = chat_hit(m);
        chat_has_mark = chat_mark_to.key != chat_mark_from.key || chat_mark_to.at != chat_mark_from.at;
        // past the top or the bottom of the log: it scrolls
        f32_t top = gui::get_window_pos().y;
        f32_t bottom = top + gui::get_window_size().y;
        if (m.y < top) {
          gui::set_scroll_y(gui::get_scroll_y() - (top - m.y) * 0.25f);
        }
        else if (m.y > bottom) {
          gui::set_scroll_y(gui::get_scroll_y() + (m.y - bottom) * 0.25f);
        }
      }
      else {
        chat_marking = false;
      }
    }
    int a, b;
    std::size_t a_at, b_at;
    if (chat_mark_range(a, a_at, b, b_at)) {
      auto* list = gui::get_window_draw_list();
      for (int i = a; i <= b; ++i) {
        const auto& line = chat_lines[i];
        f32_t x0 = chat_prefix_width(line, i == a ? a_at : 0);
        f32_t x1 = i == b ? chat_prefix_width(line, b_at) : line.max.x - line.min.x + (line.after.empty() ? 0.f : 4.f);
        if (x1 > x0) {
          list->add_rect_filled(fan::vec2(line.min.x + x0, line.min.y), fan::vec2(line.min.x + x1, line.max.y), accent_alpha(accent_hover_u32, 0x70));
        }
      }
    }
    bool ctrl = owner->engine.window.is_key_down(fan::key_left_control) || owner->engine.window.is_key_down(fan::key_right_control);
    if (chat_has_mark && !gui::get_io().WantTextInput && ctrl && owner->engine.window.is_key_clicked(fan::key_c)) {
      owner->engine.window.set_clipboard(chat_marked_text());
      gui::notify(fan::tr("Copied"), gui::notice_e::done);
    }
    // right click: a menu for the message under the mouse (reply, edit, copy, pin, delete). Copy takes the marked
    // words, or without a mark the whole message
    if (over_text && fan::window::is_mouse_clicked(1)) {
      if (int i = chat_line_index(chat_hit(m).key); i >= 0) {
        chat_menu_id = chat_lines[i].message_id;
        chat_menu_selection = chat_has_mark ? chat_marked_text() : std::string();
        gui::open_popup("##chat_menu");
      }
    }
  }
void render_thread_t::ecps_gui_t::render_chat_viewer() {
    if (chat_viewer_path.empty()) {
      return;
    }
    auto found = chat_pictures.find(chat_viewer_path);
    bool escape = owner->engine.window.is_key_clicked(fan::key_escape);
    if (found == chat_pictures.end() || !found->second.ready || escape) {
      if (escape) {
        owner->engine.use_settings_key();
      }
      chat_viewer_path.clear();
      return;
    }
    // another picture of the chat, before anything is drawn of this one
    auto& io = gui::get_io();
    auto entry = std::find_if(chat_viewer_list.begin(), chat_viewer_list.end(), [&](const chat_viewer_entry_t& e) {
      return e.message == chat_viewer_message && e.path == chat_viewer_path;
    });
    int at = entry == chat_viewer_list.end() ? -1 : (int)(entry - chat_viewer_list.begin());
    int step = (int)owner->engine.window.is_key_clicked(fan::key_right) - (int)owner->engine.window.is_key_clicked(fan::key_left);
    if (io.KeyCtrl) {
      chat_viewer_wheel = 0.f;
    }
    else {
      chat_viewer_wheel += io.MouseWheel;
      // down is the next one, like the chat itself
      int whole = (int)chat_viewer_wheel;
      chat_viewer_wheel -= whole;
      step -= whole;
    }
    if (at >= 0 && step) {
      int to = std::clamp(at + step, 0, (int)chat_viewer_list.size() - 1);
      auto other = chat_pictures.find(chat_viewer_list[to].path);
      if (to != at && other != chat_pictures.end() && other->second.ready) {
        chat_view_picture(chat_viewer_list[to].path, chat_viewer_list[to].message);
        found = other;
        at = to;
      }
    }
    auto& picture = found->second;
    auto* viewport = gui::get_main_viewport();
    fan::vec2 pos(viewport->work_pos.x, viewport->work_pos.y);
    fan::vec2 area(viewport->work_size.x, viewport->work_size.y);
    gui::set_next_window_pos(pos);
    gui::set_next_window_size(area);
    gui::set_next_window_focus();
    gui::push_style_var(gui::style_var_window_padding, fan::vec2(0, 0));
    gui::push_style_var(gui::style_var_window_border_size, 0.f);
    gui::push_style_var(gui::style_var_window_rounding, 0.f);
    gui::push_style_color(gui::col_window_bg, fan::color(0.f, 0.f, 0.f, 0.9f));
    bool open = gui::begin("##chat_picture_viewer", nullptr, gui::window_flags_no_title_bar | gui::window_flags_no_resize |
      gui::window_flags_no_move | gui::window_flags_no_collapse | gui::window_flags_no_docking | gui::window_flags_no_saved_settings |
      gui::window_flags_no_scrollbar | gui::window_flags_no_scroll_with_mouse);
    gui::pop_style_color();
    gui::pop_style_var(3);
    if (!open) {
      gui::end();
      return;
    }
    fan::vec2 middle = pos + area * 0.5f;
    // fits the whole window, the aspect ratio kept
    f32_t fit = std::min(area.x / std::max(picture.size.x, 1.f), area.y / std::max(picture.size.y, 1.f));

    // zooming in goes toward the mouse (the point under it stays there), zooming out goes back to the middle: at
    // the fitted size or smaller the picture is centred again
    gui::use_ctrl_wheel();
    if (gui::is_window_hovered() && io.KeyCtrl && io.MouseWheel != 0.f) {
      f32_t old_zoom = chat_viewer_zoom;
      chat_viewer_zoom = std::clamp(chat_viewer_zoom * std::pow(1.2f, io.MouseWheel), 0.2f, std::max(40.f / std::max(fit, 0.01f), 1.f));
      if (chat_viewer_zoom <= 1.f) {
        chat_viewer_offset = 0;
      }
      else if (chat_viewer_zoom > old_zoom) {
        fan::vec2 center = middle + chat_viewer_offset;
        fan::vec2 mouse = io.MousePos;
        center = mouse + (center - mouse) * (chat_viewer_zoom / old_zoom);
        chat_viewer_offset = center - middle;
      }
      else {
        chat_viewer_offset *= (chat_viewer_zoom - 1.f) / (old_zoom - 1.f);
      }
    }
    fan::vec2 shown = picture.size * fit * chat_viewer_zoom;
    fan::vec2 image_min = middle + chat_viewer_offset - shown * 0.5f;
    gui::set_cursor_screen_pos(image_min);
    gui::image(picture.image, shown);

    // the buttons, before the background so they get the clicks
    std::string name = ecps_backend_t::file_utf8(ecps_backend_t::file_fs_path(chat_viewer_path).filename());
    f32_t button = gui::get_frame_height() * 1.3f;
    gui::set_cursor_screen_pos(pos + fan::vec2(area.x - (button + 10.f) * 3.f, 14.f));
    if (gui::icon_button("##viewer_save", icon_e::send_file, fan::tr("Save a copy"), button, icon_style_e::overlay)) {
      chat_save_copy(chat_viewer_path);
    }
    gui::same_line(0, 10.f);
    if (gui::icon_button("##viewer_open", icon_e::fullscreen, fan::tr("Open in another program"), button, icon_style_e::overlay)) {
      chat_open_path(chat_viewer_path);
    }
    gui::same_line(0, 10.f);
    bool close = gui::icon_button("##viewer_close", icon_e::stop, fan::tr("Close (Esc)"), button, icon_style_e::overlay);

    // the background: dragging moves the picture, a click beside it closes the viewer
    gui::set_cursor_screen_pos(pos);
    bool clicked = gui::invisible_button("##viewer_background", area);
    if (gui::is_item_hovered() && fan::window::is_mouse_clicked(0)) {
      chat_viewer_dragged = false;
    }
    if (gui::is_item_active() && gui::is_mouse_dragging(0, 3.f)) {
      chat_viewer_offset += fan::vec2(io.MouseDelta);
      chat_viewer_dragged = true;
    }
    bool on_picture = io.MousePos.x >= image_min.x && io.MousePos.y >= image_min.y &&
      io.MousePos.x <= image_min.x + shown.x && io.MousePos.y <= image_min.y + shown.y;
    if (gui::is_item_hovered() && gui::is_mouse_double_clicked(0)) {
      chat_viewer_zoom = 1.f;
      chat_viewer_offset = 0;
    }
    else if (clicked && !chat_viewer_dragged && !on_picture) {
      close = true;
    }
    if (gui::is_item_hovered()) {
      gui::set_mouse_cursor(on_picture ? gui::mouse_cursor_resize_all : gui::mouse_cursor_arrow);
    }
    // right-click: the same menu the picture has in the chat
    if (gui::is_item_hovered() && on_picture && fan::window::is_mouse_clicked(1)) {
      gui::open_popup("##viewer_menu");
    }
    if (gui::begin_popup("##viewer_menu")) {
      std::string viewed = chat_viewer_path;
      chat_picture_menu_items(viewed, chat_viewer_message, true);
      gui::end_popup();
    }

    std::string info = name + "   " + std::to_string((int)picture.size.x) + " x " + std::to_string((int)picture.size.y) +
      "   " + std::to_string((int)std::round(fit * chat_viewer_zoom * 100.f)) + "%   " +
      (at >= 0 && chat_viewer_list.size() > 1 ? std::to_string(at + 1) + " / " + std::to_string(chat_viewer_list.size()) + "   " +
        fan::tr("Wheel: next picture, Ctrl + wheel zooms, drag moves, double click fits") :
        fan::tr("Ctrl + wheel zooms, drag moves, double click fits"));
    fan::vec2 info_size = gui::calc_text_size(info);
    gui::get_window_draw_list()->add_text(pos + fan::vec2((area.x - info_size.x) * 0.5f, area.y - info_size.y - 16.f), 0xffc8c8c8u, info.c_str());
    gui::end();
    if (close) {
      chat_viewer_path.clear();
    }
  }
void render_thread_t::ecps_gui_t::chat_send_pin(ecps_backend_t::Protocol_ChannelID_t channel_id, std::uint32_t id, const std::string& text, bool pin) {
    chat_send_text(channel_id, pin ? "[pin #" + std::to_string(id) + "] " + chat_snippet(text) : "[unpin #" + std::to_string(id) + "]");
  }

void render_thread_t::ecps_gui_t::render_chat_pins(ecps_backend_t::Protocol_ChannelID_t channel_id, const std::vector<ecps_backend_t::chat_message_t>& messages) {
    auto pins = chat_pins(messages);
    if (pins.empty()) {
      return;
    }
    {
      // a pin and how many, plain until the mouse is on it
      std::string label = fan::trf("Pinned ({})", pins.size());
      f32_t height = gui::get_frame_height();
      f32_t icon = gui::get_font_size() * 0.85f;
      fan::vec2 at = gui::get_cursor_screen_pos();
      fan::vec2 size(gui::calc_text_size(label).x + icon + 22.f, height);
      if (gui::invisible_button("##chat_pins", size)) {
        gui::open_popup("##chat_pins_popup");
      }
      bool hovered = gui::is_item_hovered();
      auto* list = gui::get_window_draw_list();
      if (hovered) {
        list->add_rect_filled(at, at + size, gui::tone::hover, height * 0.3f);
      }
      std::uint32_t ink = hovered ? 0xffffffffu : gui::get_color_u32(gui::col_text_disabled);
      gui::draw_icon(list, icon_e::pin, at + fan::vec2(8.f + icon * 0.5f, height * 0.5f), icon, ink);
      list->add_text(at + fan::vec2(14.f + icon, (height - gui::get_font_size()) * 0.5f), ink, label.c_str());
    }
    if (gui::is_item_hovered()) {
      gui::set_tooltip(fan::tr("The messages pinned in this channel"));
    }
    if (gui::begin_popup("##chat_pins_popup")) {
      gui::text_disabled(fan::tr("Pinned messages"));
      gui::separator();
      for (auto it = pins.rbegin(); it != pins.rend(); ++it) {
        const ecps_backend_t::chat_message_t* original = nullptr;
        for (const auto& message : messages) {
          if (message.id == it->id) {
            original = &message;
          }
        }
        gui::push_id((int)it->id);
        std::string line = original ? original->name + ": " + chat_snippet(original->text) : it->quote;
        if (gui::selectable(line, false, 0, fan::vec2(std::min(gui::calc_text_size(line).x, 420.f), 0))) {
          if (original) {
            chat_jump_id = it->id;
          }
        }
        if (!original && gui::is_item_hovered()) {
          gui::set_tooltip(fan::tr("Older than the messages kept here"));
        }
        gui::same_line(0, 12.f);
        if (gui::button(fan::tr("Unpin"))) {
          chat_send_pin(channel_id, it->id, std::string(), false);
        }
        gui::pop_id();
      }
      gui::end_popup();
    }
  }

void render_thread_t::ecps_gui_t::render_chat_reply_quote(const chat_tag_t& tag) {
    std::string line = fan::trf("Replying to {}: {}", tag.name, tag.quote);
    fan::vec2 at = gui::get_cursor_screen_pos();
    gui::set_cursor_screen_pos(at + fan::vec2(14.f, 0.f));
    gui::text(fan::color(0.6f, 0.62f, 0.7f, 1.f), line);
    fan::vec2 lo = gui::get_item_rect_min();
    fan::vec2 hi = gui::get_item_rect_max();
    // the little hook from the quote down to the reply
    auto* list = gui::get_window_draw_list();
    f32_t mid = (lo.y + hi.y) * 0.5f;
    list->add_line(fan::vec2(at.x + 4.f, hi.y + 2.f), fan::vec2(at.x + 4.f, mid), 0xff707070u, 1.5f);
    list->add_line(fan::vec2(at.x + 4.f, mid), fan::vec2(lo.x - 3.f, mid), 0xff707070u, 1.5f);
    if (gui::is_item_hovered()) {
      gui::set_mouse_cursor(gui::mouse_cursor_hand);
      gui::set_tooltip(fan::tr("Go to the message"));
      if (fan::window::is_mouse_clicked(0)) {
        chat_jump_id = tag.id;
        chat_url_clicked = true;
      }
    }
    chat_add_line(line, "\n", true, lo, hi);
  }

void render_thread_t::ecps_gui_t::render_chat_message_buttons(ecps_backend_t::Protocol_ChannelID_t channel_id, const ecps_backend_t::chat_message_t& message,
    const chat_tag_t& tag, bool pinned, fan::vec2 back) {
    // called after the message's text, so its buttons are the last items there and get the mouse where they overlap
    // the text's own areas
    fan::vec2 resume = gui::get_cursor_screen_pos();
    // ours also when written in an earlier session: the server checks the author key
    bool mine = ecps_backend.is_own_chat(channel_id, message.from, message.id, message.time);
    bool can_edit = mine && (tag.kind == chat_tag_t::none || tag.kind == chat_tag_t::reply);
    bool can_delete = mine || ecps_backend.is_current_user_host_of_channel(channel_id);
    int count = 2 + (can_edit ? 1 : 0) + (can_delete ? 1 : 0);

    f32_t size = std::round(gui::get_frame_height() * 0.72f);
    f32_t gap = 3.f;
    f32_t pad = 3.f;
    f32_t width = size * count + gap * (count - 1) + pad * 2.f;
    f32_t right = back.x + gui::get_content_region_avail().x;
    // inside the message's own rows, so the mouse stays over the message while it reaches for a button
    fan::vec2 at(right - width - 2.f, back.y - 1.f);
    auto* list = gui::get_window_draw_list();
    list->add_rect_filled(at, at + fan::vec2(width, size + pad * 2.f), accent_scaled(0.1f, 0xf0), 8.f);
    list->add_rect(at, at + fan::vec2(width, size + pad * 2.f), accent_alpha(accent_hover_u32, 0x40), 8.f);

    gui::push_id((int)message.id);
    fan::vec2 cursor = at + fan::vec2(pad, pad);
    auto place = [&] {
      gui::set_cursor_screen_pos(cursor);
      cursor.x += size + gap;
    };
    place();
    if (gui::icon_button("##msg_reply", icon_e::reply, fan::tr("Reply"), size)) {
      chat_reply_id = message.id;
      chat_reply_channel = (std::uint32_t)channel_id.i;
      chat_reply_name = message.name;
      chat_reply_quote = chat_snippet(tag.body);
      chat_edit_id = 0;
      chat_focus_input = true;
    }
    place();
    if (gui::icon_button("##msg_pin", icon_e::pin, pinned ? fan::tr("Unpin") : fan::tr("Pin"), size, pinned ? icon_style_e::accent : icon_style_e::plain)) {
      chat_send_pin(channel_id, message.id, tag.body, !pinned);
    }
    if (can_edit) {
      place();
      if (gui::icon_button("##msg_edit", icon_e::edit, fan::tr("Edit"), size)) {
        // the reply's quote line stays as it was, the words under it are what changes
        chat_edit_id = message.id;
        chat_edit_channel = (std::uint32_t)channel_id.i;
        std::size_t line_end = message.text.find('\n');
        chat_edit_prefix = tag.kind == chat_tag_t::reply && line_end != std::string::npos ? message.text.substr(0, line_end + 1) : std::string();
        chat_input = message.text.substr(chat_edit_prefix.size());
        chat_reply_id = 0;
        chat_focus_input = true;
      }
    }
    if (can_delete) {
      place();
      if (gui::icon_button("##msg_delete", icon_e::trash, fan::tr("Delete"), size, icon_style_e::danger)) {
        backend_queue([channel_id, id = message.id]() -> fan::event::task_t {
          return ecps_backend.change_chat(channel_id, id, std::string());
        });
      }
    }
    gui::pop_id();
    gui::set_cursor_screen_pos(resume);
  }

void render_thread_t::ecps_gui_t::render_chat_message_menu(ecps_backend_t::Protocol_ChannelID_t channel_id, const std::vector<ecps_backend_t::chat_message_t>& messages,
    const std::vector<chat_pin_t>& pins) {
    if (!gui::begin_popup("##chat_menu")) {
      return;
    }
    auto found = std::find_if(messages.begin(), messages.end(), [&](const auto& m) { return m.id == chat_menu_id; });
    if (found == messages.end()) {
      gui::end_popup();
      return;
    }
    ecps_backend_t::chat_message_t message = *found;
    chat_tag_t tag = chat_parse_tag(message.text);
    // ours also when written in an earlier session: the server checks the author key
    bool mine = ecps_backend.is_own_chat(channel_id, message.from, message.id, message.time);
    bool can_edit = mine && (tag.kind == chat_tag_t::none || tag.kind == chat_tag_t::reply);
    bool can_delete = mine || ecps_backend.is_current_user_host_of_channel(channel_id);
    bool pinned = std::find_if(pins.begin(), pins.end(), [&](const chat_pin_t& p) { return p.id == message.id; }) != pins.end();
    if (gui::menu_item(fan::tr("Reply"))) {
      chat_reply_id = message.id;
      chat_reply_channel = (std::uint32_t)channel_id.i;
      chat_reply_name = message.name;
      chat_reply_quote = chat_snippet(tag.body);
      chat_edit_id = 0;
      chat_focus_input = true;
    }
    if (can_edit && gui::menu_item(fan::tr("Edit"))) {
      chat_edit_id = message.id;
      chat_edit_channel = (std::uint32_t)channel_id.i;
      std::size_t line_end = message.text.find('\n');
      chat_edit_prefix = tag.kind == chat_tag_t::reply && line_end != std::string::npos ? message.text.substr(0, line_end + 1) : std::string();
      chat_input = message.text.substr(chat_edit_prefix.size());
      chat_reply_id = 0;
      chat_focus_input = true;
    }
    if (gui::menu_item(chat_menu_selection.empty() ? fan::tr("Copy") : fan::tr("Copy selection"))) {
      owner->engine.window.set_clipboard(chat_menu_selection.empty() ? tag.body : chat_menu_selection);
      gui::notify(fan::tr("Copied"), gui::notice_e::done);
    }
    bool translatable = (tag.kind == chat_tag_t::none || tag.kind == chat_tag_t::reply) &&
      tag.body.rfind("[file] ", 0) != 0 && tag.body.find_first_not_of(" \t\r\n") != std::string::npos;
    if (translatable) {
      chat_translation_view_t view = chat_translation_view(channel_id, message, tag.body);
      bool same_translation = view.found && view.error.empty() && !view.pending &&
        (view.translated == tag.body || chat_translation_same_language(view.detected, chat_translation_target));
      bool has_translation = view.found && view.error.empty() && !view.translated.empty() && !same_translation && !view.pending;
      if (has_translation) {
        if (gui::menu_item(view.hidden ? fan::tr("Show translation") : fan::tr("Hide translation"))) {
          std::string key = chat_translation_key(channel_id, message, tag.body);
          std::lock_guard<std::mutex> lock(chat_translation_mutex);
          auto entry = chat_translation_entries.find(key);
          if (entry != chat_translation_entries.end()) {
            entry->second.hidden = !entry->second.hidden;
          }
        }
      }
      if (same_translation) {
        gui::begin_disabled(true);
        std::string label = chat_translation_same_language(view.detected, chat_translation_target) && !view.detected.empty()
          ? fan::trf("Already in {}", chat_translation_language_name(chat_translation_target)) : std::string(fan::tr("No translation needed"));
        gui::menu_item(label.c_str());
        gui::end_disabled();
      }
      if (!has_translation && !same_translation) {
        bool same = chat_translation_source != "auto" && chat_translation_source == chat_translation_target;
        gui::begin_disabled(same || (view.found && view.pending));
        if (gui::menu_item(view.found && view.pending ? fan::tr("Translating...") : (view.found && !view.error.empty() ? fan::tr("Try translating again") : fan::tr("Translate this message")))) {
          chat_translation_ensure(channel_id, message, tag.body, true, true);
          std::string user = chat_translation_user_key(message.name);
          if (!user.empty() && message.from != (std::uint32_t)ecps_backend.session_id.i && !chat_translation_auto_all &&
            !chat_translation_users.contains(user) && !chat_translation_declined.contains(user)) {
            chat_translate_suggest_name = message.name;
            chat_translate_suggest_user = user;
            chat_translate_suggest_requested = true;
          }
          gui::close_current_popup();
        }
        gui::end_disabled();
        if (same && gui::is_item_hovered(gui::hovered_flags_allow_when_disabled)) {
          gui::set_tooltip(fan::tr("From and Translate to are the same language"));
        }
      }
      std::string user = chat_translation_user_key(message.name);
      if (!user.empty() && !chat_translation_auto_all && message.from != (std::uint32_t)ecps_backend.session_id.i) {
        bool always = chat_translation_users.contains(user);
        std::string label = always ? fan::trf("Stop translating {}", message.name) : fan::trf("Always translate messages from {}", message.name);
        if (gui::menu_item(label.c_str())) {
          if (always) {
            chat_translation_users.erase(user);
            chat_translation_user_labels.erase(user);
            chat_translation_user_since.erase(user);
            chat_translation_save();
          }
          else {
            chat_translation_offer_always(message.name);
          }
        }
      }
    }
    if (gui::menu_item(pinned ? fan::tr("Unpin") : fan::tr("Pin"))) {
      chat_send_pin(channel_id, message.id, tag.body, !pinned);
    }
    if (can_delete && gui::menu_item(fan::tr("Delete"))) {
      backend_queue([channel_id, id = message.id]() -> fan::event::task_t {
        return ecps_backend.change_chat(channel_id, id, std::string());
      });
    }
    gui::end_popup();
  }

void render_thread_t::ecps_gui_t::chat_draw_link_line(const std::string& line, const std::string& line_id, const std::string& after,
  const std::vector<chat_link_part_t>& links) {
    fan::vec2 start = gui::get_cursor_screen_pos();
    std::size_t plain_start = 0;
    int part = 0;
    auto draw_plain = [&](std::size_t from, std::size_t to) {
      if (to <= from) {
        return;
      }
      gui::text(line.substr(from, to - from));
      gui::same_line(0, 0.f);
    };
    for (const auto& link : links) {
      std::size_t at = std::min(link.from, line.size());
      std::size_t end = std::min(link.to, line.size());
      if (end <= at || at < plain_start) {
        continue;
      }
      draw_plain(plain_start, at);
      std::string shown = line.substr(at, end - at);
      const std::string& url = link.url;
      gui::push_id(line_id + std::to_string(part++));
      // brighter while the mouse is on it (on any of its lines): hovered in this frame or the one before
      auto now = std::chrono::steady_clock::now();
      bool lit = chat_link_hovered == url && now - chat_link_hovered_at < std::chrono::milliseconds(100);
      auto color = gui::palette_color(gui::widget_palette.accent_text);
      if (lit) {
        color = fan::color(color.r + (1.f - color.r) * 0.45f, color.g + (1.f - color.g) * 0.45f, color.b + (1.f - color.b) * 0.45f, color.a);
      }
      gui::text(color, shown);
      fan::vec2 lo = gui::get_item_rect_min();
      fan::vec2 hi = gui::get_item_rect_max();
      gui::get_window_draw_list()->add_line(fan::vec2(lo.x, hi.y - 1.f), fan::vec2(hi.x, hi.y - 1.f), lit ? ((std::uint32_t)(color.a * 255.f) << 24 | (std::uint32_t)(color.b * 255.f) << 16 | (std::uint32_t)(color.g * 255.f) << 8 | (std::uint32_t)(color.r * 255.f)) : accent_hover_u32, lit ? 1.5f : 1.f);
      if (gui::is_item_hovered()) {
        chat_link_hovered = url;
        chat_link_hovered_at = now;
        gui::set_mouse_cursor(gui::mouse_cursor_hand);
        gui::set_tooltip(fan::tr("Open link"));
        if (fan::window::is_mouse_clicked(0)) {
          chat_open_path(chat_link_url(url));
          chat_url_clicked = true;
        }
      }
      gui::pop_id();
      gui::same_line(0, 0.f);
      plain_start = end;
    }
    draw_plain(plain_start, line.size());
    // every part above leaves the cursor on its row: end the row, or the next line or message would go on it
    gui::new_line();
    fan::vec2 max = start + fan::vec2(gui::calc_text_size(line.empty() ? std::string(" ") : line).x, gui::get_text_line_height());
    chat_add_line(line, after, false, start, max);
  }

void render_thread_t::ecps_gui_t::chat_plain_lines(const std::string& text, const std::string& id) {
    f32_t width = std::max(gui::get_content_region_avail().x - 4.f, 50.f);
    auto& wrapped = chat_wrap_cache[id];
    if (wrapped.width != width || wrapped.fonts != gui::fonts_generation() || wrapped.source != text) {
      chat_wrap(wrapped, text, width);
      wrapped.fonts = gui::fonts_generation();
    }
    gui::push_style_var(gui::style_var_item_spacing, fan::vec2(gui::get_style().ItemSpacing.x, 1.f));
    // links are found in the text without the added line breaks, so one cut by the wrap stays a link on every line
    const std::string& shown_text = wrapped.shown;
    std::string joined;
    std::vector<std::size_t> joined_at; // joined position -> shown position
    joined.reserve(shown_text.size());
    joined_at.reserve(shown_text.size() + 1);
    for (std::size_t i = 0, soft_i = 0; i < shown_text.size(); ++i) {
      while (soft_i < wrapped.soft_breaks.size() && wrapped.soft_breaks[soft_i] < i) {
        ++soft_i;
      }
      if (soft_i < wrapped.soft_breaks.size() && wrapped.soft_breaks[soft_i] == i) {
        continue;
      }
      joined += shown_text[i];
      joined_at.push_back(i);
    }
    joined_at.push_back(shown_text.size());
    struct span_t { std::size_t from, to; std::string url; };
    std::vector<span_t> spans; // in shown positions
    for (std::size_t at = 0; at < joined.size();) {
      std::size_t end = 0;
      if (!chat_link_at(joined, at, end)) {
        ++at;
        continue;
      }
      spans.push_back({joined_at[at], joined_at[end - 1] + 1, joined.substr(at, end - at)});
      at = end;
    }
    std::size_t begin = 0;
    while (true) {
      std::size_t stop = wrapped.shown.find('\n', begin);
      bool soft = stop != std::string::npos &&
        std::find(wrapped.soft_breaks.begin(), wrapped.soft_breaks.end(), stop) != wrapped.soft_breaks.end();
      std::string line = wrapped.shown.substr(begin, stop == std::string::npos ? std::string::npos : stop - begin);
      std::size_t line_end = begin + line.size();
      std::vector<chat_link_part_t> parts;
      for (const auto& span : spans) {
        if (span.to > begin && span.from < line_end) {
          parts.push_back({std::max(span.from, begin) - begin, std::min(span.to, line_end) - begin, span.url});
        }
      }
      chat_draw_link_line(line.empty() ? std::string(" ") : line, id, soft ? "" : "\n", parts);
      if (stop == std::string::npos) {
        break;
      }
      begin = stop + 1;
    }
    gui::pop_style_var();
  }

void render_thread_t::ecps_gui_t::render_chat_file_actions(const std::string& text, std::uint32_t message_id, std::uint32_t from) {
    static const std::string prefix = "[file] ";
    if (from == (std::uint32_t)ecps_backend.session_id.i || text.rfind(prefix, 0) != 0) {
      return;
    }
    std::size_t paren = text.rfind(" (");
    if (paren == std::string::npos || paren <= prefix.size()) {
      return;
    }
    std::string name = text.substr(prefix.size(), paren - prefix.size());
    using state_e = ecps_backend_t::file_transfer_t::state_e;
    auto views = ecps_backend.file_transfer_views();
    const ecps_backend_t::file_transfer_view_t* found = nullptr;
    for (const auto& v : views) {
      if (!v.outgoing && (std::uint32_t)v.peer.i == from && v.name == name) {
        found = &v;
      }
    }
    std::string id = std::to_string(message_id);
    std::string kept = found ? std::string() : chat_remembered_file(name);
    if (!kept.empty()) {
      if (gui::button(fan::tr("Open##chat_file_open") + id)) {
        chat_open_path(kept);
      }
      if (fan::can_start_programs) {
        gui::same_line();
        if (gui::button(fan::tr("Show in folder##chat_file_folder") + id)) {
          chat_open_path(ecps_backend_t::file_utf8(ecps_backend_t::file_fs_path(kept).parent_path()));
        }
      }
      return;
    }
    if (!found) {
      return;
    }
    if (found->state == state_e::offered) {
      // never fetched by itself: only when asked for
      if (gui::button(fan::tr("Download##chat_file_download") + id)) {
        queue_file_action(found->id, found->peer, false, 0);
      }
      gui::same_line();
      gui::text_disabled(ecps_backend_t::file_format_bytes(found->size));
    }
    else if (found->state == state_e::transferring) {
      gui::text_wrapped_disabled(fan::trf("Receiving  {}", file_progress_text(*found)));
    }
    else if (found->state == state_e::done) {
      chat_remember_file(name, found->path);
      if (gui::button(fan::tr("Open##chat_file_open") + id)) {
        chat_open_path(found->path);
      }
      if (fan::can_start_programs) {
        gui::same_line();
        if (gui::button(fan::tr("Show in folder##chat_file_folder") + id)) {
          chat_open_path(ecps_backend_t::file_utf8(ecps_backend_t::file_fs_path(found->path).parent_path()));
        }
      }
    }
    else if (ecps_backend_t::file_state_finished(found->state)) {
      gui::text_wrapped_disabled(found->status);
    }
  }

bool render_thread_t::ecps_gui_t::render_chat_picture(const std::string& text, std::uint32_t message_id, std::uint32_t from) {
    static const std::string prefix = "[file] ";
    if (text.rfind(prefix, 0) != 0) {
      return false;
    }
    std::size_t paren = text.rfind(" (");
    if (paren == std::string::npos || paren <= prefix.size()) {
      return false;
    }
    std::string name = text.substr(prefix.size(), paren - prefix.size());
    if (!chat_is_picture_name(name)) {
      return false;
    }
    using state_e = ecps_backend_t::file_transfer_t::state_e;
    std::string path;
    std::string waiting;
    if (auto it = chat_sent_files.find(name); it != chat_sent_files.end()) {
      path = it->second;
    }
    else if (std::string kept = chat_remembered_file(name); !kept.empty()) {
      path = kept;
    }
    else if (from == (std::uint32_t)ecps_backend.session_id.i) {
      return false;
    }
    else {
      auto views = ecps_backend.file_transfer_views();
      const ecps_backend_t::file_transfer_view_t* found = nullptr;
      for (const auto& v : views) {
        if (!v.outgoing && (std::uint32_t)v.peer.i == from && v.name == name) {
          found = &v;
        }
      }
      if (!found || found->state == state_e::failed || (ecps_backend_t::file_state_finished(found->state) && found->state != state_e::done)) {
        return false;
      }
      if (found->state == state_e::done) {
        path = found->path;
        chat_remember_file(name, path);
      }
      else {
        waiting = fan::trf("Receiving {}", name) + (found->size ? "  " + std::to_string((int)((double)found->transferred * 100.0 / (double)found->size)) + "%" : std::string());
      }
    }
    if (!waiting.empty()) {
      gui::text_wrapped_disabled(waiting);
      return true;
    }
    auto& picture = chat_picture_for(path);
    if (picture.failed) {
      return false;
    }
    if (!picture.ready) {
      gui::text_wrapped_disabled(fan::trf("Loading {}...", name));
      return true;
    }
    std::string id = std::to_string(message_id);
    f32_t max_width = std::min(gui::get_content_region_avail().x - 4.f, 420.f);
    f32_t scale = std::min({1.f, max_width / std::max(picture.size.x, 1.f), 320.f / std::max(picture.size.y, 1.f)});
    fan::vec2 size = picture.size * scale;
    gui::dummy(fan::vec2(0.f, 2.f)); // off the name above
    fan::vec2 at = gui::get_cursor_screen_pos();
    gui::image_rounded(picture.image, size);
    chat_add_line(text, "\n", true, gui::get_item_rect_min(), gui::get_item_rect_max());
    gui::set_cursor_screen_pos(at);
    // a download button in the top right corner while the mouse is over the picture, and a right-click menu
    f32_t icon_box = std::min(gui::get_frame_height(), std::min(size.x, size.y) * 0.5f);
    fan::vec2 icon_min(at.x + size.x - icon_box - 6.f, at.y + 6.f);
    fan::vec2 icon_max = icon_min + fan::vec2(icon_box, icon_box);
    bool on_icon = gui::is_mouse_hovering_rect(icon_min, icon_max);
    chat_viewer_list.push_back({path, message_id});
    auto view = [&] { chat_view_picture(path, message_id); };
    if (gui::invisible_button("##chat_picture" + id, size)) {
      if (on_icon) {
        chat_save_copy(path);
      }
      else {
        view();
      }
    }
    if (gui::is_item_clicked(1)) {
      gui::open_popup("##chat_picture_menu" + id);
    }
    if (gui::is_item_hovered()) {
      gui::set_tooltip(on_icon ? fan::trf("Save a copy of {}", name) : fan::trf("Click to view {}, right-click for more", name + " (" + text.substr(paren + 2, text.size() - paren - 3) + ")"));
      auto* list = gui::get_window_draw_list();
      list->add_rect(at, at + size, 0x80ffffffu, 8.f);
      list->add_rect_filled(icon_min, icon_max, on_icon ? ((gui::widget_palette.surface_hover & 0x00ffffffu) | 0xe0000000u) : 0xb0000000u, 6.f);
      gui::draw_icon(list, icon_e::download, (icon_min + icon_max) * 0.5f, icon_box * 0.6f, on_icon ? 0xffffffffu : 0xffd0d0d0u);
    }
    if (gui::begin_popup("##chat_picture_menu" + id)) {
      chat_picture_menu_items(path, message_id, false);
      gui::end_popup();
    }
    // its name and size are in the tooltip
    return true;
  }

void render_thread_t::ecps_gui_t::render_chat_text(const std::string& text, std::uint32_t message_id, std::uint32_t from) {
    if (render_chat_picture(text, message_id, from)) {
      return;
    }

    int plain_part = 0;
    auto plain = [&](std::string part) {
      while (!part.empty() && (part.back() == '\n' || part.back() == '\r')) {
        part.pop_back();
      }
      std::size_t first = part.find_first_not_of("\r\n");
      if (first == std::string::npos) {
        return;
      }
      part = part.substr(first);
      chat_plain_lines(part, std::to_string(message_id) + "_t" + std::to_string(plain_part++));
    };
    std::size_t at = 0;
    int block = 0;
    while (at < text.size()) {
      std::size_t open = text.find("```", at);
      if (open == std::string::npos) {
        plain(text.substr(at));
        break;
      }
      plain(text.substr(at, open - at));
      std::size_t close = text.find("```", open + 3);
      std::size_t code_end = close == std::string::npos ? text.size() : close;
      std::string code = text.substr(open + 3, code_end - open - 3);
      // ```cpp: the language, one word on the first line
      std::size_t first_break = code.find('\n');
      if (first_break != std::string::npos && code.substr(0, first_break).find_first_of(" \t") == std::string::npos) {
        code = code.substr(first_break + 1);
      }
      while (!code.empty() && (code.back() == '\n' || code.back() == '\r')) {
        code.pop_back();
      }
      if (code.find_first_not_of(" \t\r\n") == std::string::npos) {
        at = close == std::string::npos ? text.size() : close + 3;
        continue;
      }
      std::size_t lines = 1 + (std::size_t)std::count(code.begin(), code.end(), '\n');
      std::string id = std::to_string(message_id) + "_" + std::to_string(block++);
      {
        gui::text_scale_t mono(1.f, gui::font::mono);
        f32_t height = lines * gui::get_text_line_height_with_spacing() + gui::get_style().WindowPadding.y * 2 +
          gui::get_style().ScrollbarSize;
        gui::push_style_color(gui::col_child_bg, fan::color(0.f, 0.f, 0.f, 0.35f));
        // a block that fits in height has nothing to scroll up or down: the wheel goes on to the chat around it
        // instead of moving the block a few pixels. Only a block taller than its 400 px takes the wheel
        gui::window_flags_t code_flags = gui::window_flags_horizontal_scrollbar;
        if (height <= 400.f) {
          code_flags |= gui::window_flags_no_scroll_with_mouse;
        }
        if (gui::begin_child("##chat_code" + id, fan::vec2(0, std::min(height, 400.f)), 1, code_flags)) {
          gui::text(code);
          bool copied = chat_copied_id == id && std::chrono::steady_clock::now() - chat_copied_at < std::chrono::milliseconds(1500);
          if (gui::is_window_hovered() || copied) {
            f32_t button = gui::get_frame_height();
            // the message's own buttons (reply, edit...) sit over the block's top right corner and took the click:
            // the copy button goes to the bottom right, or left of those buttons when the block is too short
            f32_t bar_size = std::round(gui::get_frame_height() * 0.72f);
            f32_t bar_width = bar_size * 4.f + 3.f * 3.f + 6.f + 2.f;
            fan::vec2 window_size = gui::get_window_size();
            fan::vec2 offset(window_size.x - button - 6.f, 6.f);
            f32_t bottom = window_size.y - button - gui::get_style().ScrollbarSize - 4.f;
            if (bottom >= bar_size + 6.f + 4.f) {
              offset.y = bottom;
            }
            else {
              offset.x = std::max(6.f, window_size.x - bar_width - button - 10.f);
            }
            gui::set_cursor_screen_pos(gui::get_window_pos() + offset);
            if (gui::icon_button(("##chat_code_copy" + id).c_str(), icon_e::copy, copied ? fan::tr("Copied") : fan::tr("Copy"), button)) {
              owner->engine.window.set_clipboard(code);
              chat_copied_id = id;
              chat_copied_at = std::chrono::steady_clock::now();
            }
          }
        }
        gui::end_child();
        chat_add_line(code, "\n", true, gui::get_item_rect_min(), gui::get_item_rect_max());
        gui::pop_style_color();
      }
      at = close == std::string::npos ? text.size() : close + 3;
    }
    render_chat_file_actions(text, message_id, from);
  }

void render_thread_t::ecps_gui_t::render_chat_pending_files() {
    if (chat_pending_files.empty()) {
      return;
    }
    const f32_t height = chat_pending_height;
    std::size_t remove = (std::size_t)-1;
    for (std::size_t i = 0; i < chat_pending_files.size(); ++i) {
      const std::string& path = chat_pending_files[i];
      std::string name = ecps_backend_t::file_utf8(ecps_backend_t::file_fs_path(path).filename());
      if (i) {
        gui::same_line(0, 8.f);
      }
      fan::vec2 at = gui::get_cursor_screen_pos();
      fan::vec2 size(height, height);
      bool picture_shown = false;
      if (chat_is_picture_name(name)) {
        auto& picture = chat_picture_for(path);
        if (picture.ready) {
          f32_t scale = std::min(height / std::max(picture.size.y, 1.f), 2.f * height / std::max(picture.size.x, 1.f));
          size = picture.size * scale;
          gui::image(picture.image, size);
          picture_shown = true;
        }
      }
      if (!picture_shown) {
        // a file that isn't a picture (or one still loading): a card with its name
        size = fan::vec2(std::clamp(gui::calc_text_size(name).x + 20.f, height, 2.f * height), height);
        gui::dummy(size);
        auto* list = gui::get_window_draw_list();
        list->add_rect_filled(at, at + size, gui::widget_palette.surface, 6.f);
        gui::push_clip_rect(at, at + size, true);
        list->add_text(at + fan::vec2(10.f, size.y * 0.5f - gui::get_font_size() * 0.5f), 0xffd0d0d0u, name.c_str());
        gui::pop_clip_rect();
      }
      if (gui::is_item_hovered()) {
        gui::set_tooltip(name + "\n" + fan::tr("Enter or Send sends it"));
      }
      // the x in the corner takes it out
      fan::vec2 x_at = at + fan::vec2(size.x - 20.f, 2.f);
      gui::set_cursor_screen_pos(x_at);
      if (gui::invisible_button("##chat_pending_remove" + std::to_string(i), fan::vec2(18.f, 18.f))) {
        remove = i;
      }
      bool x_hovered = gui::is_item_hovered();
      auto* list = gui::get_window_draw_list();
      fan::vec2 c = x_at + fan::vec2(9.f, 9.f);
      list->add_circle_filled(c, 9.f, x_hovered ? 0xff4040d0u : 0xc0000000u);
      list->add_line(c - fan::vec2(3.5f, 3.5f), c + fan::vec2(3.5f, 3.5f), 0xffffffffu, 1.5f);
      list->add_line(c + fan::vec2(-3.5f, 3.5f), c + fan::vec2(3.5f, -3.5f), 0xffffffffu, 1.5f);
      if (x_hovered) {
        gui::set_tooltip(fan::trf("Don't send {}", name));
      }
      gui::set_cursor_screen_pos(at + fan::vec2(size.x, 0));
      gui::dummy(fan::vec2(0, size.y));
    }
    if (remove != (std::size_t)-1) {
      chat_pending_files.erase(chat_pending_files.begin() + remove);
    }
  }

void render_thread_t::ecps_gui_t::render_side_split(int side, fan::vec2 at, fan::vec2 size) {
    f32_t handle = 10.f;
    f32_t usable = size.y - handle;
    f32_t top = std::clamp(usable * side_split[side], 120.f, std::max(120.f, usable - 120.f));
    gui::set_cursor_screen_pos(at);
    begin_docked_panel(("##side_panel_" + std::to_string(side)).c_str(), fan::vec2(size.x, top), side);
    render_side_panel_content(side, 0);
    gui::end_child();
    gui::set_cursor_screen_pos(fan::vec2(at.x, at.y + top));
    gui::push_id(side);
    gui::invisible_button("##side_split_handle", fan::vec2(size.x, handle));
    gui::pop_id();
    bool active = gui::is_item_active();
    bool hot = gui::is_item_hovered() || active;
    if (hot) {
      gui::set_mouse_cursor(gui::mouse_cursor_resize_ns);
    }
    if (active && usable > 0.f) {
      side_split_resizing = true;
      side_split[side] = std::clamp((gui::get_io().MousePos.y - at.y - handle * 0.5f) / usable, 0.15f, 0.85f);
    }
    else if (side_split_resizing && !fan::window::is_mouse_down(0)) {
      side_split_resizing = false;
      save_side_panel_layout();
    }
    f32_t mid = at.y + top + handle * 0.5f;
    docked_glass(gui::get_window_draw_list(), fan::vec2(at.x, at.y + top), fan::vec2(at.x + size.x, at.y + top + handle), side, true);
    gui::get_window_draw_list()->add_line(fan::vec2(at.x, mid), fan::vec2(at.x + size.x, mid),
      hot ? gui::widget_palette.accent_hover : gui::tone::border, hot ? 2.f : 1.f);
    gui::set_cursor_screen_pos(fan::vec2(at.x, at.y + top + handle));
    begin_docked_panel(("##side_panel_" + std::to_string(side) + "_lower").c_str(), fan::vec2(size.x, size.y - top - handle), side);
    render_side_panel_content(side, 1);
    gui::end_child();
  }

void render_thread_t::ecps_gui_t::render_side_panel_content(int side, int group) {
    load_side_panel_layout();
    auto panels = panels_on(side, side < 0 ? -1 : group);
    if (panels.empty()) {
      return;
    }
    int shown = side_shown(side, group);
    // a joined channel alone in its panel: its own title line has the arrows, "Channels" over it said nothing
    window_handler.title_is_header = shown == side_channels && panels.size() == 1 && !window_handler.channels_browsing &&
      selected_channel_id.i != (uint16_t)-1 && ecps_backend.is_channel_joined(selected_channel_id);
    if (!window_handler.title_is_header) {
      render_side_panel_header(panels, shown);
    }
    if (shown == side_chat) {
      if (ecps_backend.channel_info.empty()) {
        gui::text_wrapped_disabled(fan::tr("Join a channel to chat"));
      }
      else {
        render_chat_tab(selected_channel_id);
      }
    }
    else if (shown == side_channels) {
      window_handler.render_channels_content();
    }
    else if (shown == side_debug) {
      gui::begin_child("##debug_panel", fan::vec2(0, 0));
      render_debug_content(true);
      gui::end_child();
    }
    else {
      render_settings_search();
    }
  }

void render_thread_t::ecps_gui_t::render_settings_search() {
    // a search over all the settings tabs: while it has text, every tab's matching rows show together under the tab's
    // name instead of the tab bar
    gui::push_item_width(-1);
    gui::search_field("##settings_search", &settings_search, fan::tr("Search settings"));
    gui::pop_item_width();
    std::string search = settings_search;
    while (!search.empty() && std::isspace((unsigned char)search.back())) {
      search.pop_back();
    }
    while (!search.empty() && std::isspace((unsigned char)search.front())) {
      search.erase(search.begin());
    }
    if (!search.empty()) {
      gui::settings_filter = search;
      gui::begin_child("##settings_search_results", fan::vec2(0, 0));
      // a tab's name shows only over rows of its that match: its space is kept, the name drawn once something came
      bool any = false;
      auto tab = [&](const char* name, auto&& render) {
        gui::push_id(name);
        fan::vec2 at = gui::get_cursor_screen_pos();
        f32_t header = 4.f + gui::get_text_line_height_with_spacing();
        gui::dummy(fan::vec2(0, header));
        f32_t after_header = gui::get_cursor_screen_pos().y;
        render();
        if (gui::get_cursor_screen_pos().y > after_header + 1.f) {
          any = true;
          gui::get_window_draw_list()->add_text(at + fan::vec2(0, 4.f), gui::get_color_u32(gui::col_text_disabled), name);
        }
        else {
          gui::set_cursor_screen_pos(at);
        }
        gui::pop_id();
      };
      tab(fan::tr("Stream"), [&] { window_handler.render_stream_settings_content_compact(); });
      tab(fan::tr("Camera"), [&] { render_camera_tab(); });
      tab(fan::tr("Audio"), [&] { render_audio_tab(); });
      tab(fan::tr("Chat"), [&] { render_chat_settings_tab(); });
      tab(fan::tr("Profile"), [&] {
        // the profile tab has no rows of its own to filter: all of it, when the search is about it
        if (!gui::settings_filter_hides(fan::tr("Profile"), fan::tr("Picture")) || !gui::settings_filter_hides(fan::tr("Bio"))) {
          std::string filter = std::move(gui::settings_filter);
          gui::settings_filter.clear();
          render_profile_settings_tab();
          gui::settings_filter = std::move(filter);
        }
      });
      tab(fan::tr("Theme"), [&] { render_theme_tab(); });
      if (!any) {
        gui::text_disabled(fan::tr("No setting matches the search"));
      }
      gui::end_child();
      gui::settings_filter.clear();
      return;
    }
    int flat_bar = gui::push_flat_tab(true);
    // in a narrow panel the icons come closer together, one cut short left stray dots beside it
    f32_t tab_pad = std::clamp(std::floor((gui::get_content_region_avail().x / 6.f - gui::get_font_size() * 1.3f -
      gui::get_style().ItemInnerSpacing.x - 6.f) * 0.5f), 1.f, gui::get_style().FramePadding.x);
    fan::vec2 tab_padding(tab_pad, gui::get_style().FramePadding.y);
    gui::push_style_var(gui::style_var_frame_padding, tab_padding);
    bool settings_tabs_open = gui::begin_tab_bar("SettingsTabs");
    gui::pop_style_var();
    gui::pop_style_color(flat_bar);
    if (settings_tabs_open) {
      // each tab with a small icon before its name, as the Lantern launcher's menu has. The icon is at the tab's left,
      // so it still shows when a narrow panel cuts the name short. Spaces in the label make its room; the id after
      // ### stays the English name, so the chosen tab is remembered whatever the language
      // Too narrow for all the names: only the open tab has its name (when that fits), the others an icon and a tooltip.
      // Names cut to nothing left stray dots beside the icons
      static std::string open_tab = "Stream";
      f32_t tab_icon = gui::get_font_size() * 0.9f;
      f32_t tab_space = std::max(1.f, gui::calc_text_size(" ").x);
      f32_t icon_room = std::ceil((tab_icon + 4.f) / tab_space) * tab_space;
      f32_t names = 0.f, icons = 0.f;
      for (const char* key : {"Stream", "Camera", "Audio", "Chat", "Profile", "Theme"}) {
        names += gui::calc_text_size(fan::tr(key)).x;
        icons += icon_room + tab_pad * 2.f + gui::get_style().ItemInnerSpacing.x + 2.f;
      }
      f32_t tabs_room = gui::get_content_region_avail().x;
      bool all_names = icons + names <= tabs_room;
      bool open_name = icons + gui::calc_text_size(fan::tr(open_tab.c_str())).x <= tabs_room;
      auto icon_tab = [&](const char* key, icon_e icon, gui::window_flags_t flags = 0) {
        f32_t icon_size = tab_icon;
        bool named = all_names || (open_name && open_tab == key);
        std::string label(std::size_t(std::ceil((icon_size + 4.f) / tab_space)), ' ');
        if (named) {
          label += fan::tr(key);
        }
        label += "###";
        label += key;
        int flat = gui::push_flat_tab(open_tab == key);
        gui::push_style_var(gui::style_var_frame_padding, tab_padding);
        bool open = gui::begin_tab_item(label, nullptr, flags | gui::tab_item_flags_no_tooltip); // its own tooltip has the icon's spaces in it
        gui::pop_style_var();
        gui::pop_style_color(flat);
        fan::vec2 min = gui::get_item_rect_min(), max = gui::get_item_rect_max();
        fan::vec2 c(named ? min.x + tab_pad + icon_size * 0.5f : (min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f);
        if (!named && gui::is_item_hovered()) {
          gui::set_tooltip(fan::tr(key));
        }
        if (open) {
          open_tab = key;
          gui::tab_underline(min, max);
        }
        gui::draw_icon(gui::get_window_draw_list(), icon, c, icon_size, gui::get_color_u32(open ? gui::col_text : gui::col_text_disabled));
        if (open && !named) {
          // only icons fit: the open one's name over its settings
          gui::spacing();
          gui::title(fan::tr(key), 1.1f);
        }
        return open;
      };
      // the settings scroll on their own, the search and the tabs stay where they are
      auto page = [](auto&& render) {
        gui::begin_child("##settings_page", fan::vec2(0, 0));
        render();
        gui::end_child();
      };
      if (icon_tab("Stream", icon_e::monitor)) {
        page([&] { window_handler.render_stream_settings_content_compact(); });
        gui::end_tab_item();
      }
      if (icon_tab("Camera", icon_e::camera)) {
        page([&] { render_camera_tab(); });
        gui::end_tab_item();
      }
      if (icon_tab("Audio", icon_e::speaker)) {
        page([&] { render_audio_tab(); });
        gui::end_tab_item();
      }
      if (icon_tab("Chat", icon_e::chat)) {
        page([&] { render_chat_settings_tab(); });
        gui::end_tab_item();
      }
      bool select_profile = settings_profile_requested;
      settings_profile_requested = false;
      if (icon_tab("Profile", icon_e::users, select_profile ? gui::tab_item_flags_set_selected : 0)) {
        page([&] { render_profile_settings_tab(); });
        gui::end_tab_item();
      }
      if (icon_tab("Theme", icon_e::palette)) {
        page([&] { render_theme_tab(); });
        gui::end_tab_item();
      }
      gui::end_tab_bar();
    }
  }

void render_thread_t::ecps_gui_t::render_side_panel_handle(fan::vec2 size, int side) {
    fan::vec2 at = gui::get_cursor_screen_pos();
    gui::push_id(side);
    gui::invisible_button("##side_panel_handle", size);
    gui::pop_id();
    bool hot = gui::is_item_hovered() || gui::is_item_active();
    if (hot) {
      gui::set_mouse_cursor(side == 1 ? gui::mouse_cursor_resize_ns : gui::mouse_cursor_resize_ew);
    }
    f32_t hide_below = side == 1 ? side_hide_below * 0.6f : side_hide_below;
    bool will_hide = false;
    f32_t& stored = side == 1 ? side_panel_height : side == 0 ? stream_settings.settings_panel_width : side_left_width;
    if (gui::is_item_active()) {
      fan::vec2 delta = gui::get_io().MouseDelta;
      fan::vec2 area = side_view_max - side_view_min;
      if (!side_panel_resizing) {
        side_panel_resizing = true;
        side_resizing_side = side;
        // from the width on the screen: what is stored can be wider (two open sides get less room each)
        f32_t shown = side == 0 ? side_view_max.x - at.x : side == 2 ? at.x + size.x - side_view_min.x : stored;
        side_drag_raw = side == 1 ? stored : std::min(stored, std::max(shown, 250.f));
        side_size_before_drag = side_drag_raw;
      }
      side_drag_raw += side == 1 ? -delta.y : side == 0 ? -delta.x : delta.x;
      stored = std::clamp(side_drag_raw, side == 1 ? 150.f : 250.f, (side == 1 ? area.y : area.x) * 0.7f);
      will_hide = side_drag_raw < hide_below;
      if (will_hide) {
        gui::set_tooltip(side == 1 ? fan::tr("Drop at the edge to hide; drag out to show") : fan::tr("Let go to hide it. The mouse in the bottom corner brings it back"));
      }
    }
    else if (side_panel_resizing && side_resizing_side == side && !fan::window::is_mouse_down(0)) {
      side_panel_resizing = false;
      side_resizing_side = -1;
      if (side_drag_raw < hide_below) {
        if (side == 1) {
          side_hidden[side] = true;
        }
        else {
          tuck_side_away(side);
        }
        // the drag squeezed the size down to the smallest one: what comes back is the size it had before it. A side that
        // slides out over the stream not wider than a quarter of the window: a wide one pushed away in one drag came
        // back wide over the picture
        stored = side == 1 ? std::max(side_size_before_drag, 150.f) :
          std::clamp(side_size_before_drag, 250.f, std::max(250.f, (side_view_max.x - side_view_min.x) * 0.25f));
      }
      save_side_panel_layout();
    }
    // the panel's own edge lights up under the mouse, nothing is drawn otherwise
    if (hot) {
      std::uint32_t color = will_hide ? 0xff4040ffu : gui::widget_palette.accent_hover;
      fan::vec2 a = side == 0 ? fan::vec2(at.x + size.x - 2.f, at.y) : side == 1 ? fan::vec2(at.x, at.y + size.y - 2.f) : at;
      fan::vec2 b = side == 1 ? a + fan::vec2(size.x, 2.f) : a + fan::vec2(2.f, size.y);
      gui::get_window_draw_list()->add_rect_filled(a, b, color);
    }
  }

void render_thread_t::ecps_gui_t::render_side_grip(fan::vec2 size, int side) {
    fan::vec2 at = gui::get_cursor_screen_pos();
    gui::push_id(side);
    bool clicked = gui::invisible_button("##side_grip", size);
    gui::pop_id();
    bool active = gui::is_item_active();
    bool hot = gui::is_item_hovered() || active;
    fan::vec2 m = gui::get_io().MousePos;
    fan::vec2 area = side_view_max - side_view_min;
    f32_t distance = side == 2 ? m.x - side_view_min.x : side == 0 ? side_view_max.x - m.x : side_view_max.y - m.y;
    f32_t smallest = side == 1 ? 150.f : 250.f;
    f32_t largest = (side == 1 ? area.y : area.x) * 0.7f;
    std::string names;
    for (int panel : panels_docked(side)) {
      names = names.empty() ? std::string(side_panel_name(panel)) : fan::trf("{} and {}", names, side_panel_name(panel));
    }
    if (hot) {
      gui::set_mouse_cursor(side == 1 ? gui::mouse_cursor_resize_ns : gui::mouse_cursor_resize_ew);
      if (!active) {
        gui::set_tooltip(fan::trf("Show {} (click or drag to size)", names));
      }
    }
    if (active && gui::is_mouse_dragging(0, 4.f)) {
      side_grip_dragging = side;
      // where it will come to
      f32_t shown = std::clamp(distance, smallest, largest);
      fan::vec2 a, b;
      switch (side) {
        case 0: a = fan::vec2(side_view_max.x - shown, side_view_min.y); b = side_view_max; break;
        case 1: a = fan::vec2(side_view_min.x, side_view_max.y - shown); b = side_view_max; break;
        default: a = side_view_min; b = fan::vec2(side_view_min.x + shown, side_view_max.y); break;
      }
      auto* list = gui::get_foreground_draw_list();
      list->add_rect_filled(a, b, accent_alpha(accent_hover_u32, 0x40), 8.f);
      list->add_rect(a, b, accent_hover_u32, 8.f, 0, 2.f);
      fan::vec2 text_size = gui::calc_text_size(names);
      list->add_text((a + b) * 0.5f - text_size * 0.5f, 0xffffffffu, names.c_str());
    }
    else if (side_grip_dragging == side && !active) {
      // let go after a drag: as wide as it was dragged
      side_grip_dragging = -1;
      if (distance > size.x + size.y) {
        (side == 1 ? side_panel_height : side == 0 ? stream_settings.settings_panel_width : side_left_width) =
          std::clamp(distance, smallest, largest);
      }
      side_hidden[side] = false;
      save_side_panel_layout();
    }
    else if (clicked) {
      side_hidden[side] = false;
      save_side_panel_layout();
    }
    // a tab on the edge with an arrow pointing in, so a hidden side is seen and it's clear it opens
    // seen only with the mouse within reach of it (or while it is used), out of the way of the stream otherwise
    f32_t reach = 80.f;
    bool mouse_close = hot || (m.x > at.x - reach && m.x < at.x + size.x + reach && m.y > at.y - reach && m.y < at.y + size.y + reach);
    f32_t& shown_alpha = side_grip_alpha[side];
    shown_alpha += ((mouse_close ? 1.f : 0.f) - shown_alpha) * std::min(1.f, gui::get_io().DeltaTime * 12.f);
    if (shown_alpha < 0.01f) {
      return;
    }
    auto faded = [&](std::uint32_t color) {
      return (color & 0x00ffffffu) | ((std::uint32_t)((color >> 24) * shown_alpha) << 24);
    };
    auto* list = gui::get_window_draw_list();
    std::uint32_t ink = faded(hot ? 0xffffffffu : 0xb0ffffffu);
    std::uint32_t fill = faded(hot ? accent_alpha(accent_u32, 0x90) : 0x28ffffffu);
    fan::vec2 c = at + size * 0.5f;
    f32_t half_short = std::max((side == 1 ? size.y : size.x) * 0.5f - 1.f, 4.f);
    fan::vec2 half = side == 1 ? fan::vec2(36.f, half_short) : fan::vec2(half_short, 36.f);
    list->add_rect_filled(c - half, c + half, fill, half_short);
    fan::vec2 dir = side == 0 ? fan::vec2(-1.f, 0.f) : side == 1 ? fan::vec2(0.f, -1.f) : fan::vec2(1.f, 0.f);
    fan::vec2 across(-dir.y, dir.x);
    f32_t arm = std::min(half_short * 0.75f, 4.f);
    fan::vec2 tip = c + dir * (arm * 0.5f);
    list->add_line(tip, tip - dir * arm + across * arm, ink, 1.8f);
    list->add_line(tip, tip - dir * arm - across * arm, ink, 1.8f);
  }

void render_thread_t::ecps_gui_t::render_side_panel_drop() {
    if (side_panel_moving < 0) {
      return;
    }
    int moving = side_panel_moving;
    // a side whose upper half went empty: what's below moves up
    auto normalize = [&](int side) {
      if (panels_on(side, 0).empty()) {
        for (int panel = 0; panel < side_panel_count; ++panel) {
          if (side_of[panel] == side) {
            side_lower[panel] = false;
          }
        }
        side_front[side] = side_front_lower[side];
      }
    };
    if (!fan::window::is_mouse_down(0)) {
      int to = side_panel_drop;
      bool lower = to >= 0 && to != 1 && side_panel_drop_lower;
      if (to >= 0 && (to != side_of[moving] || lower != lower_of(moving))) {
        int from = side_of[moving];
        side_of[moving] = to;
        side_lower[moving] = lower;
        side_hidden[to] = false;
        front_of(moving) = moving;
        if (from != to) {
          normalize(from);
        }
        normalize(to);
        save_side_panel_layout();
      }
      side_panel_moving = -1;
      side_panel_drop = -1;
      side_panel_drop_lower = 0;
      return;
    }
    fan::vec2 m = gui::get_io().MousePos;
    fan::vec2 min = side_view_min;
    fan::vec2 max = side_view_max;
    fan::vec2 size = max - min;
    f32_t to_right = (max.x - m.x) / size.x;
    f32_t to_bottom = (max.y - m.y) / size.y;
    f32_t to_left = (m.x - min.x) / size.x;
    side_panel_drop = to_right <= to_bottom && to_right <= to_left ? 0 : to_bottom <= to_left ? 1 : 2;
    // the names of the other panels on the drop side, in one half or both
    auto names = [&](int group) {
      std::string out;
      for (int panel : panels_on(side_panel_drop, group)) {
        if (panel != moving) {
          out = out.empty() ? std::string(side_panel_name(panel)) : fan::trf("{} and {}", out, side_panel_name(panel));
        }
      }
      return out;
    };
    // the left and right sides: the lower half of the side puts the panel under the ones there
    side_panel_drop_lower = side_panel_drop != 1 && !names(-1).empty() && m.y > min.y + size.y * 0.5f;
    std::string upper_names = side_panel_drop == 1 ? names(-1) : names(0);
    std::string lower_names = side_panel_drop == 1 ? std::string() : names(1);
    std::string others = side_panel_drop_lower ? lower_names : upper_names;
    fan::vec2 a, b;
    std::string where;
    switch (side_panel_drop) {
      case 0: a = fan::vec2(max.x - size.x * 0.28f, min.y); b = max; break;
      case 1: a = fan::vec2(min.x, max.y - size.y * 0.35f); b = max; break;
      default: a = min; b = fan::vec2(min.x + size.x * 0.28f, max.y); break;
    }
    if (side_panel_drop != 1) {
      if (side_panel_drop_lower) {
        a.y = min.y + size.y * 0.5f;
      }
      else if (!lower_names.empty()) {
        b.y = min.y + size.y * 0.5f;
      }
    }
    if (side_panel_drop_lower && others.empty()) {
      where = fan::trf("{} below {}", side_panel_name(moving), upper_names);
    }
    else if (!side_panel_drop_lower && others.empty() && !lower_names.empty()) {
      where = fan::trf("{} above {}", side_panel_name(moving), lower_names);
    }
    else {
      // whole sentences per side: the words go in a different order in other languages
      int at = side_panel_drop == 0 ? 0 : side_panel_drop == 1 ? 1 : 2;
      static constexpr const char* alone[] = {"{} on the right", "{} at the bottom", "{} on the left"};
      static constexpr const char* together[] = {"Together with {} on the right", "Together with {} at the bottom", "Together with {} on the left"};
      where = others.empty() ? fan::trf(alone[at], side_panel_name(moving)) : fan::trf(together[at], others);
    }
    auto* list = gui::get_foreground_draw_list();
    list->add_rect_filled(min, max, 0x40000000u, 8.f);
    list->add_rect_filled(a, b, accent_alpha(accent_hover_u32, 0x50), 8.f);
    list->add_rect(a, b, accent_hover_u32, 8.f, 0, 2.f);
    fan::vec2 text_size = gui::calc_text_size(where);
    list->add_text((a + b) * 0.5f - text_size * 0.5f, 0xffffffffu, where.c_str());
    gui::set_mouse_cursor(gui::mouse_cursor_resize_all);
  }

// ---- profiles ----------------------------------------------------------------------------------------------------

void render_thread_t::ecps_gui_t::load_own_profile() {
    if (!config.is_object() || !config.contains("profile_set") || !config["profile_set"].is_boolean() ||
      !config["profile_set"].get<bool>()) {
      return;
    }
    profile_bio_input = saved_profile_bio();
    std::string data;
    std::error_code ec;
    if (std::filesystem::is_regular_file(profile_picture_path, ec)) {
      fan::io::file::read(std::string(profile_picture_path), &data);
    }
    if (data.size() <= ecps_backend_t::Protocol::ProfilePictureMax) {
      own_profile_picture.assign(data.begin(), data.end());
    }
    // the preview is made when the settings first show it, the renderer may not be up yet here
    own_profile_preview.revision = 1;
    ecps_backend.set_own_profile(profile_bio_input, own_profile_picture);
  }

std::string render_thread_t::ecps_gui_t::saved_profile_bio() const {
    if (!config.is_object() || !config.contains("profile_bio") || !config["profile_bio"].is_string()) {
      return {};
    }
    return config["profile_bio"].get<std::string>();
  }

void render_thread_t::ecps_gui_t::save_own_profile(const std::string& bio) {
    std::error_code ec;
    bool kept = true;
    if (own_profile_picture.empty()) {
      std::filesystem::remove(profile_picture_path, ec);
      kept = !ec;
    }
    else {
      std::ofstream file(profile_picture_path, std::ios::binary | std::ios::trunc);
      file.write((const char*)own_profile_picture.data(), (std::streamsize)own_profile_picture.size());
      file.close();
      kept = !file.fail();
    }
    write_to_config("profile_bio", bio);
    write_to_config("profile_set", true);
    ecps_backend.set_own_profile(bio, own_profile_picture);
    if (!kept) {
      profile_status = fan::tr("The picture could not be written to disk, it is gone after a restart");
    }
    else {
      profile_status = ecps_backend.connected && !ecps_backend.profiles_supported() ?
        fan::tr("Saved. This server is too old for profiles, others see it once it is updated") : fan::tr("Saved");
    }
  }

void render_thread_t::ecps_gui_t::profile_picture_load(profile_picture_t& picture, const std::vector<std::uint8_t>& webp) {
    if (picture.has) {
      owner->engine.image_unload(picture.image);
      for (auto& i : picture.smaller) {
        owner->engine.image_unload(i);
      }
      picture.smaller.clear();
      picture.has = false;
    }
    if (webp.empty()) {
      return;
    }
    fan::webp::info_t decoded {};
    // true when it failed
    if (fan::webp::decode(webp.data(), webp.size(), &decoded) || !decoded.data) {
      return;
    }
    fan::image::info_t info;
    info.data = decoded.data;
    info.size = decoded.size;
    info.channels = decoded.channels;
    picture.image = owner->engine.image_load(info, smooth_image());
    picture.has = true;
    picture.side = std::min((int)decoded.size.x, (int)decoded.size.y);
    int width = (int)decoded.size.x, height = (int)decoded.size.y;
    const int channels = decoded.channels;
    const std::uint8_t* from = (const std::uint8_t*)decoded.data;
    std::vector<std::uint8_t> level;
    while (std::min(width, height) >= 32) {
      int half_width = width / 2, half_height = height / 2;
      std::vector<std::uint8_t> half((std::size_t)half_width * half_height * channels);
      for (int y = 0; y < half_height; ++y) {
        for (int x = 0; x < half_width; ++x) {
          const std::uint8_t* p = from + ((std::size_t)y * 2 * width + x * 2) * channels;
          const std::uint8_t* below = p + (std::size_t)width * channels;
          for (int c = 0; c < channels; ++c) {
            half[((std::size_t)y * half_width + x) * channels + c] =
              (std::uint8_t)((p[c] + p[c + channels] + below[c] + below[c + channels] + 2) / 4);
          }
        }
      }
      level = std::move(half);
      from = level.data();
      width = half_width;
      height = half_height;
      info.data = level.data();
      info.size = fan::vec2i(width, height);
      picture.smaller.push_back(owner->engine.image_load(info, smooth_image()));
    }
    fan::webp::free_image(decoded.data);
  }

render_thread_t::ecps_gui_t::profile_picture_t* render_thread_t::ecps_gui_t::profile_picture(std::uint32_t profile_id) {
    if (!profile_id) {
      return nullptr;
    }
    auto& picture = profile_pictures[profile_id];
    std::uint32_t revision = ecps_backend.profile_revision(profile_id);
    if (revision && revision != picture.revision) {
      std::vector<std::uint8_t> webp;
      ecps_backend.profile_revision(profile_id, nullptr, &webp);
      profile_picture_load(picture, webp);
      picture.revision = revision;
    }
    return &picture;
  }

bool render_thread_t::ecps_gui_t::render_avatar(const std::string& id, std::uint32_t profile_id, const std::string& name, f32_t size, bool own) {
    fan::vec2 at = gui::get_cursor_screen_pos();
    bool clicked = gui::invisible_button(id.c_str(), fan::vec2(size, size));
    bool hovered = gui::is_item_hovered();
    auto* list = gui::get_window_draw_list();
    draw_avatar(list, at, profile_id, name, size, own);
    if (hovered) {
      list->add_circle(at + size * 0.5f, size * 0.5f, 0x80ffffffu, 0, 1.5f);
      gui::set_mouse_cursor(gui::mouse_cursor_hand);
    }
    return clicked;
  }

void render_thread_t::ecps_gui_t::draw_avatar(gui::draw_list_t* list, fan::vec2 at, std::uint32_t profile_id, const std::string& name, f32_t size, bool own) {
    // our own saved picture, made the first time it is drawn anywhere: only the settings made it before, so after
    // a restart the lists showed the letter until the Profile settings were opened
    if (own && own_profile_preview.revision == 1) {
      own_profile_preview.revision = 0;
      profile_picture_load(own_profile_preview, own_profile_picture);
    }
    auto* picture = own ? &own_profile_preview : profile_picture(profile_id);
    fan::vec2 end = at + fan::vec2(size, size);
    if (picture && picture->has) {
      gui::draw_image_rounded(list, picture->at_size(size), at, end, size * 0.5f);
    }
    else {
      // a colour picked by the name, so the same person keeps theirs
      static constexpr std::uint32_t colors[] = { 0xffc0705au, 0xff5a9a3cu, 0xff3c7ac0u, 0xffa0509au,
        0xff2f8fa8u, 0xff6a5ac8u, 0xff8a8a2au, 0xff4a60d0u };
      std::uint32_t hash = 2166136261u;
      for (unsigned char c : name) {
        hash = (hash ^ c) * 16777619u;
      }
      list->add_circle_filled((at + end) * 0.5f, size * 0.5f, colors[hash % 8], 0);
      // the first letter, a whole UTF-8 character
      std::string letter;
      for (std::size_t i = 0; i < name.size(); ++i) {
        if (i && ((unsigned char)name[i] & 0xc0) != 0x80) {
          break;
        }
        letter += name[i];
      }
      if (letter.size() == 1) {
        letter[0] = (char)std::toupper((unsigned char)letter[0]);
      }
      fan::vec2 letter_size = gui::calc_text_size(letter);
      list->add_text((at + end) * 0.5f - letter_size * 0.5f, 0xffffffffu, letter.c_str());
    }
  }

void render_thread_t::ecps_gui_t::open_profile(std::uint32_t profile_id, std::uint32_t session, bool by_session, const std::string& name, bool own) {
    profile_view_request = true;
    profile_view_own = own;
    profile_view_id = profile_id;
    profile_view_session = session;
    profile_view_by_session = by_session;
    profile_view_name = name;
  }

void render_thread_t::ecps_gui_t::render_profile_window() {
    if (profile_view_request) {
      profile_view_request = false;
      gui::set_next_window_pos(gui::get_mouse_pos() + fan::vec2(8.f, 8.f));
      gui::open_popup("##profile_view");
    }
    if (!gui::begin_popup("##profile_view")) {
      return;
    }
    // by the session (the user list) the profile is found once the server answered
    std::uint32_t profile_id = profile_view_id;
    if (profile_view_by_session) {
      profile_id = ecps_backend.profile_of_session(profile_view_session);
    }
    f32_t width = gui::get_font_size() * 18.f;
    f32_t size = gui::get_font_size() * 7.f;
    gui::dummy(fan::vec2(width, 0.f));
    gui::set_cursor_pos_x(gui::get_cursor_pos_x() + (width - size) * 0.5f);
    render_avatar("##profile_view_picture", profile_id, profile_view_name, size, profile_view_own);
    {
      gui::text_scale_t big(1.3f, gui::font::bold);
      fan::vec2 name_size = gui::calc_text_size(profile_view_name);
      gui::set_cursor_pos_x(gui::get_cursor_pos_x() + std::max(0.f, (width - name_size.x) * 0.5f));
      gui::text(fan::color(1.f, 1.f, 1.f, 1.f), profile_view_name);
    }
    gui::dummy(fan::vec2(0.f, 4.f));
    std::string bio;
    bool loaded = profile_id && ecps_backend.profile_revision(profile_id, &bio) != 0;
    if (profile_view_own) {
      bio = profile_bio_input;
      loaded = true;
    }
    gui::push_text_wrap_pos(gui::get_cursor_pos_x() + width);
    if (!ecps_backend.profiles_supported() && !profile_view_own) {
      gui::text_wrapped_disabled(fan::tr("This server is too old for profiles, update it first"));
    }
    else if (profile_id && !loaded) {
      gui::text_disabled(fan::tr("Loading..."));
    }
    else if (bio.empty()) {
      gui::text_disabled(fan::tr("No bio"));
    }
    else {
      gui::text_wrapped(bio);
    }
    gui::pop_text_wrap_pos();
    gui::end_popup();
  }

// the picture opened in the editor, where the part to keep is picked
bool render_thread_t::ecps_gui_t::profile_pick_picture(const std::string& path) {
    auto image = ecps_load_image(path);
    if (!image || !image->valid() || (image->channels != 3 && image->channels != 4) || image->size.x <= 0 || image->size.y <= 0) {
      profile_status = fan::tr("That picture could not be read");
      return false;
    }
    int width = image->size.x, height = image->size.y, channels = image->channels;
    // at most 2048 pixels a side for the editor, so zooming in still leaves enough of them
    int step = std::max(1, (std::max(width, height) + 2047) / 2048);
    int out_width = std::max(1, width / step), out_height = std::max(1, height / step);
    const std::uint8_t* source = (const std::uint8_t*)image->data.get();
    std::vector<std::uint8_t> rgba((std::size_t)out_width * out_height * 4);
    for (int y = 0; y < out_height; ++y) {
      for (int x = 0; x < out_width; ++x) {
        std::uint32_t sum[4] = {};
        std::uint32_t count = 0;
        for (int sy = y * step; sy < std::min(height, (y + 1) * step); ++sy) {
          for (int sx = x * step; sx < std::min(width, (x + 1) * step); ++sx) {
            const std::uint8_t* p = source + ((std::size_t)sy * width + sx) * channels;
            sum[0] += p[0];
            sum[1] += p[1];
            sum[2] += p[2];
            sum[3] += channels == 4 ? p[3] : 255;
            ++count;
          }
        }
        std::uint8_t* o = &rgba[((std::size_t)y * out_width + x) * 4];
        for (int c = 0; c < 4; ++c) {
          o[c] = (std::uint8_t)(sum[c] / std::max(count, 1u));
        }
      }
    }
    if (profile_crop.texture.has) {
      owner->engine.image_unload(profile_crop.texture.image);
      profile_crop.texture.has = false;
    }
    profile_crop.rgba = std::move(rgba);
    profile_crop.width = out_width;
    profile_crop.height = out_height;
    fan::image::info_t info;
    info.data = profile_crop.rgba.data();
    info.size = fan::vec2i(out_width, out_height);
    info.channels = 4;
    profile_crop.texture.image = owner->engine.image_load(info, smooth_image());
    profile_crop.texture.has = true;
    profile_crop.zoom = 1.f;
    profile_crop.center = fan::vec2(0.5f, 0.5f);
    profile_crop.active = true;
    profile_status.clear();
    return true;
  }

void render_thread_t::ecps_gui_t::profile_crop_square(f32_t& side, fan::vec2& corner) const {
    fan::vec2 size((f32_t)profile_crop.width, (f32_t)profile_crop.height);
    side = std::min(size.x, size.y) / std::max(profile_crop.zoom, 1.f);
    fan::vec2 middle = profile_crop.center * size;
    corner = fan::vec2(std::clamp(middle.x - side * 0.5f, 0.f, size.x - side),
      std::clamp(middle.y - side * 0.5f, 0.f, size.y - side));
  }

// the circle as the WebP that is sent, each pixel the average of the ones it covers. At most 512 pixels a side,
// and never more than the part picked really has
bool render_thread_t::ecps_gui_t::profile_crop_apply() {
    f32_t side;
    fan::vec2 corner;
    profile_crop_square(side, corner);
    const int out = std::clamp((int)side, 128, 512);
    std::vector<std::uint8_t> rgba((std::size_t)out * out * 4);
    f32_t step = side / out;
    for (int y = 0; y < out; ++y) {
      f32_t top = corner.y + y * step, bottom = top + step;
      int y0 = std::clamp((int)top, 0, profile_crop.height - 1);
      int y1 = std::clamp((int)std::ceil(bottom), y0 + 1, profile_crop.height);
      for (int x = 0; x < out; ++x) {
        f32_t left = corner.x + x * step, right = left + step;
        int x0 = std::clamp((int)left, 0, profile_crop.width - 1);
        int x1 = std::clamp((int)std::ceil(right), x0 + 1, profile_crop.width);
        f32_t sum[4] = {};
        f32_t total = 0.f;
        for (int sy = y0; sy < y1; ++sy) {
          // a pixel only partly covered counts that much less
          f32_t part_y = std::max(std::min(bottom, sy + 1.f) - std::max(top, (f32_t)sy), 0.0001f);
          for (int sx = x0; sx < x1; ++sx) {
            f32_t part = part_y * std::max(std::min(right, sx + 1.f) - std::max(left, (f32_t)sx), 0.0001f);
            const std::uint8_t* p = &profile_crop.rgba[((std::size_t)sy * profile_crop.width + sx) * 4];
            for (int c = 0; c < 4; ++c) {
              sum[c] += p[c] * part;
            }
            total += part;
          }
        }
        std::uint8_t* o = &rgba[((std::size_t)y * out + x) * 4];
        for (int c = 0; c < 4; ++c) {
          o[c] = (std::uint8_t)std::min(sum[c] / total + 0.5f, 255.f);
        }
      }
    }
    // the best quality that fits what the server takes
    std::uint8_t* encoded = nullptr;
    std::size_t size = 0;
    for (f32_t quality = 92.f; quality >= 30.f; quality -= 8.f) {
      size = fan::webp::encode_rgba(rgba.data(), fan::vec2((f32_t)out, (f32_t)out), quality, &encoded);
      if (encoded && size && size <= ecps_backend_t::Protocol::ProfilePictureMax) {
        break;
      }
      if (encoded) {
        fan::webp::free_image(encoded);
        encoded = nullptr;
      }
    }
    if (!encoded) {
      profile_status = fan::tr("That picture could not be made into WebP");
      return false;
    }
    own_profile_picture.assign(encoded, encoded + size);
    fan::webp::free_image(encoded);
    profile_picture_load(own_profile_preview, own_profile_picture);
    save_own_profile(saved_profile_bio());
    return true;
  }

void render_thread_t::ecps_gui_t::render_profile_crop() {
    f32_t view = std::min(gui::get_content_region_avail().x, gui::get_font_size() * 16.f);
    fan::vec2 at = gui::get_cursor_screen_pos();
    gui::invisible_button("##profile_crop", fan::vec2(view, view));
    bool hovered = gui::is_item_hovered();
    f32_t side;
    fan::vec2 corner;
    profile_crop_square(side, corner);
    fan::vec2 size((f32_t)profile_crop.width, (f32_t)profile_crop.height);
    if (gui::is_item_active()) {
      // the picture follows the mouse
      fan::vec2 delta = gui::get_io().MouseDelta;
      profile_crop.center = profile_crop.center - delta / view * side / size;
      gui::set_mouse_cursor(gui::mouse_cursor_resize_all);
    }
    else if (hovered) {
      gui::set_mouse_cursor(gui::mouse_cursor_hand);
    }
    if (hovered && gui::get_io().MouseWheel != 0.f) {
      profile_crop.zoom = std::clamp(profile_crop.zoom * std::pow(1.15f, gui::get_io().MouseWheel), 1.f, 8.f);
    }
    // kept inside the picture, so dragging past the edge doesn't pile up
    profile_crop_square(side, corner);
    profile_crop.center = (corner + side * 0.5f) / size;
    auto* list = gui::get_window_draw_list();
    fan::vec2 end = at + fan::vec2(view, view);
    list->add_image((gui::texture_id_t)fan::graphics::image_get_handle(profile_crop.texture.image), at, end,
      corner / size, (corner + side) / size);
    // outside the circle darker: a ring from the circle out to the corners
    fan::vec2 middle = at + fan::vec2(view, view) * 0.5f;
    f32_t radius = view * 0.5f;
    gui::push_clip_rect(at, end, true);
    list->add_circle(middle, radius * 1.22f, 0xa0000000u, 64, radius * 0.44f);
    gui::pop_clip_rect();
    list->add_circle(middle, radius, 0xc0ffffffu, 64, 1.5f);
    gui::text_disabled(fan::tr("Drag to move, scroll to zoom"));
    gui::push_item_width(view);
    f32_t zoom_min = 1.f, zoom_max = 8.f;
    gui::slider_scalar("##profile_crop_zoom", gui::get_imgui_data_type<f32_t>(), &profile_crop.zoom, &zoom_min, &zoom_max,
      "%.1fx", gui::slider_flags_always_clamp);
    gui::pop_item_width();
    if (gui::primary_button(fan::tr("Use picture"))) {
      if (profile_crop_apply()) {
        profile_crop.active = false;
      }
    }
    gui::same_line();
    if (gui::button(fan::tr("Cancel"))) {
      profile_crop.active = false;
    }
    if (!profile_crop.active) {
      owner->engine.image_unload(profile_crop.texture.image);
      profile_crop.texture.has = false;
      profile_crop.rgba = {};
    }
  }

void render_thread_t::ecps_gui_t::render_profile_settings_tab() {
    {
      std::lock_guard<std::mutex> lock(profile_pick_mutex);
      if (!profile_picked.empty()) {
        profile_pick_picture(profile_picked);
        profile_picked.clear();
      }
    }
    if (own_profile_preview.revision == 1) {
      own_profile_preview.revision = 0;
      profile_picture_load(own_profile_preview, own_profile_picture);
    }
    settings_section_icon(icon_e::users, fan::tr("PROFILE"));
    gui::text_wrapped_disabled(fan::tr("Others see your picture next to your messages, and your picture and bio when they click your name"));
    if (profile_crop.active) {
      render_profile_crop();
      return;
    }
    f32_t size = gui::get_font_size() * 5.f;
    fan::vec2 at = gui::get_cursor_screen_pos();
    auto* list = gui::get_window_draw_list();
    gui::dummy(fan::vec2(size, size));
    if (own_profile_preview.has) {
      gui::draw_image_rounded(list, own_profile_preview.at_size(size), at, at + fan::vec2(size, size), size * 0.5f);
    }
    else {
      list->add_circle(at + fan::vec2(size, size) * 0.5f, size * 0.5f, 0x80ffffffu, 0, 1.5f);
      fan::vec2 label = gui::calc_text_size(fan::tr("No picture"));
      list->add_text(at + fan::vec2(size, size) * 0.5f - label * 0.5f, 0x80ffffffu, fan::tr("No picture"));
    }
    gui::same_line(0, 12.f);
    gui::begin_group();
    if (gui::button(own_profile_preview.has ? fan::tr("Change picture...") : fan::tr("Choose picture..."))) {
      fan::graphics::open_file("png,jpg,jpeg,webp,bmp,tga", [this](std::string_view path) {
        std::lock_guard<std::mutex> lock(profile_pick_mutex);
        profile_picked = std::string(path);
      });
    }
    if (own_profile_preview.has && gui::button(fan::tr("Remove picture"))) {
      own_profile_picture.clear();
      profile_picture_load(own_profile_preview, own_profile_picture);
      save_own_profile(saved_profile_bio());
    }
    gui::end_group();
    gui::text(fan::tr("Bio"));
    gui::input_text_multiline("##profile_bio", &profile_bio_input, fan::vec2(-1.f, gui::get_text_line_height() * 4.f));
    if (profile_bio_input.size() > ecps_backend_t::Protocol::ProfileBioMax) {
      // not in the middle of a character
      std::size_t cut = ecps_backend_t::Protocol::ProfileBioMax;
      while (cut && ((unsigned char)profile_bio_input[cut] & 0xc0) == 0x80) {
        --cut;
      }
      profile_bio_input.resize(cut);
    }
    gui::text_disabled(std::to_string(profile_bio_input.size()) + " / " + std::to_string(ecps_backend_t::Protocol::ProfileBioMax));
    if (gui::primary_button(fan::tr("Save bio"))) {
      save_own_profile(profile_bio_input);
    }
    if (!profile_status.empty()) {
      gui::same_line(0, 10.f);
      gui::text_disabled(profile_status);
    }
  }