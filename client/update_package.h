#pragma once

// Update packages: what changed in the client folder from one release to the next, so an update downloads a few
// hundred KB instead of the whole program. make_release.bat makes one from each of the last releases to the new one
// ("ecps.exe --make-update old_dir new_dir out", see ecps.cpp); the updater takes the one made from the version it
// runs and falls back to the full package when there is none or anything in it does not fit.
//
// A file changed since the old release is a patch from its old self (fan::fcs::make_patch, which checks the old file
// before and the result after), a file the old release did not have is the whole file (compressed), a file that is
// the same is left out. The client exe is marked: the installed one keeps its own name (ecps_v1.0.exe), the patch is
// applied to it whatever it is called.
//
// Format: "EUP1", u32 count, then per file: u16 path length, path (relative, '/'), u8 kind, u64 size, data

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace update_package {

  inline constexpr std::uint32_t magic = 0x31505545u; // "EUP1"
  enum kind_e : std::uint8_t { kind_patch = 1, kind_whole = 2, kind_exe_flag = 0x80 };

  inline bool read_file(const std::filesystem::path& path, fan::bytes_t& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
      return false;
    }
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return true;
  }

  inline bool write_file(const std::filesystem::path& path, const fan::bytes_t& data) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary);
    out.write((const char*)data.data(), (std::streamsize)data.size());
    return (bool)out;
  }

  // the client's own exe in a release folder: ecps*.exe
  inline bool is_client_exe(const std::filesystem::path& rel) {
    std::string name = rel.filename().string();
    return rel.parent_path().empty() && rel.extension() == ".exe" && name.rfind("ecps", 0) == 0;
  }

  inline void put_u16(fan::bytes_t& b, std::uint16_t v) { b.push_back(std::uint8_t(v)); b.push_back(std::uint8_t(v >> 8)); }
  inline void put_u32(fan::bytes_t& b, std::uint32_t v) { for (int i = 0; i < 4; ++i) b.push_back(std::uint8_t(v >> (i * 8))); }
  inline void put_u64(fan::bytes_t& b, std::uint64_t v) { for (int i = 0; i < 8; ++i) b.push_back(std::uint8_t(v >> (i * 8))); }
  inline std::uint64_t get(const fan::bytes_t& b, std::size_t& at, int bytes) {
    std::uint64_t v = 0;
    for (int i = 0; i < bytes; ++i) v |= std::uint64_t(b[at + i]) << (i * 8);
    at += bytes;
    return v;
  }

  // the files of a release's client folder, by relative path
  inline std::vector<std::filesystem::path> files_of(const std::filesystem::path& dir) {
    std::vector<std::filesystem::path> out;
    std::error_code ec;
    for (auto it = std::filesystem::recursive_directory_iterator(dir, ec); it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
      if (it->is_regular_file(ec)) {
        out.push_back(std::filesystem::relative(it->path(), dir, ec));
      }
    }
    return out;
  }

  // what changed from old_dir to new_dir (both a release's client folder). Empty when it can't be made
  inline fan::bytes_t build(const std::filesystem::path& old_dir, const std::filesystem::path& new_dir) {
    // the old exe has its version in its name: found by being the client exe, not by name
    std::filesystem::path old_exe;
    for (const auto& rel : files_of(old_dir)) {
      if (is_client_exe(rel)) {
        old_exe = rel;
      }
    }
    fan::bytes_t out;
    put_u32(out, magic);
    std::size_t count_at = out.size();
    put_u32(out, 0);
    std::uint32_t count = 0;
    for (const auto& rel : files_of(new_dir)) {
      fan::bytes_t new_data;
      if (!read_file(new_dir / rel, new_data)) {
        return {};
      }
      bool exe = is_client_exe(rel);
      std::filesystem::path old_rel = exe ? old_exe : rel;
      fan::bytes_t old_data;
      bool had = !old_rel.empty() && read_file(old_dir / old_rel, old_data);
      if (had && old_data == new_data) {
        continue;
      }
      // a file the old release had: a patch (never bigger than the whole file compressed, the old one is only extra
      // history to refer to). A new file: the whole file
      std::uint8_t kind;
      fan::bytes_t data;
      if (had) {
        data = fan::fcs::make_patch(old_data, new_data);
        auto check = fan::fcs::apply_patch(old_data, data);
        if (!check || *check != new_data) {
          return {};
        }
        kind = kind_patch;
      }
      else {
        data = fan::fcs::compress({fan::io::file_buffer_t{rel.filename().string(), new_data}});
        kind = kind_whole;
      }
      if (exe) {
        kind |= kind_exe_flag;
      }
      std::string path = rel.generic_string();
      put_u16(out, (std::uint16_t)path.size());
      out.insert(out.end(), path.begin(), path.end());
      out.push_back(kind);
      put_u64(out, data.size());
      out.insert(out.end(), data.begin(), data.end());
      ++count;
    }
    for (int i = 0; i < 4; ++i) out[count_at + i] = std::uint8_t(count >> (i * 8));
    return out;
  }

  // writes the changed files into out_dir as they are in the new release (the exe under its new name), from the
  // installed folder dir and its exe. False when the package is broken or a patch does not fit an installed file
  // (changed by hand, another version): then nothing in out_dir is to be used
  inline bool apply(const fan::bytes_t& package, const std::filesystem::path& dir, const std::filesystem::path& installed_exe,
    const std::filesystem::path& out_dir) {
    if (package.size() < 8) {
      return false;
    }
    std::size_t at = 0;
    if (get(package, at, 4) != magic) {
      return false;
    }
    std::uint32_t count = (std::uint32_t)get(package, at, 4);
    for (std::uint32_t i = 0; i < count; ++i) {
      if (at + 2 > package.size()) {
        return false;
      }
      std::size_t path_size = (std::size_t)get(package, at, 2);
      if (at + path_size + 9 > package.size()) {
        return false;
      }
      std::string path(package.begin() + at, package.begin() + at + path_size);
      at += path_size;
      std::uint8_t kind = package[at++];
      std::uint64_t size = get(package, at, 8);
      if (size > package.size() - at) {
        return false;
      }
      fan::bytes_t data(package.begin() + at, package.begin() + at + size);
      at += size;
      std::filesystem::path rel = std::filesystem::path(path).lexically_normal();
      // has_root_path: on Windows "\\x" and "c:x" are not absolute, but dir / rel leaves the folder with them
      if (rel.empty() || rel.has_root_path() || *rel.begin() == "..") {
        return false;
      }
      fan::bytes_t result;
      if ((kind & ~kind_exe_flag) == kind_patch) {
        fan::bytes_t old_data;
        std::filesystem::path old_path = (kind & kind_exe_flag) ? installed_exe : dir / rel;
        if (!read_file(old_path, old_data)) {
          return false;
        }
        auto patched = fan::fcs::apply_patch(old_data, data);
        if (!patched) {
          return false;
        }
        result = std::move(*patched);
      }
      else if ((kind & ~kind_exe_flag) == kind_whole) {
        try {
          auto files = fan::fcs::decompress(data);
          if (files.size() != 1) {
            return false;
          }
          result = std::move(files[0].data);
        }
        catch (...) {
          return false;
        }
      }
      else {
        return false;
      }
      if (!write_file(out_dir / rel, result)) {
        return false;
      }
    }
    return at == package.size();
  }

} // namespace update_package
