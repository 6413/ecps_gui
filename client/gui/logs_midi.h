// Part of ecps_gui_t, included inside the struct by gui.h: the logs and MIDI tabs.

  // ---- log sharing on or off, per server ------------------------------------------------------------------------
  // config.json "log_servers": {"ip:port": true}. Set again on each connect, off for a server it was never turned on for
  void save_server_logs(bool allow);

  // from the update loop: the first time a server is connected (and after switching servers), its saved choice
  void update_server_logs();
  std::string logs_applied_server;

  void render_logs_tab();

  // any channel we are in but don't host
  bool is_in_other_channel() const;

  // a host we are connected to lets MIDI in, no stream needed
  bool can_midi_host() const;

  // the MIDI tab is shown only when MIDI is in use here: a keyboard on this computer, sending or letting viewers
  // play, or someone in the channel playing. The keyboards are looked for in the background meanwhile
  bool midi_tab_wanted(ecps_backend_t::Protocol_ChannelID_t channel_id);

  void render_midi_tab();

  // the host's keyboard goes to everyone in the channels it hosts, streaming or not
  void send_viewers_midi(std::uint8_t status, std::uint8_t data1, std::uint8_t data2);

  // one keyboard feeds both directions: to the host while it allows MIDI, to the viewers of our channel.
  // when a direction ends nothing may keep ringing on the other side
  void update_midi_forward();
