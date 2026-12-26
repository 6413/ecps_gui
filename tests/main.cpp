#include "test.h"

std::vector<test_t>& tests() {
  static std::vector<test_t> list;
  return list;
}
std::string tests_folder;
bool write_protocol = false;
static int checks = 0, failed = 0;

void check(bool ok, const char* what, double value) {
  std::printf("  %s  %s (%.2f)\n", ok ? "ok    " : "FAILED", what, value);
  ++checks;
  failed += !ok;
}

// main <this folder> [--write-protocol]
int main(int argc, char** argv) {
  tests_folder = argc > 1 ? argv[1] : ".";
  write_protocol = argc > 2 && std::string(argv[2]) == "--write-protocol";
  for (auto& test : tests()) {
    std::printf("%s\n", test.name);
    std::fflush(stdout);
    int before = checks;
    test.run();
    if (checks == before) {
      check(false, "it checks something");
    }
  }
  std::printf("%d checks, %s\n", checks, failed ? (std::to_string(failed) + " FAILED").c_str() : "all passed");
  return failed != 0;
}
