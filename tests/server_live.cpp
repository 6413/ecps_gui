// Starts the real server and does to it what the internet does: server_live <server> [a program to run it with ...]
// Its own port and folder, only on this computer. Linux
#include <chrono>
#include <arpa/inet.h>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <netinet/in.h>
#include <poll.h>
#include <random>
#include <string>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

static int failed = 0;
static void check(bool ok, const char* what, double value = 0) {
  std::printf("  %s  %s (%.2f)\n", ok ? "ok    " : "FAILED", what, value);
  failed += !ok;
}
static sockaddr_in address {};
static pid_t server = -1;
static std::mt19937 random_number(11);

static int connect_to() {
  int s = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0), small = 2048;
  setsockopt(s, SOL_SOCKET, SO_RCVBUF, &small, sizeof(small));
  if (connect(s, (sockaddr*)&address, sizeof(address)) != 0) {
    close(s);
    return -1;
  }
  return s;
}
static void drop(int s) {
  linger hard {1, 0};
  setsockopt(s, SOL_SOCKET, SO_LINGER, &hard, sizeof(hard));
  close(s);
}
static std::vector<std::uint8_t> packet(std::uint16_t command, std::size_t size) {
  std::vector<std::uint8_t> out(6 + size);
  std::uint32_t id = random_number();
  std::memcpy(out.data(), &id, 4);
  std::memcpy(out.data() + 4, &command, 2);
  for (std::size_t i = 6; i < out.size(); ++i) {
    out[i] = (std::uint8_t)random_number();
  }
  return out;
}
static void say(int s, const std::vector<std::uint8_t>& data) { (void)!send(s, data.data(), data.size(), MSG_NOSIGNAL | MSG_DONTWAIT); }
static bool alive() { return waitpid(server, nullptr, WNOHANG) == 0; }
// a newcomer still gets the answer to its key
static bool answers() {
  int s = connect_to();
  if (s < 0) {
    return false;
  }
  say(s, packet(1, 32));
  std::size_t got = 0;
  for (pollfd p {s, POLLIN, 0}; got < 6 + 80 && poll(&p, 1, 5000) > 0; ) {
    std::uint8_t data[4096];
    auto n = recv(s, data, sizeof(data), 0);
    if (n <= 0) {
      break;
    }
    got += (std::size_t)n;
  }
  close(s);
  return got >= 6 + 80;
}
static long memory_kb() {
  std::ifstream in("/proc/" + std::to_string(server) + "/status");
  for (std::string line; std::getline(in, line); ) {
    if (line.rfind("VmRSS:", 0) == 0) {
      return std::atol(line.c_str() + 6);
    }
  }
  return 0;
}
static void start(char** command, int port) {
  server = fork();
  if (server == 0) {
    int log = open("log", O_WRONLY | O_CREAT | O_APPEND, 0644);
    dup2(log, 1);
    dup2(log, 2);
    setenv("ECPS_WEB", "0", 1);
    setenv("MALLOC_PERTURB_", "165", 1); // freed memory is overwritten: what still uses it shows
    std::vector<char*> args;
    for (; *command; ++command) {
      args.push_back(*command);
    }
    std::string p = std::to_string(port);
    args.push_back(p.data());
    args.push_back(nullptr);
    execvp(args[0], args.data());
    _exit(127);
  }
  for (int i = 0; i < 100 && alive() && !answers(); ++i) {
    usleep(100'000);
  }
}

int main(int argc, char** argv) {
  if (argc < 2) {
    return 2;
  }
  // the program is started in a folder of its own
  std::vector<std::string> full(argv + 1, argv + argc);
  for (int i = 1; i < argc; ++i) {
    if (std::filesystem::exists(full[i - 1])) {
      full[i - 1] = std::filesystem::absolute(full[i - 1]).string();
    }
    argv[i] = full[i - 1].data();
  }
  char folder[] = "/tmp/ecps_server_test_XXXXXX";
  if (!mkdtemp(folder) || chdir(folder) != 0) {
    return 2;
  }
  int port = 45000 + getpid() % 2000;
  address.sin_family = AF_INET;
  address.sin_port = htons((std::uint16_t)port);
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

  std::printf("a server with broken saved files\n");
  for (const char* name : {"channels.dat", "profiles.dat"}) {
    std::ofstream out(name, std::ios::binary);
    for (int i = 0; i < 5000; ++i) {
      out.put((char)random_number());
    }
  }
  start(argv + 1, port);
  check(alive() && answers(), "starts and answers");
  check(std::filesystem::exists("channels.dat.broken"), "keeps a copy of what it could not read");

  std::printf("messages of nonsense\n");
  for (int i = 0; i < 400 && alive(); ++i) {
    int s = connect_to();
    if (s < 0) {
      continue;
    }
    if (i % 2) {
      say(s, packet(1, 32));
    }
    for (int k = 0; k < 5; ++k) {
      say(s, packet((std::uint16_t)(random_number() % 60), random_number() % 200));
    }
    i % 3 ? drop(s) : (void)close(s);
  }
  int udp = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
  for (int i = 0; i < 5000; ++i) {
    std::uint8_t data[2000];
    for (auto& byte : data) {
      byte = (std::uint8_t)random_number();
    }
    sendto(udp, data, random_number() % sizeof(data), MSG_DONTWAIT, (sockaddr*)&address, sizeof(address));
  }
  check(alive() && answers(), "still answers");

  std::printf("clients that never read\n");
  std::vector<int> stuck;
  for (int i = 0; i < 10; ++i) {
    int s = connect_to();
    if (s >= 0) {
      say(s, packet(1, 32));
      stuck.push_back(s);
    }
  }
  usleep(300'000);
  long before = memory_kb();
  // each that comes and goes is told to all of them
  for (int i = 0; i < 60'000 && alive(); ++i) {
    int s = connect_to();
    if (s >= 0) {
      drop(s);
    }
    if (i % 100 == 99) {
      usleep(5'000);
    }
  }
  int closed = 0;
  for (int s : stuck) {
    // what waits is read, after it comes the end if the server hung up
    std::uint8_t data[65536];
    long n;
    while ((n = recv(s, data, sizeof(data), MSG_DONTWAIT)) > 0) {
    }
    closed += n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK);
    drop(s);
  }
  check(closed == (int)stuck.size() && closed == 10, "are disconnected", closed);
  check(memory_kb() - before < 8'000, "and fill no memory, KB more", (double)(memory_kb() - before));
  check(alive() && answers(), "still answers");

  std::printf("a restart, as an update does it\n");
  {
    auto now_ms = [] { return (double)std::chrono::duration_cast<std::chrono::microseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count() / 1000.0; };
    int s = connect_to();
    say(s, packet(1, 32));
    usleep(200'000);
    double from = now_ms();
    kill(server, SIGTERM);
    bool told = false;
    for (pollfd p {s, POLLIN, 0}; !told && now_ms() - from < 2000 && poll(&p, 1, 500) > 0; ) {
      std::uint8_t data[4096];
      told = recv(s, data, sizeof(data), 0) <= 0;
    }
    double told_ms = now_ms() - from;
    close(s);
    int ended = -1;
    waitpid(server, &ended, 0);
    start(argv + 1, port);
    double back_ms = now_ms() - from;
    // the clients come back by this: they see their connection close and try again at once
    check(told && told_ms < 200, "clients are told at once, ms", told_ms);
    check(ended == 0 && alive() && answers() && back_ms < 1000, "and it is back on the same port, ms", back_ms);
  }

  kill(server, SIGTERM);
  int status = -1;
  for (int i = 0; i < 100 && waitpid(server, &status, WNOHANG) == 0; ++i) {
    usleep(50'000);
  }
  check(status == 0, "stops when asked to", status);
  if (status != 0) {
    kill(server, SIGKILL);
  }
  if (failed) {
    std::printf("the server's last lines:\n");
    std::fflush(stdout);
    (void)!std::system("tail -8 log");
  }
  std::filesystem::current_path("/");
  std::error_code ec;
  std::filesystem::remove_all(folder, ec);
  std::printf(failed ? "%d FAILED\n" : "all passed\n", failed);
  return failed != 0;
}
