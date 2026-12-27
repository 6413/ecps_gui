// Part of ecps_gui_t, included inside the struct by gui.h: encode and decode on the GPU or on the CPU.
  // ---- GPU or CPU ---------------------------------------------------------------------------------------------
  // Two simple choices in the settings panel. GPU encoding picks the first video encoder of the graphics card that
  // works (NVIDIA, AMD, or VAAPI on Linux), CPU encoding is x264. GPU decoding uses the card's video decoder when
  // one opens, CPU decoding is libavcodec's own. Which GPU encoders this computer can run is found once: the
  // encoder has to be in the bundled FFmpeg and its driver library has to load

  bool encode_on_gpu = true;
  bool decode_on_gpu = true;
  // the codec shared with: 0 H.264, 1 HEVC, 2 AV1 (codec_config_t's order). A card that can't encode it falls back to
  // H.264 by itself. Viewers find out from the stream which one it is
  int video_codec = 2;
  // colour at full resolution (4:4:4): sharp coloured text, for code and documents. H.264 and HEVC on an NVIDIA card
  bool sharp_text = false;

  // HEVC 4:4:4 at QP 0: no quality knob left, but hundreds of Mbit/s. For a LAN, or a very fast link
  bool lossless = false;

  void apply_lossless();

  void apply_codec_choice();
  bool video_choice_applied = false;
  std::vector<std::string> gpu_encoder_list;
  bool gpu_encoders_found = false;

  const std::vector<std::string>& gpu_encoders();

  // the choices take effect: the encoder and the decoder open again with them
  void apply_encode_choice();

  void apply_decode_choice();

  // the saved choices, before anything is encoded or decoded (both open their codec on first use)
  void apply_video_choice_once();

  // two choices side by side, the chosen one blue. The first can be unusable: dimmed, with the reason on hover
  bool choice_pair(const char* id, bool* first, const char* first_label, const char* second_label,
    bool first_usable, const char* first_unusable_reason);

  static std::string join_names(const std::vector<std::string>& names);

  void render_video_choice();
