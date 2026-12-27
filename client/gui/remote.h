// Part of ecps_gui_t, included inside the struct by gui.h: what goes to the host: pointer, buttons, MIDI, and the piano.

  void queue_host_input(int command, auto rest) {
    backend_queue([command, rest]() -> fan::event::task_t {
      for (const auto& channel : ecps_backend.channel_info) {
        if (channel.is_viewing) {
          auto packet = rest;
          packet.ChannelID = channel.channel_id;
          packet.ChannelSessionID = channel.session_id;
          (void)co_await ecps_expected(ecps_backend.tcp_write(command, &packet, sizeof(packet)));
          break;
        }
      }
    });
  }

  void send_host_position(const fan::vec2si& position);

  void send_host_button(std::uint8_t button, bool state, const fan::vec2si& position);

  void send_host_midi(std::uint8_t status, std::uint8_t data1, std::uint8_t data2);

  // the keys of our own keyboard, for the piano in the MIDI tab
  void track_local_note(std::uint8_t status, std::uint8_t data1, std::uint8_t data2);

  static constexpr std::uint32_t midi_col(std::uint32_t r, std::uint32_t g, std::uint32_t b, std::uint32_t a) {
    return (a << 24) | (b << 16) | (g << 8) | r;
  }

  // 88 keys A0..C8: ours light up blue, the ones playing here from the other side orange
  void render_midi_piano();
