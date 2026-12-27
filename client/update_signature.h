#pragma once

// Release downloads signed with a key that is not on GitHub: whoever gets into the account could put up a release of
// their own, and every client that updates would run it. tools/sign_release.sh makes the key and "<file>.sig" next to
// each download.
//
// Signed is a line with the file's name and its SHA-256, not the file alone: the name has the version in it, so an old
// signed release can't be given out as a new one. The name has to be the one this update asks for.
//
// Without a public key here nothing is checked, as before. From the first version that has one every release needs its
// .sig files, those clients take no other

#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>

namespace update_signature {

  // 64 hex digits, "tools/sign_release.sh keygen" prints it
  inline constexpr char public_key[] = "d23ff61a9de65b03d5262f651cb05ab9444c5ef3dc3de28beec720e6720559b5";

  inline constexpr bool enabled = sizeof(public_key) == 65;
  static_assert(enabled || sizeof(public_key) == 1, "the public key is 64 hex digits");

  inline std::string message(const std::string& name, const std::string& sha256_hex) {
    return "ecps update 1\n" + name + "\n" + sha256_hex + "\n";
  }

  inline std::string file_name(const std::string& url) {
    return url.substr(url.find_last_of('/') + 1);
  }

  // "v1.2.80." with the dots, 2.80 is not in it
  inline bool is_of_version(const std::string& name, const std::string& version) {
    return name.find("v" + version + ".") != std::string::npos || name.ends_with("_to_" + version + ".bin");
  }

  inline bool verify(const fan::bytes_t& file, const fan::bytes_t& signature, const std::string& name, const std::string& version,
    const char* key_hex = public_key) {
    namespace crypto = fan::network::crypto;
    std::array<std::uint8_t, 32> key {};
    std::string hex = key_hex;
    if (hex.size() != key.size() * 2 || hex.find_first_not_of("0123456789abcdef") != std::string::npos || !is_of_version(name, version)) {
      return false;
    }
    for (std::size_t i = 0; i < key.size(); ++i) {
      key[i] = (std::uint8_t)std::stoi(hex.substr(i * 2, 2), nullptr, 16);
    }
    std::array<std::uint8_t, 32> digest;
    if (!crypto::sha256(file.data(), file.size(), digest)) {
      return false;
    }
    std::string text = message(name, crypto::to_hex(digest.data(), digest.size()));
    return crypto::ed25519_verify(key, (const std::uint8_t*)text.data(), text.size(), signature.data(), signature.size());
  }
}