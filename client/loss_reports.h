#pragma once
// What a viewer's report of lost packets means for the shared stream's bitrate. Used by share_congestion_t (backend.h)

#include <cstdint>
#include <utility>

struct loss_reports_t {
  static constexpr std::uint64_t second = 1'000'000'000ull;
  // After another codec the stream starts anew, and what was on its way counts as lost: 12-26 %, though the line was
  // fine. After some changes in a row 20.5 Mb/s became 5.1. A report comes up to a second after its loss
  static constexpr std::uint64_t change_ns = 2'500'000'000ull;

  enum class verdict_e {
    nothing,
    burst, // a single second of loss
    lower
  };

  std::uint64_t last_second = 0;

  static bool from_change(std::uint64_t now, std::uint64_t changed_at) {
    return changed_at && now >= changed_at && now - changed_at < change_ns;
  }
  // the same second of loss as the last report's: each viewer sends one
  bool same_second(std::uint64_t now) const { return now - last_second < 700'000'000ull; }

  verdict_e judge(std::uint64_t now, std::uint64_t changed_at, bool sending_little, std::uint64_t last_cut) {
    if (from_change(now, changed_at) || same_second(now)) {
      return verdict_e::nothing;
    }
    std::uint64_t previous = std::exchange(last_second, now);
    // a still screen sends few packets: a handful lost read as 28%, and the bitrate went down though the line was
    // nearly empty. Going back into the game then began with a bad picture
    if (now - previous > 5 * second / 2 || sending_little) {
      return verdict_e::burst;
    }
    // what was already on its way is still lost and reported after a cut: counted again, one loss took the bitrate
    // from 25.9 to 11.7 Mb/s in two seconds. A loss that really goes on cuts again after this
    return now - last_cut < 5 * second / 2 ? verdict_e::nothing : verdict_e::lower;
  }
};
