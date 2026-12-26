#include "test.h"

// Older apps and servers talk to the new ones: a message keeps its number, name and size for good, new ones come after
// the last. protocol.txt has those that are out there. After adding one: run.sh --write-protocol

namespace fan::event { struct task_t {}; }
namespace fan {
  template <typename... T> void print(const T&...) {}
  struct vec2ui { std::uint32_t x, y; };
  struct vec2si { std::int32_t x, y; };
}
struct __empty_struct {};
#define __language_cpp
#include <_language_specific.h>
#define __ecps_client
struct ecps_backend_t {
#include "../prot.h"
};
fan::event::task_t ecps_backend_t::default_s2c_cb(ecps_backend_t&, const tcp::ProtocolBasePacket_t&) { return {}; }

template <typename T>
static void list(std::vector<std::string>& out, const char* kind, const T& messages) {
  for (std::size_t i = 0; i < T::GetMemberAmount(); ++i) {
    auto* m = messages.NA(i);
    out.push_back(std::string(kind) + " " + std::to_string(i) + " " + m->sn + " " + std::to_string(m->m_DSS));
  }
}

TEST("messages of older apps still fit") {
  auto backend = std::make_unique<ecps_backend_t>();
  std::vector<std::string> now;
  list(now, "tcp_to_server", backend->Protocol_C2S);
  list(now, "tcp_to_client", backend->Protocol_S2C);
  auto udp_server = std::make_unique<ecps_backend_t::ProtocolUDP::C2S_t>();
  auto udp_client = std::make_unique<ecps_backend_t::ProtocolUDP::S2C_t>();
  list(now, "udp_to_server", *udp_server);
  list(now, "udp_to_client", *udp_client);
  now.push_back("tcp_head " + std::to_string(sizeof(ecps_backend_t::ProtocolBasePacket_t)));
  now.push_back("udp_head " + std::to_string(sizeof(ecps_backend_t::ProtocolUDP::BasePacket_t)));

  std::string file = tests_folder + "/protocol.txt";
  if (write_protocol) {
    std::ofstream out(file, std::ios::binary);
    for (auto& line : now) {
      out << line << "\n";
    }
  }
  std::ifstream in(file);
  int known = 0, changed = 0;
  for (std::string line; std::getline(in, line); ++known) {
    if (std::find(now.begin(), now.end(), line) == now.end()) {
      std::printf("    not as it was: %s\n", line.c_str());
      ++changed;
    }
  }
  check(known > 50 && changed == 0, "messages in protocol.txt that are as they were", known - changed);
  if ((int)now.size() > known) {
    std::printf("    %d new, run.sh --write-protocol keeps them\n", (int)now.size() - known);
  }
}

TEST("a stream packet's head") {
  bool same = true;
  for (int i = 0; i < 0x1000; ++i) {
    ecps_backend_t::ScreenShare_StreamHeader_Head_t head {};
    std::uint16_t other = (std::uint16_t)(0xfff - i);
    head.Body.SetSequence((std::uint16_t)i);
    head.Body.SetCurrent(other);
    head.SetPossible((std::uint16_t)i);
    head.SetFlag((std::uint8_t)(i & 0xf));
    same &= head.Body.GetSequence() == i && head.Body.GetCurrent() == other && head.GetPossible() == i && head.GetFlag() == (i & 0xf);
  }
  check(same, "numbers and flags come out as they went in");
}
