// client/update_swap.h with two real processes (Linux; Windows: windows/swap.cpp): this program is the old version and
// starts itself as the new one, once through a start script like nix/start.sh
#include "test.h"
#if defined(__linux__)
#include "../client/update_swap.cpp"
#include <fcntl.h>

using swap_ms = std::chrono::milliseconds;
using swap_state = update_swap_t::state_e;

static int new_version(const std::string& how, const std::string& old_process) {
  auto& swap = update_swap();
  if (!swap.open(old_process)) return 2;
  if (how == "dies") return 3;
  if (how == "hangs") { std::this_thread::sleep_for(std::chrono::seconds(5)); return 4; }
  // a descriptor of the old version (its connections) is not in here
  if (fcntl(std::atoi(std::getenv("SWAP_FD")), F_GETFD) != -1) return 9;
  auto began = update_swap_t::clock_t::now();
  swap.wait_go(swap_ms(4000));
  if (update_swap_t::clock_t::now() - began < swap_ms(80)) return 5; // did not wait for it
  if (how == "dies late") return 6;
  if (how == "orphan") {
    // the old one ended instead of answering
    std::ofstream(std::getenv("SWAP_FILE")) << (swap.is_gone() ? "noticed" : "missed");
    return 0;
  }
  if (swap.old_stays() != (how == "stays") || swap.old_focused() != (how == "stays")) return 7;
  swap.shown();
  if (how == "stays") {
    std::this_thread::sleep_for(swap_ms(150));
    swap.shares();
  }
  return 0;
}
// before main: the started one is no test run
static int swap_child = [] {
  const char* how = std::getenv("SWAP_TEST");
  if (!how) return 0;
  std::ifstream in("/proc/self/cmdline");
  std::string part;
  while (std::getline(in, part, '\0')) {
    if (part.starts_with(update_swap_t::argument)) {
      _exit(new_version(how, part.substr(update_swap_t::argument.size())));
    }
  }
  return 0;
}();

TEST("update beside the old version") {
  char exe[4096] {};
  check(readlink("/proc/self/exe", exe, sizeof(exe) - 1) > 0, "own path");
  int open_one = fcntl(0, F_DUPFD, 40);
  if (open_one < 0) open_one = fcntl(open("/dev/null", O_RDONLY), F_DUPFD, 40);
  setenv("SWAP_FD", std::to_string(open_one).c_str(), 1);
  update_swap_t swap;
  auto run = [&](const char* how, const std::string& program, swap_ms longest = swap_ms(3000)) {
    setenv("SWAP_TEST", how, 1);
    bool ok = swap.start(program, -1, -1, longest);
    while (swap.state() == swap_state::starting) std::this_thread::sleep_for(swap_ms(2));
    return ok;
  };
  auto pause = [] { std::this_thread::sleep_for(swap_ms(120)); };
  check(swap.state() == swap_state::none, "nothing before the start");

  auto script = std::filesystem::temp_directory_path() / ("ecps_swap_" + std::to_string(getpid()) + ".sh");
  std::ofstream(script) << "#!/bin/sh\nx=$(echo a child of the script)\nexec " << exe << " \"$@\"\n";
  std::filesystem::permissions(script, std::filesystem::perms::owner_all);
  for (const std::string& program : {std::string(exe), script.string()}) {
    check(run("", program) && swap.state() == swap_state::ready, "ready");
    pause();
    swap.go();
    check(swap.wait_shown(swap_ms(3000)), "shown");
  }
  std::filesystem::remove(script);

  check(run("stays", exe) && swap.state() == swap_state::ready && !swap.is_shown(), "ready, the old one stays");
  pause();
  swap.go(true, true);
  check(swap.wait_shown(swap_ms(3000)) && !swap.is_sharing(), "shown, the new one knew about it");
  for (int i = 0; i < 400 && !swap.is_sharing(); ++i) std::this_thread::sleep_for(swap_ms(5));
  check(swap.is_sharing(), "then it shares");

  check(run("dies", exe) && swap.state() == swap_state::failed, "ends at once: the old one goes on");
  check(run("hangs", exe, swap_ms(300)) && swap.state() == swap_state::failed && !swap.is_gone(), "hangs: the old one goes on");
  swap.end_new();
  check(swap.state() == swap_state::none, "and it is ended");
  check(run("dies late", exe) && swap.state() == swap_state::ready, "ready, then ends");
  pause();
  swap.go();
  check(!swap.wait_shown(swap_ms(3000)), "noticed");
  check(!swap.start("/no such/program"), "no such program");
  update_swap_t late;
  check(!late.open("2147483646") && !late.open("") && !late.open("x"), "no old version: a normal start");

  // the old version is killed while the new one waits for its answer
  auto told = std::filesystem::temp_directory_path() / ("ecps_swap_" + std::to_string(getpid()) + ".txt");
  setenv("SWAP_FILE", told.c_str(), 1);
  setenv("SWAP_TEST", "orphan", 1);
  if (pid_t old = fork(); old == 0) {
    update_swap_t own;
    own.start(exe);
    while (own.state() == swap_state::starting) std::this_thread::sleep_for(swap_ms(2));
    std::this_thread::sleep_for(swap_ms(150));
    _exit(0);
  }
  else {
    waitpid(old, nullptr, 0);
  }
  std::string text;
  for (int i = 0; i < 300 && text.empty(); ++i) {
    std::this_thread::sleep_for(swap_ms(5));
    std::ifstream(told) >> text;
  }
  check(text == "noticed", "the new one notices that the old one is gone");
  std::filesystem::remove(told);
  unsetenv("SWAP_TEST");
  ::close(open_one);
}
#endif
