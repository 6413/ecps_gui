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

  // For games: the mouse is held, its raw movement and every key go to the host, in full screen. Ctrl+Alt+Z, another
  // window in front or the host turning control off end it
  // full_screen false: the mouse is held and their pointer moved by it, all else stays as it is
  void start_game_mode(bool full_screen = true);
  // the program's own buttons and text fields get none of it meanwhile (ImGuiConfigFlags_NoMouse and _NoKeyboard)
  static constexpr int gui_input_off = (1 << 4) | (1 << 6);
  // its button, only while the one watched lets you control them. False: none drawn
  bool render_game_button(f32_t size, f32_t space_before);

  // clicking the stream gives it the mouse and keyboard, clicking elsewhere takes them back
  void forward_input();
  // a gamepad needs no click: it goes over from its first button on while their computer may be controlled
  void forward_gamepad(bool allowed);
  void update_screen_awake();
  void forward_motion(); // of the mouse, in game mode
  void forward_while_waiting(); // between two frames, some browsers draw only 30 a second
  void forward_early(int key, bool mouse_button, bool down); // the same for a key or a button, in game mode
  void settle_early(); // what was let go or pressed again since
  void update_slow_browser(); // tells a viewer whose browser draws only every second picture of the stream
  void update_host_gamepad(); // the sharer's side

  void update_input_control();

  void update_delay_probe(); // delay_meter.h, while controlling

  // While others may control this computer one key ends it, whatever is in front and whatever they press: moving the
  // mouse away from the switch in the settings would keep it on otherwise
  void update_stop_key();
  void stop_remote_control();
  fan::global_key_t stop_key;
  std::string stop_key_name; // empty: no key could be had
  bool stop_key_wanted = false;
