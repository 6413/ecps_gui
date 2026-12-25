// The app in a browser: the server serves the page (the client itself, built for the browser by nix/build-web.sh) and
// passes its connections on to its own port, all in its own loop (fan.network.web_relay). To the rest of the server
// a browser is a client like any other.
// ECPS_WEB=0 turns it off, ECPS_WEB_DIR says where the page is, WEB_PORT and WEB_HOST where it listens (8080 on
// 127.0.0.1). Browsers want https from other computers: Caddy or nginx in front (nix/oracle-web-setup.sh)
#pragma once

namespace web_page {
  namespace fs = std::filesystem;

  inline std::string env(const char* name) {
    const char* v = std::getenv(name);
    return v ? v : "";
  }

  // ECPS_WEB_DIR, else web/ in the working folder, next to the server or in a folder above them (the repo layout)
  inline fs::path find(const char* exe) {
    if (std::string d = env("ECPS_WEB_DIR"); !d.empty()) {
      return d;
    }
    std::error_code ec;
    for (fs::path p : {fs::absolute(exe, ec).parent_path(), fs::current_path(ec)}) {
      while (!p.empty()) {
        if (fs::is_regular_file(p / "web" / "index.wasm", ec)) {
          return p / "web";
        }
        if (p == p.parent_path()) {
          break;
        }
        p = p.parent_path();
      }
    }
    return {};
  }

  inline fan::network::web_relay_t g_relay;

  // called once the server listens on its port
  inline void start(uv_loop_t* loop, uint16_t port, const char* exe) {
    std::string off = env("ECPS_WEB");
    if (off == "0" || off == "off" || off == "no") {
      fan::print("web page: off (ECPS_WEB)");
      return;
    }
    fan::network::web_relay_t::options_t options;
    options.directory = find(exe).string();
    if (options.directory.empty()) {
      fan::print("web page: no web folder found next to the server (set ECPS_WEB_DIR), not started");
      return;
    }
    if (std::string v = env("WEB_HOST"); !v.empty()) {
      options.ip = v;
    }
    if (int v = std::atoi(env("WEB_PORT").c_str()); v > 0 && v < 65536) {
      options.port = (uint16_t)v;
    }
    options.target_port = port;
    // the udp port next to the server's own, for the stream: fan sends it over WebRTC there (WEB_RTC_PORT, 0: never)
    std::string rtc = env("WEB_RTC_PORT");
    options.rtc_port = rtc.empty() ? (uint16_t)(port + 1) : (uint16_t)std::atoi(rtc.c_str());
    options.loop = loop;
    options.log = [](const std::string& line) {
      fan::print(line);
      std::fflush(stdout); // into a file or the journal it would wait for a full buffer
    };
    std::string where = "http://" + options.ip + ":" + std::to_string(options.port);
    std::string error = g_relay.start(options);
    if (!error.empty()) {
      fan::print("web page: could not listen on", where + ":", error);
      return;
    }
    fan::print("web page:", where, "from", options.directory);
  }
}
