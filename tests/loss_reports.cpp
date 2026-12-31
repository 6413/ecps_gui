#include "test.h"
#include "../client/loss_reports.h"

using verdict_e = loss_reports_t::verdict_e;

// how often the bitrate goes down when three viewers report loss each second for some seconds
static int lowered(int seconds, std::uint64_t changed_at, bool little = false) {
  loss_reports_t reports;
  std::uint64_t cut = 0;
  int count = 0;
  for (int s = 0; s < seconds; ++s) {
    for (int viewer = 0; viewer < 3; ++viewer) {
      std::uint64_t now = 1'000'000 * ms + s * 1000 * ms + viewer * 100 * ms;
      if (reports.judge(now, changed_at, little, cut) == verdict_e::lower) {
        cut = now;
        ++count;
      }
    }
  }
  return count;
}

TEST("reports of lost packets") {
  check(lowered(1, 0) == 0, "one second of loss lowers nothing", lowered(1, 0));
  check(lowered(2, 0) == 1, "two in a row do", lowered(2, 0));
  check(lowered(8, 0) == 3, "what goes on lowers again every 3 s", lowered(8, 0));
  check(lowered(8, 0, true) == 0, "a still screen's don't count");
  std::uint64_t change = 1'000'000 * ms - 300 * ms;
  check(lowered(3, change) == 0, "loss right after another codec doesn't count", lowered(3, change));
  check(lowered(8, change) >= 1, "loss that stays after it does", lowered(8, change));
}
