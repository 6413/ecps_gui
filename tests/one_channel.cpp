#include "test.h"
#include "../client/one_channel.h"

namespace {
  struct id_t { std::uint32_t i = 0; };
  struct entry_t { id_t channel_id; bool join_confirmed = false; };

  // a client with the app's rules, and a server that answers late
  struct client_t {
    std::string join;
    bool host = false;
    std::vector<entry_t> channels;               // what the client thinks
    std::vector<std::uint32_t> on_server;        // where the server has it
    std::vector<std::uint32_t> answers;          // joins the server took, not told yet
    std::size_t most_told = 0;                   // the most channels it was in right after an answer

    void ask(std::uint32_t id) {
      for (auto& c : channels) if (c.channel_id.i == id) return; // in it, or on its way
      channels.push_back({{id}});
      on_server.push_back(id);
      answers.push_back(id);
    }
    void quit(std::uint32_t id) {
      std::erase_if(channels, [&](auto& c) { return c.channel_id.i == id; });
      std::erase(on_server, id);
      std::erase(answers, id);
    }
    void answer() {
      if (answers.empty()) return;
      std::uint32_t id = answers.front();
      answers.erase(answers.begin());
      for (auto& c : channels) if (c.channel_id.i == id) c.join_confirmed = true;
      for (id_t other : one_channel::to_leave(channels, id_t{id})) quit(other.i);
      most_told = std::max<std::size_t>(most_told, std::count_if(channels.begin(), channels.end(), [](auto& c) { return c.join_confirmed; }));
    }
    void settle() { while (!answers.empty()) answer(); }
  };
}

TEST("one channel opens by itself") {
  std::string join;
  bool host = false;
  one_channel::choose_join("anna", join, host);
  one_channel::choose_join("ben", join, host);
  check(join == "ben" && !host, "the second channel replaces the first");
  one_channel::choose_host(true, join, host);
  check(join.empty() && host, "our own replaces somebody's");
  one_channel::choose_join("anna", join, host);
  check(join == "anna" && !host, "somebody's replaces our own");
  one_channel::choose_host(false, join, host);
  check(join == "anna" && !host, "turning our own off leaves the other");
  one_channel::choose_join("", join, host);
  check(join.empty() && !host, "turned off, none opens");
  one_channel::choose_host(true, join, host);
  one_channel::choose_join("", join, host);
  check(host, "turning somebody's off leaves our own");

  join = "anna";
  host = true;
  one_channel::only_one(join, host);
  check(join == "anna" && !host, "a settings file with both on is put right");
  join.clear();
  host = true;
  one_channel::only_one(join, host);
  check(host, "one with only our own stays");
}

TEST("one channel after an update") {
  auto kept = [](std::vector<std::string> names, const char* shared, const char* open) {
    one_channel::keep_one(names, shared, open);
    return names;
  };
  using names_t = std::vector<std::string>;
  check(kept({}, "", "") == names_t{}, "in none: none");
  check(kept({"a"}, "", "b") == names_t{"a"}, "in one: that one");
  check(kept({"a", "b", "c"}, "c", "b") == names_t{"c"}, "in several: the one shared into");
  check(kept({"a", "b", "c"}, "", "b") == names_t{"b"}, "else the open one");
  check(kept({"a", "b"}, "gone", "gone too") == names_t{"a"}, "else the first, never all of them");
}

TEST("in one channel at a time") {
  std::mt19937 random(7);
  int most = 0, unlike = 0, both = 0;
  for (int run = 0; run < 2000; ++run) {
    client_t c;
    for (int i = 0; i < 60; ++i) {
      std::uint32_t id = 1 + random() % 5;
      switch (random() % 8) {
        case 0: case 1: c.ask(id); break;
        case 2: c.quit(id); break;
        case 3: case 4: c.answer(); break;
        case 5: one_channel::choose_join(random() % 3 ? std::to_string(id) : "", c.join, c.host); break;
        case 6: one_channel::choose_host(random() % 3 != 0, c.join, c.host); break;
        case 7: { // the connection is lost or the program updated: back to where it was, and the one that opens by itself
          std::vector<std::string> back;
          for (auto& entry : c.channels) back.push_back(std::to_string(entry.channel_id.i));
          one_channel::keep_one(back, "", std::to_string(id));
          c.channels.clear();
          c.on_server.clear();
          c.answers.clear();
          for (auto& name : back) c.ask(std::stoi(name));
          if (!c.join.empty()) c.ask(std::stoi(c.join));
          if (c.host) c.ask(9);
          break;
        }
      }
      both += c.host && !c.join.empty();
    }
    c.settle();
    most = std::max({most, (int)c.on_server.size(), (int)c.most_told});
    unlike += c.channels.size() != c.on_server.size();
  }
  check(both == 0, "never two that open by themselves", both);
  check(most == 1, "never in two once the server has answered", most);
  check(unlike == 0, "client and server agree", unlike);
}
