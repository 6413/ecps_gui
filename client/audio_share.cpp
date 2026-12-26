// Audio share implementation, out of line.
#include "gui_std.h" // precompiled, first
#define ECPS_CORE_ONLY
#include "app_state.h"

void audio_share_t::update(bool share, bool play, f32_t volume, const capture_options_t& options, bool early_share, bool early_play) {
    bool sends = share && ecps_backend.is_streaming_to_any_channel();
    send_enabled.store(sends, std::memory_order_relaxed);
    bool want_capture = sends || (share && early_share);
    bool source_changed = options.device_id != capture_options.device_id || options.exclude_discord != capture_options.exclude_discord ||
      options.exclude_self != capture_options.exclude_self ||
      options.only_pid != capture_options.only_pid;
    if (capture.is_running() && (source_changed || discord_changed(options))) {
      capture.stop();
      capture_failed = false;
    }
    capture_options = options;
    capture.set_gain(options.gain);
    if (want_capture && !capture.is_running() && !capture_failed) {
      encoder_bitrate = bitrate.load(std::memory_order_relaxed);
      capture_failed = !encoder.open(encoder_bitrate) || !capture.start([this](const f32_t* pcm, std::uint32_t) { encode(pcm); }, options);
      exclude_failed = options.exclude_discord && !capture_failed && !capture.get_error().empty();
      if (capture_failed || exclude_failed) {
        fan::print("audio sharing:", capture.get_error());
      }
    }
    else if (!want_capture && capture.is_running()) {
      capture.stop();
    }
    capture_failed = capture_failed && share;

    bool want_play = play && ecps_backend.is_viewing_any_channel();
    play_enabled.store(want_play, std::memory_order_relaxed);
    bool open_player = want_play || early_play;
    if (open_player && !player.is_running() && !player_failed) {
      player_failed = !player.start();
      if (player_failed) {
        fan::print("audio playback failed to start");
      }
    }
    else if (!open_player && player.is_running()) {
      player.stop();
      receiving = false;
    }
    player_failed = player_failed && play;
    player.set_volume(volume);
  }

bool audio_share_t::discord_changed(const capture_options_t& options) {
    if (!options.exclude_discord || exclude_failed || !fan::audio::loopback_capture_t::can_exclude_processes()) {
      return false;
    }
    auto now = std::chrono::steady_clock::now();
    if (now - last_discord_check < std::chrono::seconds(3)) {
      return false;
    }
    last_discord_check = now;
    std::uint32_t pid = fan::audio::loopback_capture_t::find_discord_pid();
    return pid != 0 && pid != capture.get_excluded_pid();
  }

void audio_share_t::encode(const f32_t* pcm) {
    if (!send_enabled.load(std::memory_order_relaxed)) {
      return; // opened early, not sharing yet
    }
    if (std::int32_t wanted = bitrate.load(std::memory_order_relaxed); wanted != encoder_bitrate) {
      encoder.set_bitrate(wanted);
      encoder_bitrate = wanted;
    }
    std::vector<std::uint8_t> packet(sizeof(header_t) + fan::audio::stream_max_packet);
    ((header_t*)packet.data())->Sequence = send_sequence++;
    // sent as recorded: the listener levels it (on_packet) if they want it. Leveled here too, a quiet passage was
    // raised twice and its background noise with it, heard as hiss
    std::int32_t size = encoder.encode(pcm, packet.data() + sizeof(header_t), fan::audio::stream_max_packet);
    if (size <= 0) {
      return;
    }
    packet.resize(sizeof(header_t) + size);
    std::lock_guard<std::mutex> lock(outgoing_mutex);
    if (outgoing.size() < max_outgoing) {
      outgoing.push_back(std::move(packet));
    }
  }

fan::event::task_t audio_share_t::send_pending() {
    std::vector<std::vector<std::uint8_t>> packets;
    {
      std::lock_guard<std::mutex> lock(outgoing_mutex);
      packets.swap(outgoing);
    }
    for (const auto& packet : packets) {
      co_await ecps_backend.write_audio(packet);
    }
  }

void audio_share_t::on_packet(const std::uint8_t* data, std::uintptr_t size) {
    if (!play_enabled.load(std::memory_order_relaxed) || (!decoder.state && !decoder.open())) {
      return;
    }
    std::uint16_t sequence = ((const header_t*)data)->Sequence;
    std::int16_t gap = (std::int16_t)(sequence - expected_sequence);
    if (receiving && gap < 0 && gap > -max_late) {
      return;
    }
    std::array<f32_t, fan::audio::stream_frame_size * fan::audio::stream_channels> pcm;
    bool level = leveling.load(std::memory_order_relaxed);
    if (!receiving) {
      leveler.reset();
    }
    for (std::int16_t i = 0; receiving && i < std::min<std::int16_t>(gap, max_concealed); ++i) {
      if (std::int32_t frames = decoder.conceal(pcm.data()); frames > 0) {
        if (level) {
          leveler.apply(pcm.data(), frames);
        }
        player.push(pcm.data(), frames);
      }
    }
    receiving = true;
    expected_sequence = sequence + 1;
    std::int32_t frames = decoder.decode(data + sizeof(header_t), (std::int32_t)(size - sizeof(header_t)), pcm.data());
    if (frames > 0) {
      if (level) {
        leveler.apply(pcm.data(), frames);
      }
      player.push(pcm.data(), frames);
    }
  }
