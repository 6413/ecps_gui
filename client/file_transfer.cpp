// Files sent between users (file_transfer.h)
#include "gui_std.h" // precompiled, first
#include "ecps_system.h"
#include "ecps_core.h"

// ---- file_transfer.h

bool ecps_backend_t::file_is_picture(const std::string& name, uint64_t size) {
  if (size > file_picture_max) {
    return false;
  }
  std::string extension = std::filesystem::path(name).extension().string();
  for (auto& c : extension) {
    c = (char)std::tolower((unsigned char)c);
  }
  return extension == ".png" || extension == ".jpg" || extension == ".jpeg" || extension == ".gif" ||
    extension == ".bmp" || extension == ".webp" || extension == ".tga";
}

uint64_t ecps_backend_t::file_transfer_rate(bool picture) {
  uint64_t rate = file_rate_idle;
  if (is_streaming_to_any_channel()) {
    rate = file_rate_streaming;
  }
  else if (voice_joined.load(std::memory_order_relaxed) || is_viewing_any_channel()) {
    rate = file_rate_call;
  }
  return picture ? std::min(rate * file_picture_boost, file_rate_idle) : rate;
}

bool ecps_backend_t::file_state_finished(file_transfer_t::state_e s) {
  return s == file_transfer_t::state_e::done || s == file_transfer_t::state_e::declined ||
    s == file_transfer_t::state_e::cancelled || s == file_transfer_t::state_e::failed;
}

std::string ecps_backend_t::file_utf8(const std::filesystem::path& p) {
  auto s = p.u8string();
  return std::string(reinterpret_cast<const char*>(s.data()), s.size());
}

std::string ecps_backend_t::file_sanitize_name(std::string name) {
  auto cut = name.find_last_of("/\\");
  if (cut != std::string::npos) {
    name = name.substr(cut + 1);
  }
  std::string out;
  for (unsigned char c : name) {
    if (c < 32 || c == '<' || c == '>' || c == ':' || c == '"' || c == '|' || c == '?' || c == '*') {
      c = '_';
    }
    out.push_back((char)c);
  }
  while (!out.empty() && (out.back() == '.' || out.back() == ' ')) {
    out.pop_back();
  }
  if (out.empty()) {
    out = "file";
  }
  std::string stem = out.substr(0, out.find('.'));
  for (auto& c : stem) {
    c = (char)std::toupper((unsigned char)c);
  }
  static const char* reserved[] = { "CON", "PRN", "AUX", "NUL",
    "COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7", "COM8", "COM9",
    "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9" };
  for (auto r : reserved) {
    if (stem == r) {
      out = "_" + out;
      break;
    }
  }
  return out;
}

std::string ecps_backend_t::file_format_bytes(uint64_t bytes) {
  static const char* units[] = { "B", "KB", "MB", "GB", "TB", "PB", "EB" };
  double v = (double)bytes;
  int u = 0;
  while (v >= 1024.0 && u < 6) {
    v /= 1024.0;
    ++u;
  }
  char buf[32];
  std::snprintf(buf, sizeof(buf), u ? "%.2f %s" : "%.0f %s", v, units[u]);
  return buf;
}

void ecps_backend_t::file_make_aad(uint8_t (&aad)[14], uint32_t id, uint64_t index, uint16_t size) {
  std::memcpy(aad, &id, 4);
  std::memcpy(aad + 4, &index, 8);
  std::memcpy(aad + 12, &size, 2);
}

auto ecps_backend_t::find_file_transfer(uint32_t id, Protocol_SessionID_t peer, bool outgoing) -> std::shared_ptr<file_transfer_t> {
  std::lock_guard<std::mutex> lock(file_mutex);
  for (auto& t : file_transfers) {
    if (t->id == id && t->peer.i == peer.i && t->outgoing == outgoing) {
      return t;
    }
  }
  return {};
}

void ecps_backend_t::set_file_state(const std::shared_ptr<file_transfer_t>& t, file_transfer_t::state_e s, std::string text) {
  std::lock_guard<std::mutex> lock(file_mutex);
  t->status = std::move(text);
  t->state = s;
}

void ecps_backend_t::close_file_transfer(const std::shared_ptr<file_transfer_t>& t, bool remove_partial) {
  if (t->in.is_open()) {
    t->in.close();
  }
  if (t->out.is_open()) {
    t->out.close();
  }
  if (remove_partial && !t->part_path.empty()) {
    std::error_code ec;
    std::filesystem::remove(file_fs_path(t->part_path), ec);
  }
  fan::network::crypto::cleanse(t->eph_private.data(), t->eph_private.size());
  fan::network::crypto::cleanse(t->key.data(), t->key.size());
}

void ecps_backend_t::end_file_transfer(const std::shared_ptr<file_transfer_t>& t, file_transfer_t::state_e s, std::string text) {
  close_file_transfer(t, !t->outgoing);
  set_file_state(t, s, std::move(text));
}

