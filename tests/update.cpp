#include "test.h"
#include <openssl/evp.h>

// what fan gives to these headers, as little as they need: a "patch" is the size and sum of the old file and the new one
namespace fan {
  using bytes_t = std::vector<std::uint8_t>;
  namespace io { struct file_buffer_t { std::string name; bytes_t data; }; }
  namespace fcs {
    static std::uint8_t sum(const bytes_t& b) { std::uint8_t s = (std::uint8_t)b.size(); for (auto v : b) s = (std::uint8_t)(s * 31 + v); return s; }
    static bytes_t make_patch(const bytes_t& from, const bytes_t& to) { bytes_t out {sum(from)}; out.insert(out.end(), to.begin(), to.end()); return out; }
    static std::optional<bytes_t> apply_patch(const bytes_t& from, const bytes_t& patch) {
      if (patch.empty() || patch[0] != sum(from)) return std::nullopt;
      return bytes_t(patch.begin() + 1, patch.end());
    }
    static bytes_t compress(const std::vector<io::file_buffer_t>& files) { return files[0].data; }
    static std::vector<io::file_buffer_t> decompress(const bytes_t& data) { return {{"", data}}; }
  }
  namespace network::crypto {
    // the real thing, as fan does it
    static bool sha256(const std::uint8_t* data, std::size_t size, std::array<std::uint8_t, 32>& out) {
      return EVP_Digest(data, size, out.data(), nullptr, EVP_sha256(), nullptr) == 1;
    }
    static std::string to_hex(const std::uint8_t* data, std::size_t size) {
      std::string text;
      for (std::size_t i = 0; i < size; ++i) {
        text += "0123456789abcdef"[data[i] >> 4];
        text += "0123456789abcdef"[data[i] & 15];
      }
      return text;
    }
    static bool ed25519_verify(const std::array<std::uint8_t, 32>& key, const std::uint8_t* data, std::size_t size, const std::uint8_t* signature, std::size_t signature_size) {
      EVP_PKEY* k = EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, nullptr, key.data(), key.size());
      EVP_MD_CTX* c = EVP_MD_CTX_new();
      bool ok = signature_size == 64 && EVP_DigestVerifyInit(c, nullptr, nullptr, nullptr, k) == 1 &&
        EVP_DigestVerify(c, signature, signature_size, data, size) == 1;
      EVP_MD_CTX_free(c);
      EVP_PKEY_free(k);
      return ok;
    }
  }
}
#include "../client/update_package.h"
#include "../client/update_signature.h"

namespace fs = std::filesystem;

struct folder_t {
  fs::path at;
  folder_t() {
    static int number = 0;
    at = fs::temp_directory_path() / ("ecps_test_" + std::to_string(std::random_device{}()) + "_" + std::to_string(number++));
    fs::create_directories(at);
  }
  ~folder_t() { std::error_code ec; fs::remove_all(at, ec); }
  void file(const std::string& name, const std::string& text) { update_package::write_file(at / name, fan::bytes_t(text.begin(), text.end())); }
  std::string read(const std::string& name) { fan::bytes_t b; return update_package::read_file(at / name, b) ? std::string(b.begin(), b.end()) : "(none)"; }
};

TEST("small updates") {
  folder_t before, after, installed, out;
  before.file("ecps_v1.0.exe", "program one");
  before.file("fonts/a.ttf", "same");
  after.file("ecps_v1.1.exe", "program two");
  after.file("fonts/a.ttf", "same");
  after.file("images/new.png", "picture");
  installed.file("my ecps.exe", "program one");
  auto package = update_package::build(before.at, after.at);
  bool fits = update_package::apply(package, installed.at, installed.at / "my ecps.exe", out.at);
  check(fits && out.read("ecps_v1.1.exe") == "program two" && out.read("images/new.png") == "picture", "changed and new files are made");
  check(out.read("fonts/a.ttf") == "(none)", "a file that is the same is not in it");
  installed.file("my ecps.exe", "changed by hand");
  folder_t other;
  check(!update_package::apply(package, installed.at, installed.at / "my ecps.exe", other.at), "another program than it was made for: refused");
  installed.file("my ecps.exe", "program one");
  int took = 0;
  for (std::size_t size = 0; size < package.size(); ++size) {
    folder_t cut;
    took += update_package::apply(fan::bytes_t(package.begin(), package.begin() + size), installed.at, installed.at / "my ecps.exe", cut.at);
  }
  check(took == 0, "cut off anywhere: refused", took);
}

TEST("an update stays in its folder") {
  int left = 0;
  for (std::string path : {"../outside.txt", "a/../../outside.txt", "/tmp/ecps_outside.txt", "", ".."}) {
    folder_t in;
    fs::create_directories(in.at / "out");
    fan::bytes_t p;
    update_package::put_u32(p, update_package::magic);
    update_package::put_u32(p, 1);
    update_package::put_u16(p, (std::uint16_t)path.size());
    p.insert(p.end(), path.begin(), path.end());
    p.push_back(update_package::kind_whole);
    update_package::put_u64(p, 3);
    p.insert(p.end(), {'b', 'a', 'd'});
    left += update_package::apply(p, in.at, in.at / "x.exe", in.at / "out") || fs::exists(in.at / "outside.txt");
  }
  check(left == 0, "paths that lead out of it are refused", left);
}

TEST("signed updates") {
  using namespace update_signature;
  check(is_of_version("ecps_v1.2.80.7z", "1.2.80") && !is_of_version("ecps_v1.2.80.7z", "2.80") && !is_of_version("ecps_v1.2.8.7z", "1.2.80"),
    "a file of another version is not taken");
  check(is_of_version("ecps_update_1.2.79_to_1.2.80.bin", "1.2.80") && !is_of_version("ecps_update_1.2.79_to_1.2.80.bin", "1.2.79"),
    "nor a small update to another one");
  check(!verify({1}, {}, "ecps_v1.2.80.7z", "1.2.80", ""), "without a key nothing counts as signed");
  // made with tools/sign_release.sh and the key of the releases, for a file that says hello
  fan::bytes_t file {'h', 'e', 'l', 'l', 'o', '\n'};
  fan::bytes_t signature {
    0x4d, 0x50, 0x32, 0xea, 0xd1, 0xc5, 0x62, 0xa5, 0xa5, 0xed, 0x5e, 0x3f, 0x8a, 0x72, 0xef, 0xbb,
    0x90, 0xc5, 0x25, 0x8a, 0xb6, 0x7b, 0x95, 0x5c, 0x5a, 0x3e, 0xe0, 0x1b, 0x12, 0x51, 0x42, 0xb1,
    0x42, 0x1d, 0x2f, 0x4c, 0x21, 0x50, 0x99, 0xa2, 0x19, 0x34, 0xb3, 0x6d, 0x83, 0x1a, 0x37, 0x87,
    0x61, 0xfb, 0xf4, 0x0d, 0xf8, 0x8e, 0xb2, 0xbb, 0x82, 0x85, 0xf0, 0x3f, 0xeb, 0x92, 0xb6, 0x05
  };
  const std::string name = "ecps_client_v1.3.15.7z";
  check(verify(file, signature, name, "1.3.15"), "a file signed with the key of the releases is taken");
  check(!verify(file, signature, "ecps_client_v1.3.16.7z", "1.3.16"), "not as another version");
  file[0] = 'j';
  check(!verify(file, signature, name, "1.3.15"), "not once it was changed");
  file[0] = 'h';
  signature[5] ^= 1;
  check(!verify(file, signature, name, "1.3.15"), "nor with another signature");
}
