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
#include <openssl/evp.h>
#include <openssl/kdf.h>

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
// a client that speaks properly: the key exchange of fan's network_crypto, then sealed records. Commands and sizes as in
// protocol.txt
struct client_t {
  using bytes = std::vector<std::uint8_t>;
  int s = -1;
  std::uint32_t session = 0, member = 0;
  std::uint16_t channel = 0;
  std::uint8_t send_key[32], get_key[32];
  std::uint64_t sent = 0, got = 0;
  bytes waiting;
  std::vector<std::pair<int, bytes>> messages;

  static bool cipher(bool seal, const std::uint8_t* key, std::uint64_t count, std::uint8_t* record, int size) {
    std::uint8_t nonce[12] = {};
    std::memcpy(nonce + 4, &count, 8);
    auto* c = EVP_CIPHER_CTX_new();
    int n = 0;
    bool ok = EVP_CipherInit_ex(c, EVP_chacha20_poly1305(), nullptr, key, nonce, seal) == 1 &&
      (seal || EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_AEAD_SET_TAG, 16, record + 2 + size) == 1) &&
      EVP_CipherUpdate(c, nullptr, &n, record, 2) == 1 && EVP_CipherUpdate(c, record + 2, &n, record + 2, size) == 1 &&
      EVP_CipherFinal_ex(c, record + 2 + size, &n) == 1 && (!seal || EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_AEAD_GET_TAG, 16, record + 2 + size) == 1);
    EVP_CIPHER_CTX_free(c);
    return ok;
  }
  void tell(std::uint16_t command, const bytes& rest) {
    bytes out(2 + 6 + rest.size() + 16);
    std::uint16_t size = (std::uint16_t)(6 + rest.size());
    std::uint32_t id = command;
    std::memcpy(&out[0], &size, 2);
    std::memcpy(&out[2], &id, 4);
    std::memcpy(&out[6], &command, 2);
    std::copy(rest.begin(), rest.end(), out.begin() + 8);
    cipher(true, send_key, sent++, out.data(), size);
    say(s, out);
  }
  void hear(int ms = 150) {
    for (pollfd p {s, POLLIN, 0}; poll(&p, 1, ms) > 0; ) {
      std::uint8_t data[16384];
      auto n = recv(s, data, sizeof(data), 0);
      if (n <= 0) {
        return;
      }
      waiting.insert(waiting.end(), data, data + n);
      for (std::uint16_t size; waiting.size() >= 2 && (std::memcpy(&size, waiting.data(), 2), waiting.size() >= 18u + size); ) {
        if (!cipher(false, get_key, got++, waiting.data(), size)) {
          return;
        }
        if (size >= 6) {
          messages.push_back({waiting[6] | waiting[7] << 8, bytes(waiting.begin() + 8, waiting.begin() + 2 + size)});
        }
        waiting.erase(waiting.begin(), waiting.begin() + 18 + size);
      }
    }
  }
  // the last one of a kind, null without
  const bytes* last(int command, std::size_t size) {
    for (std::size_t i = messages.size(); i-- > 0; ) {
      if (messages[i].first == command && messages[i].second.size() == size) {
        return &messages[i].second;
      }
    }
    return nullptr;
  }
  bool start() {
    s = connect_to();
    std::uint8_t mine[32], answer[86], dh[64], keys[144], salt[96];
    std::size_t size = 32;
    EVP_PKEY* key = EVP_PKEY_Q_keygen(nullptr, nullptr, "X25519");
    if (s < 0 || !key || EVP_PKEY_get_raw_public_key(key, mine, &size) != 1) {
      return false;
    }
    auto hello = packet(1, 32);
    std::memcpy(&hello[6], mine, 32);
    say(s, hello);
    if (recv(s, answer, sizeof(answer), MSG_WAITALL) != sizeof(answer)) {
      return false;
    }
    bool ok = true;
    for (int i = 0; i < 2; ++i) {
      EVP_PKEY* theirs = EVP_PKEY_new_raw_public_key(EVP_PKEY_X25519, nullptr, answer + 6 + 32 * i, 32);
      auto* c = EVP_PKEY_CTX_new(key, nullptr);
      size = 32;
      ok = ok && EVP_PKEY_derive_init(c) == 1 && EVP_PKEY_derive_set_peer(c, theirs) == 1 && EVP_PKEY_derive(c, dh + 32 * i, &size) == 1;
      EVP_PKEY_CTX_free(c);
      EVP_PKEY_free(theirs);
    }
    EVP_PKEY_free(key);
    std::memcpy(salt, mine, 32);
    std::memcpy(salt + 32, answer + 6, 64);
    auto* c = EVP_PKEY_CTX_new_id(EVP_PKEY_HKDF, nullptr);
    const char* info = "ecps udp v1";
    size = sizeof(keys);
    ok = ok && EVP_PKEY_derive_init(c) == 1 && EVP_PKEY_CTX_set_hkdf_md(c, EVP_sha256()) == 1 && EVP_PKEY_CTX_set1_hkdf_salt(c, salt, 96) == 1 &&
      EVP_PKEY_CTX_set1_hkdf_key(c, dh, 64) == 1 && EVP_PKEY_CTX_add1_hkdf_info(c, (const std::uint8_t*)info, std::strlen(info)) == 1 &&
      EVP_PKEY_derive(c, keys, &size) == 1;
    EVP_PKEY_CTX_free(c);
    std::memcpy(send_key, keys + 80, 32);
    std::memcpy(get_key, keys + 112, 32);
    tell(2, {0});
    hear();
    auto* login = last(2, 8);
    if (login) {
      std::memcpy(&session, login->data() + 4, 4);
    }
    return ok && login;
  }
  // command 3 makes a channel, 4 joins one
  bool enter(std::uint16_t command, const bytes& rest) {
    tell(command, rest);
    hear();
    auto* in = last(command == 3 ? 3 : 5, 7);
    if (in) {
      std::memcpy(&channel, in->data() + 1, 2);
      std::memcpy(&member, in->data() + 3, 4);
    }
    return in;
  }
  bytes head() const {
    bytes out(6);
    std::memcpy(&out[0], &channel, 2);
    std::memcpy(&out[2], &member, 4);
    return out;
  }
  void tell_here(std::uint16_t command, const bytes& more) {
    auto rest = head();
    rest.insert(rest.end(), more.begin(), more.end());
    tell(command, rest);
  }
  void watch(std::uint32_t who) {
    bytes rest(5, 1);
    std::memcpy(&rest[1], &who, 4);
    tell_here(26, rest);
  }
  // what the server says it may do to the one it watches: 1 mouse and keyboard, 16 it is about the one watched
  int may() {
    hear();
    auto* flag = last(10, 3);
    return flag ? (*flag)[2] : -1;
  }
  bool got_key() {
    messages.clear();
    hear();
    return last(15, 5);
  }
};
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

  std::printf("remote control of anyone who shares\n");
  {
    client_t host, sharer, viewer;
    bool in = host.start() && sharer.start() && viewer.start() && host.enter(3, {0});
    client_t::bytes channel {(std::uint8_t)host.channel, (std::uint8_t)(host.channel >> 8)};
    in = in && sharer.enter(4, channel) && viewer.enter(4, channel);
    check(in, "three are in a channel");
    auto press = [&] {
      viewer.tell_here(13, {30, 0, 1});
      bool to_host = host.got_key(), to_sharer = sharer.got_key();
      return to_host * 1 + to_sharer * 2;
    };
    host.tell_here(25, {1});
    sharer.tell_here(25, {1});
    sharer.tell_here(8, {1});
    check(viewer.may() == 16 && press() == 0, "one who isn't the host allows it: nothing for who watches the host", viewer.may());
    viewer.watch(sharer.session);
    check(viewer.may() == 17 && press() == 2, "who watches them presses their keys, not the host's", viewer.may());
    host.tell_here(8, {1});
    check(viewer.may() == 17 && press() == 2, "the same with the host's allowed too");
    viewer.watch(host.session);
    check(viewer.may() == 17 && press() == 1, "watching the host it is the host's");
    host.tell_here(8, {0});
    check(viewer.may() == 16 && press() == 0, "the host takes it back");
    viewer.watch(sharer.session);
    sharer.tell_here(25, {0});
    check(viewer.may() == 16 && press() == 0, "a share that ends takes it back too");
    sharer.tell_here(25, {1});
    check(viewer.may() == 16 && press() == 0, "and the next one starts without");
    client_t outside;
    outside.start();
    outside.channel = host.channel;
    outside.tell_here(8, {1});
    outside.watch(sharer.session);
    sharer.tell_here(8, {1});
    usleep(100'000);
    outside.tell_here(13, {30, 0, 1});
    check(!sharer.got_key(), "someone outside the channel presses nothing");
    for (auto* c : {&host, &sharer, &viewer, &outside}) {
      close(c->s);
    }
  }
  std::printf("a channel made with a password\n");
  {
    client_t owner, other;
    client_t::bytes with(66);
    bool made = owner.start() && owner.enter(3, {0});
    with[0] = (std::uint8_t)owner.channel;
    with[1] = (std::uint8_t)(owner.channel >> 8);
    std::memcpy(&with[2], "secret", 6);
    owner.tell(32, with);
    usleep(100'000);
    check(made && other.start() && !other.enter(4, {with[0], with[1]}) && other.last(6, 1), "nobody comes in without it");
    check(other.enter(31, with) || other.last(5, 7), "with it they do");
    close(owner.s);
    close(other.s);
  }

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
