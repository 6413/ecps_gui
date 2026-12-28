#pragma once

// One channel at a time, and one that opens by itself: the rules, apart from the window and the network (tests/one_channel.cpp)

#include <algorithm>
#include <string>
#include <vector>

namespace one_channel {
  // What opens by itself when the program starts: somebody's channel (join, by its name) or our own (host). Never both
  inline void choose_join(const std::string& name, std::string& join, bool& host) {
    join = name;
    if (!name.empty()) {
      host = false;
    }
  }
  inline void choose_host(bool on, std::string& join, bool& host) {
    host = on;
    if (on) {
      join.clear();
    }
  }
  // both on in a settings file (an old version, or changed by hand): somebody's channel, it came first before too
  inline void only_one(const std::string& join, bool& host) {
    if (!join.empty()) {
      host = false;
    }
  }

  // Where to go back to after an update. Of several (versions before 1.3.29 could be in two) the one shared into, else
  // the one that was open, else the first
  inline void keep_one(std::vector<std::string>& names, const std::string& shared, const std::string& open) {
    if (names.size() < 2) {
      return;
    }
    auto has = [&](const std::string& name) { return !name.empty() && std::find(names.begin(), names.end(), name) != names.end(); };
    std::string stays = has(shared) ? shared : has(open) ? open : names.front();
    names.assign(1, stays);
  }

  // The server let us into a channel: the others we are in, to leave now. Ones still being joined are not left here,
  // their own answer leaves this one
  template <typename channels_t, typename id_t>
  std::vector<id_t> to_leave(const channels_t& channels, id_t entered) {
    std::vector<id_t> others;
    for (const auto& channel : channels) {
      if (channel.channel_id.i != entered.i && channel.join_confirmed) {
        others.push_back(channel.channel_id);
      }
    }
    return others;
  }
}