void ecps_backend_t::fail_active_file_transfers(const char* reason) {
  std::vector<std::shared_ptr<file_transfer_t>> active;
  {
    std::lock_guard<std::mutex> lock(file_mutex);
    for (auto& t : file_transfers) {
      if (!file_state_finished(t->state)) {
        active.push_back(t);
      }
    }
  }
  for (auto& t : active) {
    end_file_transfer(t, file_transfer_t::state_e::failed, reason);
  }
}

auto ecps_backend_t::file_transfer_views() -> std::vector<file_transfer_view_t> {
  std::lock_guard<std::mutex> lock(file_mutex);
  std::vector<file_transfer_view_t> views;
  views.reserve(file_transfers.size());
  for (auto& t : file_transfers) {
    views.push_back({ t->id, t->outgoing, t->channel_id, t->peer, t->name, t->path, t->status,
      t->verification, t->size, t->transferred.load(), t->state.load() });
  }
  return views;
}

void ecps_backend_t::clear_finished_file_transfers() {
  std::lock_guard<std::mutex> lock(file_mutex);
  std::erase_if(file_transfers, [](const auto& t) { return file_state_finished(t->state); });
}

bool ecps_backend_t::derive_file_key(file_transfer_t& t) {
  using namespace fan::network::crypto;
  const x25519_key_t& sender_public = t.outgoing ? t.eph_public : t.peer_public;
  const x25519_key_t& receiver_public = t.outgoing ? t.peer_public : t.eph_public;

  uint8_t dh[32];
  if (!x25519(t.eph_private, t.peer_public, dh)) {
    return false;
  }
  std::vector<uint8_t> salt;
  salt.insert(salt.end(), sender_public.begin(), sender_public.end());
  salt.insert(salt.end(), receiver_public.begin(), receiver_public.end());
  salt.insert(salt.end(), (uint8_t*)&t.id, (uint8_t*)&t.id + sizeof(t.id));
  salt.insert(salt.end(), (uint8_t*)&t.size, (uint8_t*)&t.size + sizeof(t.size));
  salt.insert(salt.end(), t.name_field.begin(), t.name_field.end());

  uint8_t okm[36];
  bool ok = hkdf(dh, sizeof(dh), salt.data(), salt.size(), Protocol::FileCryptoContext, okm, sizeof(okm));
  cleanse(dh, sizeof(dh));
  if (!ok) {
    return false;
  }
  std::memcpy(t.key.data(), okm, 32);
  uint32_t code;
  std::memcpy(&code, okm + 32, 4);
  cleanse(okm, sizeof(okm));
  code %= 1000000;
  char buf[16];
  std::snprintf(buf, sizeof(buf), "%03u %03u", code / 1000, code % 1000);
  t.verification = buf;
  cleanse(t.eph_private.data(), t.eph_private.size());
  return true;
}

void ecps_backend_t::on_file_response(const Protocol_S2C_t::Channel_File_Response_t& m) {
  auto t = find_file_transfer(m.TransferID, m.Peer, true);
  if (!t || t->state != file_transfer_t::state_e::waiting) {
    return;
  }
  if (!m.Accepted) {
    end_file_transfer(t, file_transfer_t::state_e::declined, "declined by the receiver");
    return;
  }
  std::memcpy(t->peer_public.data(), m.EphemeralPublic, t->peer_public.size());
  {
    std::lock_guard<std::mutex> lock(file_mutex);
    if (!derive_file_key(*t)) {
      t->status = "key exchange failed";
      t->state = file_transfer_t::state_e::failed;
    }
    else {
      t->status = "sending";
      t->state = file_transfer_t::state_e::transferring;
    }
  }
  if (t->state == file_transfer_t::state_e::transferring) {
    t->send_task = file_send_loop(t);
  }
  else {
    close_file_transfer(t, false);
  }
}

void ecps_backend_t::on_file_ack(const Protocol_S2C_t::Channel_File_Ack_t& m) {
  auto t = find_file_transfer(m.TransferID, m.Peer, true);
  if (!t || t->state != file_transfer_t::state_e::transferring) {
    return;
  }
  t->acked = std::max(t->acked, std::min<uint64_t>(m.Received, t->next_index));
  if (t->acked >= t->total_chunks) {
    end_file_transfer(t, file_transfer_t::state_e::done, "sent");
  }
}

std::filesystem::path ecps_backend_t::file_unique_path(const std::filesystem::path& dir, const std::string& name) {
  auto base = file_fs_path(name);
  auto candidate = dir / base;
  std::error_code ec;
  for (int i = 1; std::filesystem::exists(candidate, ec) || std::filesystem::exists(file_fs_path(file_utf8(candidate) + ".part"), ec); ++i) {
    candidate = dir / file_fs_path(file_utf8(base.stem()) + " (" + std::to_string(i) + ")" + file_utf8(base.extension()));
  }
  return candidate;
}

void ecps_backend_t::on_file_cancel(const Protocol_S2C_t::Channel_File_Cancel_t& m) {
  // the id alone can't tell the direction, but one side can't be both for the same peer and id
  for (bool outgoing : { true, false }) {
    auto t = find_file_transfer(m.TransferID, m.Peer, outgoing);
    if (t && !file_state_finished(t->state)) {
      end_file_transfer(t, file_transfer_t::state_e::cancelled, "cancelled by the other side");
    }
  }
}