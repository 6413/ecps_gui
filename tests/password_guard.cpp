#include "test.h"
#include "../server/password_guard.h"

TEST("password guessing") {
  password_guard_t guard;
  auto key = password_guard_t::key(1, 2);
  std::uint64_t now = 1000 * ms, day = 24 * 3600 * 1000ull * ms;
  int tries = 0;
  for (std::uint64_t end = now + day; now < end; now += 1000 * ms) {
    if (guard.may_try(key, now)) {
      guard.failed(key, now);
      ++tries;
    }
  }
  check(tries < 1500, "wrong passwords one address can try in a day", tries);
  check(guard.may_try(password_guard_t::key(3, 2), now), "another address is not held up", 0);
}
