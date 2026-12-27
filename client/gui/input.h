// Part of ecps_gui_t, included inside the struct by gui.h: mouse and keyboard to the host.

  void send_host_key(int key, bool state);

  // the host's mouse and keyboard can only be driven while the host's own screen is the one watched
  bool watching_host_of(ecps_backend_t::Protocol_ChannelID_t channel_id) const;

  bool can_control_host();

  // nothing the viewer holds down may stay down on the host
  void release_host_input();

  // double-clicking the stream picture turns full screen on or off. Not while the stream has the mouse, the
  // double click is the host's then
  void double_click_fullscreen();

  // clicking the stream gives it the mouse and keyboard, clicking elsewhere takes them back
  void forward_input();

  void update_input_control();
