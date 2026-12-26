// The link the browser page gives the app to share a screen from there: a browser only gets a cut off picture of an HDR
// screen. "ecps://share?server=host:port&channel=name", with "#s=key" behind it when the page came by a stream link.
// Any page can open one: the app asks before it does anything with it. Standard library only, tests/app_link.cpp
#pragma once

namespace app_link {
  struct link_t {
    std::string server;  // host:port, empty when not given
    std::string channel;
    std::string key;     // of a stream link into the channel, hex, empty without one
  };
  inline constexpr std::string_view scheme = "ecps";
  inline constexpr std::size_t longest = 2048;

  inline std::string escape(std::string_view text) {
    std::string out;
    for (unsigned char c : text) {
      if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' || c == '_' || c == '.') {
        out += (char)c;
      }
      else {
        out += '%';
        out += "0123456789ABCDEF"[c >> 4];
        out += "0123456789ABCDEF"[c & 15];
      }
    }
    return out;
  }
  inline int hex_digit(char c) {
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
  }
  // nothing when it is no such text, or has control characters in it
  inline std::optional<std::string> unescape(std::string_view text) {
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
      char c = text[i];
      if (c == '%') {
        if (i + 2 >= text.size() || hex_digit(text[i + 1]) < 0 || hex_digit(text[i + 2]) < 0) {
          return std::nullopt;
        }
        c = (char)(hex_digit(text[i + 1]) * 16 + hex_digit(text[i + 2]));
        i += 2;
      }
      if ((unsigned char)c < 32 || c == 127) {
        return std::nullopt;
      }
      out += c;
    }
    return out;
  }

  inline std::string make(const link_t& link) {
    std::string out = std::string(scheme) + "://share?server=" + escape(link.server) + "&channel=" + escape(link.channel);
    return link.key.empty() ? out : out + "#s=" + link.key;
  }
  inline bool is_one(std::string_view text) {
    return text.starts_with("ecps:");
  }
  inline bool valid_server(std::string_view server) {
    std::size_t colon = server.rfind(':');
    if (colon == std::string_view::npos || colon == 0 || server.size() > 260) {
      return false;
    }
    for (char c : server.substr(0, colon)) {
      if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' || c == '.')) {
        return false;
      }
    }
    unsigned port = 0;
    auto [end, failed] = std::from_chars(server.data() + colon + 1, server.data() + server.size(), port);
    return failed == std::errc() && end == server.data() + server.size() && port > 0 && port < 65536;
  }
  inline std::optional<link_t> parse(std::string_view text) {
    constexpr std::string_view start = "ecps://share";
    if (text.size() > longest || !text.starts_with(start)) {
      return std::nullopt;
    }
    text.remove_prefix(start.size());
    if (text.starts_with('/')) { // a browser may put one there
      text.remove_prefix(1);
    }
    if (!text.starts_with('?')) {
      return std::nullopt;
    }
    text.remove_prefix(1);
    link_t link;
    if (std::size_t at = text.find('#'); at != std::string_view::npos) {
      std::string_view behind = text.substr(at + 1);
      text = text.substr(0, at);
      if (!behind.starts_with("s=")) {
        return std::nullopt;
      }
      link.key = behind.substr(2);
      if (link.key.empty() || !std::all_of(link.key.begin(), link.key.end(), [](char c) { return hex_digit(c) >= 0; })) {
        return std::nullopt;
      }
    }
    while (!text.empty()) {
      std::string_view part = text.substr(0, text.find('&'));
      text.remove_prefix(std::min(text.size(), part.size() + 1));
      std::size_t is = part.find('=');
      auto value = unescape(is == std::string_view::npos ? std::string_view() : part.substr(is + 1));
      if (!value) {
        return std::nullopt;
      }
      if (part.substr(0, is) == "server") {
        link.server = *value;
      }
      else if (part.substr(0, is) == "channel") {
        link.channel = *value;
      }
    }
    if (link.channel.empty() || link.channel.size() > 256 || (!link.server.empty() && !valid_server(link.server))) {
      return std::nullopt;
    }
    return link;
  }
}
