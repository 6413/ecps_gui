// Part of ecps_gui_t, included inside the struct by gui.h: the channel's chat.
// Text goes to everyone in the channel through the server, which keeps the last messages for those who join later.
// Files (the attach button, pasted files, files dropped while the chat is open, and text too long for a message)
// go to everyone in the channel as file offers, and a line in the chat says so

  std::string chat_input;
  std::uint64_t chat_seen_revision = 0;
  // scrolled up to read: new messages don't pull the log down, they're counted on a button that does
  int chat_new_below = 0;
  std::uint32_t chat_newest_id = 0;
  bool chat_jump_latest = false;
  std::uint32_t chat_seen_channel = (std::uint32_t)-1;
  bool chat_input_active = false;
  bool chat_focus_input = false;
  // a letter typed with no text field in use opens the chat and is the first of the message
  void type_into_chat();

  // ---- emojis: a picker beside the input, and :shortcodes: turned into emojis when a message is sent ------------
  std::vector<std::uint32_t> recent_emojis;   // newest first, kept in config.json
  bool recent_emojis_loaded = false;
  static std::string utf8_of_codepoint(std::uint32_t c);
  // the names that work as :name:
  static const std::vector<std::pair<const char*, std::uint32_t>>& emoji_shortcodes();
  // :fire: becomes the emoji, a name that isn't known stays as it was typed
  static std::string chat_expand_shortcodes(const std::string& text);
  void render_emoji_picker();
  std::chrono::steady_clock::time_point chat_tab_seen_at{};
  // files dropped on the window while the chat was showing, sent by the next frame of the chat
  std::vector<std::string> chat_dropped_files;
  // files chosen to send, shown above the input until Enter or Send
  std::vector<std::string> chat_pending_files;
  // config "picture_compress" / "picture_quality": pictures sent from the chat go as WebP at that quality (1-100),
  // or as they are. Made smaller off the render thread, sent when done (chat_send_compressed_done)
  bool picture_compress = false;
  int picture_quality = 98;
  // config "picture_compress_asked": the first picture sent asks whether to compress, the answer is kept. The
  // pictures wait in picture_ask_* until it is answered
  bool picture_compress_asked = false;
  bool picture_ask_requested = false;
  ecps_backend_t::Protocol_ChannelID_t picture_ask_channel{};
  std::vector<std::string> picture_ask_paths;
  void render_picture_compress_ask();
  struct compressed_send_t {
    ecps_backend_t::Protocol_ChannelID_t channel_id;
    std::string path;
  };
  std::mutex compressed_mutex;
  std::vector<compressed_send_t> compressed_done;
  // what a typed /command said back (a bad path, an unknown command), shown above the input until the next send
  std::string chat_command_note;
  static constexpr f32_t chat_pending_height = 72.f;

  // longer text than this goes as a .txt file, a message holds Protocol::ChatTextMax bytes
  static constexpr std::size_t chat_inline_max = 1000;

  // Text is wrapped here (chat_wrap) and drawn line by line, every line kept with where it is, so a mark can run
  // across lines and messages like on a web page
  struct chat_wrapped_t {
    f32_t width = -1.f;
    std::uint32_t fonts = 0; // gui::fonts_generation then: a letter is as wide as its font has it
    std::string source;
    std::string shown;
    std::vector<std::size_t> soft_breaks; // positions in shown of the line breaks added here
    std::size_t lines = 1;
  };
  std::unordered_map<std::string, chat_wrapped_t> chat_wrap_cache;

  bool chat_url_clicked = false;
  // the link under the mouse (all its lines light up), and when it was last under it
  std::string chat_link_hovered;
  std::chrono::steady_clock::time_point chat_link_hovered_at;

  // http(s):// and www. links in a line of chat, up to the first space or bracket
  static bool chat_link_at(const std::string& s, std::size_t at, std::size_t& end);

  static std::string chat_link_url(const std::string& text) {
    return text.rfind("www.", 0) == 0 ? "https://" + text : text;
  }

  static void chat_wrap(chat_wrapped_t& wrapped, const std::string& text, f32_t width);

  // ---- marking with the mouse: a press in the log starts a mark, dragging moves its end, Ctrl+C or a right click
  // copies it. Names, code blocks and pictures are marked whole or not at all
  struct chat_line_t {
    std::uint64_t key = 0; // the message's id and the line's number in it: finds the line again next frame
    std::uint32_t message_id = 0;
    fan::vec2 min = 0;
    fan::vec2 max = 0;
    std::string text;
    std::string after; // what follows it when copied: a line break, or nothing after a line that was only wrapped
    bool whole = false;
  };
  std::vector<chat_line_t> chat_lines;
  // the pictures' column at the left of the log, the names and words start after it
  static f32_t chat_avatar_size() { return std::round(gui::get_text_line_height() * 1.6f); }
  static f32_t chat_text_indent() { return chat_avatar_size() + std::round(gui::get_font_size() * 0.5f); }
  // ---- replies and pins go as ordinary messages with a tag in front, so a server or client without them still
  // shows readable text: "[reply #12 name] first words" on the line before a reply, "[pin #12] first words", "[unpin #12]"
  struct chat_tag_t {
    enum kind_e { none, reply, pin, unpin };
    kind_e kind = none;
    std::uint32_t id = 0;
    std::string name;  // reply: whose message it answers
    std::string quote; // the first words of that message
    std::string body;  // what is shown as the message itself
  };
  static chat_tag_t chat_parse_tag(const std::string& text);
  // the first words of a message on one line, for a reply or a pin
  static std::string chat_snippet(const std::string& text, std::size_t max = 60);
  // the pinned messages of a channel, oldest pin first, with the words the pin carried for one no longer here
  struct chat_pin_t {
    std::uint32_t id = 0;
    std::string quote;
  };
  static std::vector<chat_pin_t> chat_pins(const std::vector<ecps_backend_t::chat_message_t>& messages);
  // replying: the message answered, shown above the input until sent or dropped
  // editing one of your own messages: the input holds its words, Send changes the message instead of sending a new one
  std::uint32_t chat_edit_id = 0;
  std::uint32_t chat_edit_channel = (std::uint32_t)-1;
  std::string chat_edit_prefix;
  std::uint32_t chat_reply_id = 0;
  // Reply picked in a picture's right-click menu: started by the message loop, which has the message
  std::uint32_t chat_reply_request = 0;
  std::uint32_t chat_reply_channel = (std::uint32_t)-1;
  std::string chat_reply_name;
  std::string chat_reply_quote;
  // a message to scroll to (a reply's quote or a pin clicked) and the one shown lit for a moment after
  std::uint32_t chat_jump_id = 0;
  bool chat_jump_retried = false;
  std::uint32_t chat_flash_id = 0;
  std::chrono::steady_clock::time_point chat_flash_at{};
  // the message under the mouse last frame: its Reply and Pin buttons are drawn this frame
  std::uint32_t chat_hover_id = 0;
  // the message the right click menu is for, and the words marked when it was opened
  std::uint32_t chat_menu_id = 0;
  std::string chat_menu_selection;

  // ---- translating messages -----------------------------------------------------------------------------------
  // Off by default: every message shows exactly as it was written. A right click on one has Translate this
  // message, and after that ECPS offers to always translate what that person writes. The original always stays in
  // the log; the translation is drawn under it. Only the messages that are translated are sent to the backend.
  enum chat_translation_backend_e {
    chat_translation_backend_google = 0,
    chat_translation_backend_lingva,
    chat_translation_backend_mymemory,
    chat_translation_backend_dummy,
    chat_translation_backend_count
  };
  static const char* chat_translation_backend_name(int backend);

  struct chat_translation_language_t {
    const char* code;
    const char* name;
  };
  static const std::vector<chat_translation_language_t>& chat_translation_languages();
  static std::string chat_translation_language_name(const std::string& code);
  static std::string chat_translation_system_language();
  // names are what the suggestion says, the key is what is saved and compared
  static std::string chat_translation_user_key(const std::string& name);

  struct chat_translation_entry_t {
    bool pending = false;   // in the queue, or a request is on its way
    bool in_flight = false;
    bool manual = false;    // asked for by a right click: show a line while it waits, and errors
    bool hidden = false;    // Show original in the right-click menu
    std::string text;
    std::string translated;
    std::string detected;
    std::string error;
    int backend = 0;
    std::string source;
    std::string target;
    std::chrono::steady_clock::time_point created{};
  };
  struct chat_translation_view_t {
    bool found = false;
    bool pending = false;
    bool manual = false;
    bool hidden = false;
    std::string translated;
    std::string detected;
    std::string error;
  };
  struct chat_translation_fetched_t {
    std::string text;
    std::string detected;
    std::string error;
  };

  mutable std::mutex chat_translation_mutex;
  std::unordered_map<std::string, chat_translation_entry_t> chat_translation_entries;
  // keys waiting for a request; the gui fills it, two at a time go out so a busy channel doesn't open a hundred
  std::deque<std::string> chat_translation_queue;
  std::atomic<int> chat_translation_inflight{0};
  bool chat_translation_loaded = false;
  int chat_translation_backend = chat_translation_backend_google;
  std::string chat_translation_source = "auto";
  std::string chat_translation_target;
  std::string chat_translation_lingva_url = "https://lingva.ml";
  bool chat_translation_auto_all = false;
  std::unordered_set<std::string> chat_translation_users;
  std::unordered_map<std::string, std::string> chat_translation_user_labels;
  std::unordered_set<std::string> chat_translation_declined;
  // when always-translate was turned on for a person, so opening a long history doesn't ask for every old message
  std::unordered_map<std::string, std::int64_t> chat_translation_user_since;
  std::int64_t chat_translation_auto_since = 0;
  std::string chat_translate_suggest_name;
  std::string chat_translate_suggest_user;
  bool chat_translate_suggest_requested = false;

  static fan::event::runv_t<chat_translation_fetched_t> chat_translation_fetch(std::string text, int backend,
    std::string source, std::string target, std::string lingva_url);
  void chat_translation_load();
  void chat_translation_save();
  void chat_translation_pump();
  bool chat_translation_auto_for(const ecps_backend_t::chat_message_t& message) const;
  std::string chat_translation_key(const ecps_backend_t::Protocol_ChannelID_t& channel_id,
    const ecps_backend_t::chat_message_t& message, const std::string& text) const;
  void chat_translation_ensure(const ecps_backend_t::Protocol_ChannelID_t& channel_id,
    const ecps_backend_t::chat_message_t& message, const std::string& text, bool manual, bool force = false);
  chat_translation_view_t chat_translation_view(const ecps_backend_t::Protocol_ChannelID_t& channel_id,
    const ecps_backend_t::chat_message_t& message, const std::string& text);
  void render_chat_translation(const ecps_backend_t::Protocol_ChannelID_t& channel_id,
    const ecps_backend_t::chat_message_t& message, const std::string& text);
  void render_chat_translation_suggest();
  void render_chat_settings_tab();

  // ---- profiles: a picture and a bio per user (ecps_backend profiles), shown by the chat and the user list ----
  struct profile_picture_t {
    std::uint32_t revision = 0;
    bool has = false;
    fan::graphics::image_t image;
    int side = 0;
    // the same picture at half the size, a quarter and so on: a big one drawn small straight away looks jagged
    std::vector<fan::graphics::image_t> smaller;
    // the smallest one that still has every pixel for this size
    fan::graphics::image_t& at_size(f32_t size);
  };
  std::unordered_map<std::uint32_t, profile_picture_t> profile_pictures;
  // this user's own: what the settings show, saved as profile.webp and profile_bio in the config
  std::vector<std::uint8_t> own_profile_picture;
  profile_picture_t own_profile_preview;
  std::string profile_bio_input;
  std::string profile_status;
  // a picture picked in the file dialog, whose callback runs on another thread
  std::mutex profile_pick_mutex;
  std::string profile_picked;
  // the card opened by clicking a name or a picture
  bool profile_view_request = false;
  std::uint32_t profile_view_id = 0;
  std::uint32_t profile_view_session = 0;
  bool profile_view_by_session = false;
  // our own profile: shown from the settings, the server may not have it yet
  bool profile_view_own = false;
  std::string profile_view_name;
  static constexpr const char* profile_picture_path = "profile.webp";
  void load_own_profile();
  // the picture and this bio, kept on disk and sent
  void save_own_profile(const std::string& bio);
  // the bio kept, not one still being typed
  std::string saved_profile_bio() const;
  void profile_picture_load(profile_picture_t& picture, const std::vector<std::uint8_t>& webp);
  profile_picture_t* profile_picture(std::uint32_t profile_id);
  // a round picture, or the first letter of the name on a colour of its own; true when clicked
  // own: our own picture, the one picked in the settings, shown at once without waiting for the server
  bool render_avatar(const std::string& id, std::uint32_t profile_id, const std::string& name, f32_t size, bool own = false);
  // only the picture, or the first letter, nothing to click
  void draw_avatar(gui::draw_list_t* list, fan::vec2 at, std::uint32_t profile_id, const std::string& name, f32_t size, bool own);
  void open_profile(std::uint32_t profile_id, std::uint32_t session, bool by_session, const std::string& name, bool own = false);
  void render_profile_window();
  void render_profile_settings_tab();
  bool profile_pick_picture(const std::string& path);
  // a picture just picked, before it is used: dragged to move it and the wheel to zoom, the circle is what is kept
  struct profile_crop_t {
    bool active = false;
    std::vector<std::uint8_t> rgba;
    int width = 0;
    int height = 0;
    profile_picture_t texture;
    f32_t zoom = 1.f;
    fan::vec2 center = fan::vec2(0.5f, 0.5f);
  };
  profile_crop_t profile_crop;
  // the part of the picture kept: its side and top left corner, in pixels
  void profile_crop_square(f32_t& side, fan::vec2& corner) const;
  void render_profile_crop();
  bool profile_crop_apply();

  void chat_translation_offer_always(const std::string& name);

  void chat_send_pin(ecps_backend_t::Protocol_ChannelID_t channel_id, std::uint32_t id, const std::string& text, bool pin);


  void render_chat_pins(ecps_backend_t::Protocol_ChannelID_t channel_id, const std::vector<ecps_backend_t::chat_message_t>& messages);


  // a reply's quote above its text: who it answers and their first words, a click goes to the message
  void render_chat_reply_quote(const chat_tag_t& tag);


  // The buttons of the message under the mouse: a small bar with icons at its upper right, over a plate so the words
  // under it don't show through. Drawn before the message so its lines follow as usual. Reply and pin for all,
  // edit for your own, delete for your own and, in your channel, anyone's
  void render_chat_message_buttons(ecps_backend_t::Protocol_ChannelID_t channel_id, const ecps_backend_t::chat_message_t& message,
    const chat_tag_t& tag, bool pinned, fan::vec2 back);


  void render_chat_message_menu(ecps_backend_t::Protocol_ChannelID_t channel_id, const std::vector<ecps_backend_t::chat_message_t>& messages,
    const std::vector<chat_pin_t>& pins);


  std::uint32_t chat_line_message = 0;
  std::uint32_t chat_line_number = 0;
  struct chat_mark_t {
    std::uint64_t key = 0;
    std::size_t at = 0;
  };
  chat_mark_t chat_mark_from;
  chat_mark_t chat_mark_to;
  bool chat_marking = false;
  bool chat_has_mark = false;

  void chat_add_line(std::string text, std::string after, bool whole, fan::vec2 min, fan::vec2 max);

  // one drawn line: plain text, with links blue, underlined and clickable
  // a link's part on one shown line: from, to in the line, and the whole link (it can go on over the next lines)
  struct chat_link_part_t {
    std::size_t from = 0;
    std::size_t to = 0;
    std::string url;
  };
  void chat_draw_link_line(const std::string& line, const std::string& line_id, const std::string& after,
    const std::vector<chat_link_part_t>& links);


  // a plain part of a message, wrapped to the width, one kept line each
  void chat_plain_lines(const std::string& text, const std::string& id);


  int chat_line_index(std::uint64_t key) const;

  static f32_t chat_prefix_width(const chat_line_t& line, std::size_t at);

  // the place in the text under the mouse: above all lines the start, below them the end
  chat_mark_t chat_hit(fan::vec2 m) const;

  // the marked part, first to last; false when nothing is marked
  bool chat_mark_range(int& a, std::size_t& a_at, int& b, std::size_t& b_at) const;

  std::string chat_marked_text() const;

  // the mouse over the log, the mark drawn, copying. Called at the end of the log, after its lines
  void chat_update_mark(const std::vector<ecps_backend_t::chat_message_t>& messages);


  // ---- pictures in the chat: a "[file] name.png (size)" line shows the picture itself. The sender has it already,
  // the others take the offer without being asked (pictures only, up to chat_picture_max) into a cache folder;
  // Save keeps a copy where you want it
  static constexpr std::uintmax_t chat_picture_max = 32ull * 1024 * 1024;
  struct chat_picture_t {
    std::future<fan::image::owned_t> loading;
    fan::graphics::image_t image;
    fan::vec2 size = 0;
    bool ready = false;
    bool failed = false;
  };
  std::unordered_map<std::string, chat_picture_t> chat_pictures;
  // what we sent ourselves: file name -> path here
  std::unordered_map<std::string, std::string> chat_sent_files;

  // the chat's files on this computer by name (sent or received), kept in the config: after a restart the chat
  // history still shows them. The names carry a time, they don't repeat
  void chat_remember_file(const std::string& name, const std::string& path);

  std::string chat_remembered_file(const std::string& name);
  std::unordered_set<std::uint64_t> chat_accepted_pictures;
  bool chat_scroll_down = false;
  // the log was at the bottom last frame: stays there when it grows by itself (a translation coming in)
  bool chat_at_bottom = true;
  f32_t chat_last_scroll_y = 0.f;
  // the code block whose copy icon was pressed last, it says Copied for a moment
  std::string chat_copied_id;
  std::chrono::steady_clock::time_point chat_copied_at{};

  // a file offer that a "[file] name (size)" line from the same person in the channel's chat announced: it is taken
  // without asking (pictures into the picture cache to show them, the rest into ecps_downloads)
  bool chat_announced(const ecps_backend_t::file_transfer_view_t& v) const;

  // a file line of someone else: how far it is, or Open and Show in folder when it is here
  void render_chat_file_actions(const std::string& text, std::uint32_t message_id, std::uint32_t from);


  // the picture at path, loaded the first time it is asked for: read and decoded off the gui thread at its original
  // size, so the viewer and zoom show every pixel. ready or failed tell when it is done
  chat_picture_t& chat_picture_for(const std::string& path);

  static bool chat_is_picture_name(const std::string& name);

  static std::string chat_picture_folder();

  bool chat_takes_picture(const ecps_backend_t::file_transfer_view_t& v) const {
    return chat_is_picture_name(v.name) && v.size <= chat_picture_max;
  }

  static void chat_open_path(const std::string& path) {
    fan::open_with_system(path);
  }

  // a copy of a file where the user picks
  // the name the save dialog starts with: the file's own, or a GUID when it has none of its own (a pasted picture
  // is sent as image-<time>.png)
  static std::string chat_save_name(const std::string& source);

  // where the save dialog opens: Windows remembers the last folder itself, elsewhere it would be the program's
  // own folder, so Pictures (or Downloads, or home)
  static std::string chat_save_folder();

  // the picture as WebP at the quality picked, lossless when that is smaller (a screenshot of text)
  static bool chat_write_webp(const std::string& source, const std::filesystem::path& to, int quality);

  // a picture that isn't WebP yet can be saved as one: offered first while Compress pictures is on, the original
  // type is the other choice. The type of the name picked decides: .webp is converted, anything else is the file as it is
  void chat_save_copy(const std::string& source);

  // the picture itself onto the clipboard, to paste it into another program
  void chat_copy_picture(const std::string& path);

  // the menu a chat picture has on right-click, in the chat and in the viewer
  void chat_picture_menu_items(const std::string& path, std::uint32_t message_id, bool in_viewer);

  // ---- the picture viewer: a clicked chat picture over the whole window. The wheel goes to
  // the chat's next or previous picture (the arrow keys too), with Ctrl it zooms at the mouse, dragging moves it, a double click goes back to fitting, Esc or a click beside it closes it
  std::string chat_viewer_path;
  std::uint32_t chat_viewer_message = 0; // for Reply in its menu
  f32_t chat_viewer_zoom = 1.f; // times the size that fits the window
  fan::vec2 chat_viewer_offset = 0;
  bool chat_viewer_dragged = false;
  f32_t chat_viewer_wheel = 0.f; // a touchpad's small steps, added up to a whole one
  // the pictures of the open chat from the oldest to the newest, as its messages were last drawn
  struct chat_viewer_entry_t {
    std::string path;
    std::uint32_t message;
  };
  std::vector<chat_viewer_entry_t> chat_viewer_list;

  void chat_view_picture(const std::string& path, std::uint32_t message_id);

  // Escape also opens the engine's settings menu. When it closed the picture it is put back as it was, for this and
  // the next frame (the engine's toggle can come before or after this)

  void render_chat_viewer();


  // the picture of a file line, or false to show the line as text
  bool render_chat_picture(const std::string& text, std::uint32_t message_id, std::uint32_t from);


  void render_chat_text(const std::string& text, std::uint32_t message_id, std::uint32_t from);


  // ---- the panels of the main view: Channels, Settings and Chat. Each is open or closed and sits on the right, at
  // the bottom or on the left: drag its tab near an edge of the stream. Those on the same side share one panel with
  // a tab each. Channels starts open on the left. The sides, sizes and what is open are kept in the config
  // Debug: the Debug tab's numbers and graphs beside the stream, so a stream can be watched while they move
  enum side_panel_e { side_settings, side_chat, side_channels, side_debug, side_panel_count };
  bool side_open[side_panel_count] = {false, false, true, false};
  int side_of[side_panel_count] = {0, 0, 2, 0}; // 0 right, 1 bottom, 2 left
  // the tab shown on each side when panels share it, and [3] in full screen, where Settings and Chat share one panel
  int side_front[4] = {-1, -1, -1, -1};
  // the left and right sides split in two, one above the other: a panel dropped on the lower half of a side goes
  // under the others there. Each half has its own tabs. side_split is how much of the height the upper half takes
  bool side_lower[side_panel_count] = {false, false, false, false};
  int side_front_lower[3] = {-1, -1, -1};
  f32_t side_split[3] = {0.5f, 0.5f, 0.5f};
  int side_panel_drop_lower = 0;
  bool side_split_resizing = false;
  f32_t side_panel_height = 300.f;
  f32_t side_left_width = 0.f; // 0 until the first frame sets it from the window
  bool side_panel_loaded = false;
  // the stream view this frame: where a dragged tab can be dropped
  fan::vec2 side_view_min = 0;
  fan::vec2 side_view_max = 0;
  int side_panel_moving = -1; // the panel whose tab is being dragged
  int side_panel_drop = -1;
  bool side_panel_resizing = false;
  int side_resizing_side = -1;
  f32_t side_drag_raw = 0.f; // the size the mouse asks for while a line is dragged, below the smallest one too
  f32_t side_size_before_drag = 0.f; // what the side was before the drag, for when the drag hides it
  // a side pushed against its edge: its panels stay open but only a thin grip shows, dragged out (or clicked) it
  // comes back
  bool side_hidden[3] = {false, false, false};
  // how far each side is slid in, 0 to 1 (below 0: not drawn yet, then it is there at once)
  f32_t side_slide[3] = {-1.f, -1.f, -1.f};
  bool side_sliding() const {
    return side_slide[0] > 0.f || side_slide[1] > 0.f || side_slide[2] > 0.f;
  }
  // the left and right sides dragged out over the window's edge: they take no room, and slide out over the stream while
  // the mouse is at their edge. The pin shown then keeps them out again
  bool side_unpinned[3] = {false, false, false};
  bool side_away[3] = {false, false, false};    // slid out of sight now
  bool side_called[3] = {false, false, false};  // opened by a button or key: stays until the mouse was there, or a click elsewhere
  bool side_in_use[3] = {false, false, false};  // something in it is held or typed in
  bool side_dropped[3] = {false, false, false}; // just dragged away: the mouse is still at the edge and has to leave it first
  int side_strip_dragging = -1;                 // the side whose strip of icons is dragged
  std::uint64_t side_keep_until[3] = {};        // ns
  f32_t side_peek[3] = {1.f, 1.f, 1.f};         // how far it is slid out, 0 to 1
  f32_t side_room[3] = {1.f, 1.f, 1.f};         // how much of its width the stream leaves to it: 1 pinned, 0 it lies over the stream
  // width: what of the side shows when it is slid out. True: it lies over the stream
  // how much of the stream area a side slid out over it covers, at its left and right: what floats there moves aside
  f32_t side_cover_left = 0.f, side_cover_right = 0.f;
  static constexpr f32_t side_corner = 48.f; // how much of the bottom corner brings a tucked away side
  bool update_side_peek(int side, f32_t width);
  void tuck_side_away(int side);
  // a part of the strip of icons to drag it by: out over the edge it goes away, in it opens as wide as dragged
  void render_side_strip_drag(const char* id, fan::vec2 size, int side);
  void render_side_pin_button(int side, f32_t height);
  // the arrows at the end of a panel's top line, and the pin before them while the side is tucked away
  f32_t side_buttons_width(int side, f32_t height) const { return side_unpinned[side] ? height * 2.f + 4.f : height; }
  int side_grip_dragging = -1;
  static constexpr f32_t side_hide_below = 140.f; // dragged smaller than this, the side hides on release
  static constexpr f32_t side_grip_size = 14.f;
  // the tab of a hidden side shows only with the mouse near it, fading in and out
  f32_t side_grip_alpha[3] = {};

  static const char* side_panel_name(int panel);
  static icon_e side_panel_icon(int panel);
  // the panels open on a side, hidden or not
  std::vector<int> panels_docked(int side);
  // in the lower half of its side. The bottom side isn't split, everything there is one panel
  bool lower_of(int panel) const {
    return side_of[panel] != 1 && side_lower[panel];
  }
  // the panels shown on a side, -1 for full screen's right, -2 for its left: there only Settings and Chat, the stream
  // keeps the rest. What is docked on the left stays on the left, unless that side is tucked away.
  // group 0 the upper half of the side, 1 the lower one, -1 both
  std::vector<int> panels_on(int side, int group = -1);
  // which tab a panel's half shows
  int& front_of(int panel) {
    return lower_of(panel) ? side_front_lower[side_of[panel]] : side_front[side_of[panel]];
  }
  // the tab shown on a side (or the half of one)
  int side_shown(int side, int group = 0);
  // open, and the tab shown where it is
  bool panel_shown(int panel);
  bool any_side_panel_open() const {
    return side_open[side_settings] || side_open[side_chat] || side_open[side_channels] || side_open[side_debug];
  }
  // Settings or Chat: what full screen shows beside the stream
  void sync_panels_shown() {
    stream_settings.show_in_stream_view = side_open[side_settings] || side_open[side_chat];
  }

  void load_side_panel_layout();

  void save_side_panel_layout();

  // something came in that the chat hasn't shown yet
  bool chat_unread() const;

  void open_side_panel(int panel);
  void close_side_panel(int panel);
  // the toolbar buttons: open their panel (or its tab), the same again closes it
  void toggle_side_panel(int panel);

  // the chat icon of the stream toolbars, with a dot while there is something unread
  void render_side_chat_button(const char* id, f32_t size);

  // the settings panel open on its Profile tab (a right click on your name at the top)
  bool settings_profile_requested = false;
  void open_profile_settings();

  // the gear of the stream toolbars
  void render_side_settings_button(const char* id, f32_t size);

  // the pin and the arrows at the end of a panel's top line: the arrows make the side a strip of icons
  void render_side_collapse_button(int side, f32_t height);
  bool side_can_collapse(int panel) {
    return !is_fullscreen_stream && side_of[panel] != 1 && (!lower_of(panel) || panels_on(side_of[panel], 0).empty());
  }

  // the tabs at the top of a panel. Dragging a tab moves that panel, dragging the panel's edge to the side closes it,
  // the toolbar under the stream opens it again: no close button of its own
  void render_side_panel_header(const std::vector<int>& panels, int shown);

  // a panel: its tabs and the one shown
  void render_side_panel_content(int side = -1, int group = 0);
  // the Debug tab's rows and graphs; in_panel: drawn in a side panel, the stream stays shown
  void render_debug_content(bool in_panel);
  void render_settings_search();

  // a side with panels above and below: both halves and the line between them, which drags the split
  void render_side_split(int side, fan::vec2 at, fan::vec2 size);


  // the line between the stream and a panel: dragged, it makes the panel bigger or smaller
  void render_side_panel_handle(fan::vec2 size, int side);


  // the thin strip left at an edge by a hidden side. Dragged out it shows the side again as wide as dragged, a click
  // shows it as it was
  void render_side_grip(fan::vec2 size, int side);
  // a collapsed left or right side: a strip with its panels' icons, a click opens that panel
  static f32_t side_strip_width() { return gui::get_frame_height() + 12.f; }
  // glass_width: how wide its glass is while the side slides shut, the icons stay at the edge
  void render_side_strip(fan::vec2 size, int side, f32_t glass_width);


  // while a tab is dragged: where it would go, and on release it goes there
  void render_side_panel_drop();


  bool chat_showing() const {
    return std::chrono::steady_clock::now() - chat_tab_seen_at < std::chrono::milliseconds(250);
  }

  // the day a message is from, counted so two days compare. Days since 1970 in local time
  static std::int64_t chat_day(std::int64_t time);
  static std::string chat_day_label(std::int64_t time);
  static std::string chat_time_label(std::int64_t time);

  static std::string chat_size_label(std::uintmax_t bytes);

  // files into the chat: offered to everyone else in the channel, one line in the chat for each
  // a still picture that WebP can make smaller: not a GIF (it may move) and not WebP already
  static bool chat_compressible_picture(const std::string& path);

  // the WebP copy of a picture next to the other chat pictures, or the picture itself when that fails or isn't smaller
  static std::string chat_compress_picture(const std::string& path, int quality);

  // compressed pictures that are ready go out now
  void chat_send_compressed_done();

  void chat_send_files(ecps_backend_t::Protocol_ChannelID_t channel_id, const std::vector<std::string>& paths);

  void chat_send_files_now(ecps_backend_t::Protocol_ChannelID_t channel_id, const std::vector<std::string>& paths);

  // a line of only whitespace, like pressing Enter in an empty box, is not a message
  static bool chat_has_text_content(const std::string& text) {
    return text.find_first_not_of(" \t\r\n\v\f") != std::string::npos;
  }

  // a message, or a .txt file when it is too long for one
  void chat_send_text(ecps_backend_t::Protocol_ChannelID_t channel_id, const std::string& text);

  // text too long for one message, written to a .txt file to go as a file
  std::string chat_text_to_file(const std::string& text);

  // Files waiting above the input, pictures shown small: they go with Enter or Send, together with the text, and
  // the x takes one out again. Pasted, dropped and attached files all wait here first
  void render_chat_pending_files();


  // the files on the clipboard: Explorer's copied files on Windows, file:// lines or paths elsewhere. A picture is
  // saved in the background (clipboard_image_begin), it joins the pending files when it is done
  std::vector<std::string> chat_clipboard_files();

  void render_chat_tab(ecps_backend_t::Protocol_ChannelID_t channel_id);


  // ---- the page a phone on the same network sends pictures from ------------------------------------------------
  bool phone_upload_enabled = false;
  bool phone_upload_started = false;
  bool phone_upload_popup_requested = false;
  std::string phone_upload_token;
  std::string phone_upload_url;

  void update_phone_upload();


  void render_phone_upload_popup();

