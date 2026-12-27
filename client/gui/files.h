// Part of ecps_gui_t, included inside the struct by gui.h: file transfer and drag and drop.

  // ---- secure file transfer ----

  std::string file_peer_name(ecps_backend_t::Protocol_SessionID_t peer);

  void send_file_dialog(ecps_backend_t::Protocol_ChannelID_t channel_id, ecps_backend_t::Protocol_SessionID_t peer);

  void queue_file_action(uint32_t id, ecps_backend_t::Protocol_SessionID_t peer, bool outgoing, int action);

  // ---- drag and drop ----

  fan::window_t::drop_handle_t file_drop_handle;
  std::vector<std::string> dropped_files;
  bool drop_popup_requested = false;

  // dropped files go to the selected channel if we are in it, else to the only one we are in
  bool drop_channel(ecps_backend_t::Protocol_ChannelID_t& out);

  std::vector<ecps_backend_t::session_info_t> drop_peers(ecps_backend_t::Protocol_ChannelID_t channel_id);

  void send_dropped_files(ecps_backend_t::Protocol_ChannelID_t channel_id, ecps_backend_t::Protocol_SessionID_t peer);

  void render_file_drop();

  static std::string file_progress_text(const ecps_backend_t::file_transfer_view_t& v);

  // a modal for the oldest file somebody wants to send us
  // when each incoming offer was first seen (peer << 32 | id)
  std::unordered_map<std::uint64_t, std::chrono::steady_clock::time_point> offer_first_seen;
  void render_file_offers();

  void render_file_transfers();
