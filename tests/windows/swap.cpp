// client/update_swap.h with two real processes, no windows: this program is the old version and starts itself as the new
// one. g++ -std=c++20 -static swap.cpp -o swap.exe && swap.exe
#include <cstdio>
#include "../../client/update_swap.h"

using ms = std::chrono::milliseconds;
static int failed = 0;
static void check(bool ok, const char* what) {
  std::printf("  %s  %s\n", ok ? "ok    " : "FAILED", what);
  failed += !ok;
}
// windows far off the screen, never activated: nothing of them is seen
static HWND test_window(int size) {
  HWND w = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"STATIC", L"swap test", WS_POPUP, -30000, -30000, size, size, nullptr, nullptr, nullptr, nullptr);
  SetWindowPos(w, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
  return w;
}
// the next of these windows under this one
static HWND next_under(HWND window, std::initializer_list<HWND> windows) {
  for (HWND w = GetWindow(window, GW_HWNDNEXT); w; w = GetWindow(w, GW_HWNDNEXT)) {
    for (HWND one : windows) {
      if (w == one) return w;
    }
  }
  return nullptr;
}
static update_swap_t::state_e wait_state(update_swap_t& swap) {
  while (swap.state() == update_swap_t::state_e::starting) {
    Sleep(5);
  }
  return swap.state();
}

int main(int argc, char** argv) {
  std::wstring exe(32768, L'\0');
  exe.resize(GetModuleFileNameW(nullptr, exe.data(), (DWORD)exe.size()));
  wchar_t way[32] {};
  GetEnvironmentVariableW(L"SWAP_TEST", way, 32);
  std::wstring how = way;
  if (argc > 1 && std::string_view(argv[1]).starts_with(update_swap_t::argument)) {
    auto& swap = update_swap();
    if (!swap.open(std::string_view(argv[1]).substr(update_swap_t::argument.size()))) return 2;
    if (how == L"window") {
      HWND old = swap.other_window(), own = test_window(300);
      bool over = next_under(own, {old}) == old; // Windows puts it over the old one
      bool placed = update_swap_t::place_under(own, old);
      swap.wait_go(ms(4000));
      if (!old || !over || !placed) return 8;
      swap.shown();
      Sleep(400);
      return 0;
    }
    if (how == L"dies") return 3;
    if (how == L"hangs") { Sleep(5000); return 4; }
    Sleep(150);
    auto began = update_swap_t::clock_t::now();
    swap.wait_go(ms(4000));
    if (update_swap_t::clock_t::now() - began < ms(80)) return 5; // did not wait for it
    if (how == L"dies late") return 6;
    if (swap.old_stays() != (how == L"stays")) return 7;
    Sleep(100);
    swap.shown();
    if (how == L"stays") {
      Sleep(150);
      swap.shares();
    }
    return 0;
  }
  using state_e = update_swap_t::state_e;
  update_swap_t swap;
  auto run = [&](const wchar_t* w, ms longest) { SetEnvironmentVariableW(L"SWAP_TEST", w); return swap.start(exe, L"", longest); };
  check(swap.state() == state_e::none, "nothing before the start");
  for (int i = 0; i < 2; ++i) {
    check(run(L"", ms(3000)) && wait_state(swap) == state_e::ready, i ? "again: ready" : "ready");
    Sleep(120);
    swap.go();
    check(swap.wait_shown(ms(3000)), "shown");
  }
  check(run(L"stays", ms(3000)) && wait_state(swap) == state_e::ready && !swap.is_shown(), "ready, the old one stays");
  Sleep(120);
  swap.go(true);
  check(swap.wait_shown(ms(3000)) && swap.is_shown() && !swap.is_sharing(), "shown, the new one knew about it");
  for (int i = 0; i < 200 && !swap.is_sharing() && !swap.is_gone(); ++i) {
    Sleep(5);
  }
  check(swap.is_sharing(), "then it shares");
  {
    HWND under = test_window(200), old = test_window(400), small = test_window(100), over = test_window(200);
    check(swap.other_window() == nullptr || swap.is_gone(), "no window of one that is gone");
    check(run(L"window", ms(3000)) && wait_state(swap) == state_e::ready, "a new version with a window");
    swap.go(true);
    check(swap.wait_shown(ms(3000)), "it found the old one's window");
    HWND own = swap.other_window();
    check(own && next_under(old, {own, under, over, small}) == own, "it lies right under the old one");
    check(next_under(over, {own, old}) == old, "what covered the old one still covers both");
    check(own && next_under(own, {under, old, over, small}) == under, "what was under it still is");
    for (HWND w : {under, old, small, over}) DestroyWindow(w);
  }
  check(run(L"dies", ms(3000)) && wait_state(swap) == state_e::failed, "ends at once: the old one goes on");
  check(run(L"hangs", ms(300)) && wait_state(swap) == state_e::failed, "hangs: the old one goes on");
  swap.end_new();
  check(swap.state() == state_e::none, "and it is ended");
  check(run(L"dies late", ms(3000)) && wait_state(swap) == state_e::ready, "ready, then ends");
  Sleep(120);
  swap.go();
  check(!swap.wait_shown(ms(3000)), "noticed");
  check(run(L"", ms(3000)) && wait_state(swap) == state_e::ready, "ready, the settings changed meanwhile");
  swap.end_new();
  check(run(L"", ms(3000)) && wait_state(swap) == state_e::ready, "started again with them");
  swap.end_new();
  check(!swap.start(L"C:\\no such\\program.exe", L""), "no such program");
  update_swap_t late;
  check(!late.open("4294967294") && !late.open("") && !late.open("x"), "an old version that is gone: a normal start");
  std::printf("%s\n", failed ? "FAILED" : "all passed");
  return failed;
}
