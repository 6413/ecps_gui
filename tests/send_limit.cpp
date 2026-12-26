#include "test.h"
#include "../client/send_limit.h"

// an encoder that gives twice the bitrate: what goes out stays at what was chosen
TEST("bitrate limit") {
  send_limit_t limit;
  double bitrate = 12e6, bits = 0;
  int frames = 0;
  for (int i = 0; i < 60 * 30; ++i) {
    if (limit.allows(bitrate, 1000 * ms + i * 1000ull * ms / 60)) {
      std::uint64_t bytes = (std::uint64_t)(bitrate * 2 / 60 / 8);
      limit.sent(bytes);
      bits += bytes * 8.0;
      ++frames;
    }
  }
  check(std::abs(bits / 30 / bitrate - 1.0) < 0.06, "encoder twice over the bitrate: sent, of the chosen one", bits / 30 / bitrate);
  send_limit_t fine;
  int left_out = 0;
  for (int i = 0; i < 60 * 30; ++i) {
    left_out += !fine.allows(bitrate, 1000 * ms + i * 1000ull * ms / 60);
    fine.sent((std::uint64_t)(bitrate / 60 / 8));
  }
  check(left_out == 0, "encoder at the bitrate: frames left out", left_out);
}
