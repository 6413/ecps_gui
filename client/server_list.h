#pragma once

// The servers the app remembers, apart from the window and the network (tests/server_list.cpp). One of them is connected to
// at a time. The address is what tells them apart, the name is only for the list

#include <charconv>
#include <string>
#include <vector>

namespace server_list {
  struct server_t {
    std::string name, ip, port;
    std::string key() const { return ip + ":" + port; }
    const std::string& title() const { return name.empty() ? ip : name; }
  };

  inline std::string trimmed(const std::string& text) {
    auto from = text.find_first_not_of(" \t\r\n");
    return from == std::string::npos ? std::string() : text.substr(from, text.find_last_not_of(" \t\r\n") - from + 1);
  }
  // 1 to 65535, else 0
  inline unsigned port_of(const std::string& text) {
    unsigned port = 0;
    auto [end, failed] = std::from_chars(text.data(), text.data() + text.size(), port);
    return failed == std::errc() && end == text.data() + text.size() && port < 65536 ? port : 0;
  }
  // without spaces around it and the port as a number is written. False: this can't be a server
  inline bool tidy(server_t& server) {
    server = {trimmed(server.name), trimmed(server.ip), trimmed(server.port)};
    unsigned port = port_of(server.port);
    server.port = std::to_string(port);
    return !server.ip.empty() && port;
  }

  inline int find(const std::vector<server_t>& servers, const std::string& key) {
    for (std::size_t i = 0; i < servers.size(); ++i) {
      if (servers[i].key() == key) {
        return (int)i;
      }
    }
    return -1;
  }
  // at: the one that is edited, -1 for a new one. False: no server, or another one has this address already
  inline bool put(std::vector<server_t>& servers, server_t server, int at = -1) {
    if (!tidy(server)) {
      return false;
    }
    int same = find(servers, server.key());
    if (same != -1 && same != at) {
      return false;
    }
    if (at >= 0 && at < (int)servers.size()) {
      servers[at] = server;
    }
    else {
      servers.push_back(server);
    }
    return true;
  }
}
