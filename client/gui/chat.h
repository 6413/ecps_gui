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

  // ---- emojis: a picker beside the input, and :shortcodes: turned into emojis when a message is sent ------------
  std::vector<std::uint32_t> recent_emojis;   // newest first, kept in config.json
  bool recent_emojis_loaded = false;
  static std::string utf8_of_codepoint(std::uint32_t c) {
    std::string out;
    if (c < 0x80) {
      out += (char)c;
    }
    else if (c < 0x800) {
      out += (char)(0xC0 | (c >> 6));
      out += (char)(0x80 | (c & 0x3F));
    }
    else if (c < 0x10000) {
      out += (char)(0xE0 | (c >> 12));
      out += (char)(0x80 | ((c >> 6) & 0x3F));
      out += (char)(0x80 | (c & 0x3F));
    }
    else {
      out += (char)(0xF0 | (c >> 18));
      out += (char)(0x80 | ((c >> 12) & 0x3F));
      out += (char)(0x80 | ((c >> 6) & 0x3F));
      out += (char)(0x80 | (c & 0x3F));
    }
    return out;
  }
  // the names that work as :name:
  static const std::vector<std::pair<const char*, std::uint32_t>>& emoji_shortcodes() {
    static const std::vector<std::pair<const char*, std::uint32_t>> list = {
      {"smile", 0x1F604}, {"grin", 0x1F601}, {"laughing", 0x1F606}, {"joy", 0x1F602}, {"rofl", 0x1F923},
      {"sweat_smile", 0x1F605}, {"wink", 0x1F609}, {"blush", 0x1F60A}, {"upside_down", 0x1F643}, {"heart_eyes", 0x1F60D},
      {"kiss", 0x1F618}, {"yum", 0x1F60B}, {"sunglasses", 0x1F60E}, {"nerd", 0x1F913}, {"monocle", 0x1F9D0},
      {"thinking", 0x1F914}, {"hugging", 0x1F917}, {"neutral", 0x1F610}, {"eyeroll", 0x1F644}, {"smirk", 0x1F60F},
      {"sleeping", 0x1F634}, {"sob", 0x1F62D}, {"cry", 0x1F622}, {"angry", 0x1F620}, {"rage", 0x1F621},
      {"scream", 0x1F631}, {"flushed", 0x1F633}, {"party", 0x1F973}, {"melting", 0x1FAE0}, {"salute", 0x1FAE1},
      {"skull", 0x1F480}, {"clown", 0x1F921}, {"poop", 0x1F4A9}, {"ghost", 0x1F47B}, {"alien", 0x1F47D},
      {"robot", 0x1F916}, {"thumbsup", 0x1F44D}, {"+1", 0x1F44D}, {"thumbsdown", 0x1F44E}, {"-1", 0x1F44E},
      {"ok_hand", 0x1F44C}, {"clap", 0x1F44F}, {"wave", 0x1F44B}, {"pray", 0x1F64F}, {"muscle", 0x1F4AA},
      {"fist", 0x1F44A}, {"v", 0x270C}, {"eyes", 0x1F440}, {"facepalm", 0x1F926}, {"shrug", 0x1F937},
      {"heart", 0x2764}, {"broken_heart", 0x1F494}, {"fire", 0x1F525}, {"100", 0x1F4AF}, {"sparkles", 0x2728},
      {"star", 0x2B50}, {"tada", 0x1F389}, {"check", 0x2705}, {"x", 0x274C}, {"warning", 0x26A0},
      {"question", 0x2753}, {"exclamation", 0x2757}, {"zzz", 0x1F4A4}, {"money", 0x1F4B0}, {"gift", 0x1F381},
      {"trophy", 0x1F3C6}, {"bomb", 0x1F4A3}, {"rocket", 0x1F680}, {"beer", 0x1F37A}, {"coffee", 0x2615},
      {"pizza", 0x1F355}, {"cat", 0x1F431}, {"dog", 0x1F436}, {"sun", 0x2600}, {"moon", 0x1F319},
      {"rainbow", 0x1F308}, {"game", 0x1F3AE}, {"headphones", 0x1F3A7}, {"gun", 0x1F52B}, {"crown", 0x1F451},
    };
    return list;
  }
  // :fire: becomes the emoji, a name that isn't known stays as it was typed
  static std::string chat_expand_shortcodes(const std::string& text) {
    std::string out;
    std::size_t at = 0;
    while (at < text.size()) {
      std::size_t open = text.find(':', at);
      if (open == std::string::npos) {
        break;
      }
      std::size_t close = text.find(':', open + 1);
      if (close == std::string::npos) {
        break;
      }
      std::string name = text.substr(open + 1, close - open - 1);
      bool plain = !name.empty() && name.size() <= 20 && name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_+-") == std::string::npos;
      const std::uint32_t* found = nullptr;
      if (plain) {
        for (const auto& [code_name, code] : emoji_shortcodes()) {
          if (name == code_name) {
            found = &code;
          }
        }
      }
      if (found) {
        out += text.substr(at, open - at) + utf8_of_codepoint(*found);
        at = close + 1;
      }
      else {
        // the second : can start the next code (12:30 :fire:)
        out += text.substr(at, close - at);
        at = close;
      }
    }
    out += text.substr(at);
    return out;
  }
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
  static bool chat_link_at(const std::string& s, std::size_t at, std::size_t& end) {
    bool link = s.compare(at, 7, "http://") == 0 || s.compare(at, 8, "https://") == 0 || s.compare(at, 4, "www.") == 0;
    if (!link) {
      return false;
    }
    end = at;
    while (end < s.size() && (unsigned char)s[end] > 0x20 && s[end] != '<' && s[end] != '>' && s[end] != '"') {
      ++end;
    }
    while (end > at && (s[end - 1] == '.' || s[end - 1] == ',' || s[end - 1] == ';' || s[end - 1] == ')')) {
      --end;
    }
    return end > at;
  }

  static std::string chat_link_url(const std::string& text) {
    return text.rfind("www.", 0) == 0 ? "https://" + text : text;
  }

  static void chat_wrap(chat_wrapped_t& wrapped, const std::string& text, f32_t width) {
    wrapped.width = width;
    wrapped.source = text;
    wrapped.shown.clear();
    wrapped.soft_breaks.clear();
    wrapped.lines = 1;
    std::string line;
    auto fits = [&](const std::string& candidate) { return gui::calc_text_size(candidate).x <= width; };
    auto soft_break = [&]() {
      wrapped.shown += line;
      wrapped.soft_breaks.push_back(wrapped.shown.size());
      wrapped.shown += '\n';
      ++wrapped.lines;
      line.clear();
    };
    std::size_t at = 0;
    while (at < text.size()) {
      if (text[at] == '\n') {
        wrapped.shown += line + '\n';
        ++wrapped.lines;
        line.clear();
        ++at;
        continue;
      }
      // the next word with the spaces after it
      std::size_t end = at;
      while (end < text.size() && text[end] != ' ' && text[end] != '\n') {
        ++end;
      }
      while (end < text.size() && text[end] == ' ') {
        ++end;
      }
      std::string word = text.substr(at, end - at);
      if (!line.empty() && !fits(line + word)) {
        soft_break();
      }
      // a word longer than the line is cut where it no longer fits
      while (!fits(word) && word.size() > 1) {
        std::size_t cut = word.size() - 1;
        while (cut > 1 && !fits(line + word.substr(0, cut))) {
          --cut;
        }
        // not inside a UTF-8 character
        while (cut > 1 && ((unsigned char)word[cut] & 0xC0) == 0x80) {
          --cut;
        }
        line += word.substr(0, cut);
        word = word.substr(cut);
        soft_break();
      }
      line += word;
      at = end;
    }
    wrapped.shown += line;
  }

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
  static chat_tag_t chat_parse_tag(const std::string& text) {
    chat_tag_t tag;
    tag.body = text;
    auto parse = [&](const char* prefix, chat_tag_t::kind_e kind) {
      std::size_t n = std::strlen(prefix);
      if (text.compare(0, n, prefix) != 0) {
        return false;
      }
      std::size_t at = n;
      std::uint64_t id = 0;
      std::size_t digits = 0;
      while (at < text.size() && std::isdigit((unsigned char)text[at]) && digits < 10) {
        id = id * 10 + (std::uint64_t)(text[at] - '0');
        ++at;
        ++digits;
      }
      std::size_t line_end = text.find('\n');
      std::size_t close = text.find(']', at);
      if (!digits || close == std::string::npos || (line_end != std::string::npos && close > line_end)) {
        return false;
      }
      if (kind == chat_tag_t::reply) {
        if (text[at] != ' ') {
          return false;
        }
        tag.name = text.substr(at + 1, close - at - 1);
      }
      else if (close != at) {
        return false;
      }
      tag.kind = kind;
      tag.id = (std::uint32_t)id;
      std::size_t after = close + 1;
      if (after < text.size() && text[after] == ' ') {
        ++after;
      }
      tag.quote = text.substr(after, line_end == std::string::npos ? std::string::npos : line_end - after);
      if (kind == chat_tag_t::reply) {
        tag.body = line_end == std::string::npos ? std::string() : text.substr(line_end + 1);
      }
      else {
        tag.body.clear();
      }
      return true;
    };
    if (!parse("[reply #", chat_tag_t::reply) && !parse("[pin #", chat_tag_t::pin)) {
      parse("[unpin #", chat_tag_t::unpin);
    }
    return tag;
  }
  // the first words of a message on one line, for a reply or a pin
  static std::string chat_snippet(const std::string& text, std::size_t max = 60) {
    std::string body = chat_parse_tag(text).body;
    std::string out;
    for (std::size_t i = 0; i < body.size(); ++i) {
      if (body.compare(i, 3, "```") == 0) {
        i += 2;
        continue;
      }
      char c = body[i];
      if (c == '\n' || c == '\r' || c == '\t') {
        if (!out.empty() && out.back() != ' ') {
          out += ' ';
        }
        continue;
      }
      out += c;
    }
    std::size_t first = out.find_first_not_of(' ');
    out = first == std::string::npos ? std::string() : out.substr(first);
    while (!out.empty() && out.back() == ' ') {
      out.pop_back();
    }
    if (out.size() > max) {
      std::size_t cut = max;
      while (cut > 0 && ((unsigned char)out[cut] & 0xC0) == 0x80) {
        --cut;
      }
      out = out.substr(0, cut) + "...";
    }
    return out.empty() ? std::string(fan::tr("a message")) : out;
  }
  // the pinned messages of a channel, oldest pin first, with the words the pin carried for one no longer here
  struct chat_pin_t {
    std::uint32_t id = 0;
    std::string quote;
  };
  static std::vector<chat_pin_t> chat_pins(const std::vector<ecps_backend_t::chat_message_t>& messages) {
    std::vector<chat_pin_t> pins;
    for (const auto& message : messages) {
      chat_tag_t tag = chat_parse_tag(message.text);
      if (tag.kind != chat_tag_t::pin && tag.kind != chat_tag_t::unpin) {
        continue;
      }
      std::erase_if(pins, [&](const chat_pin_t& p) { return p.id == tag.id; });
      if (tag.kind == chat_tag_t::pin) {
        pins.push_back({tag.id, tag.quote});
      }
    }
    return pins;
  }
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
  static const char* chat_translation_backend_name(int backend) {
    static const char* names[] = { "Google Translate", "Lingva API", "MyMemory API", "Dummy (Rate Limit Test)" };
    return names[std::clamp(backend, 0, (int)chat_translation_backend_count - 1)];
  }

  struct chat_translation_language_t {
    const char* code;
    const char* name;
  };
  static const std::vector<chat_translation_language_t>& chat_translation_languages() {
    static const std::vector<chat_translation_language_t> languages = {
      {"en", "English"}, {"fi", "Finnish"}, {"sv", "Swedish"}, {"de", "German"}, {"fr", "French"},
      {"es", "Spanish"}, {"it", "Italian"}, {"pt", "Portuguese"}, {"nl", "Dutch"}, {"pl", "Polish"},
      {"ru", "Russian"}, {"uk", "Ukrainian"}, {"tr", "Turkish"}, {"ar", "Arabic"}, {"hi", "Hindi"},
      {"zh", "Chinese"}, {"ja", "Japanese"}, {"ko", "Korean"}, {"vi", "Vietnamese"}, {"th", "Thai"},
      {"id", "Indonesian"}, {"cs", "Czech"}, {"da", "Danish"}, {"no", "Norwegian"}, {"el", "Greek"},
      {"hu", "Hungarian"}, {"ro", "Romanian"}, {"bg", "Bulgarian"}, {"he", "Hebrew"}, {"fa", "Persian"},
      {"et", "Estonian"}, {"is", "Icelandic"}, {"sk", "Slovak"}, {"sl", "Slovenian"}, {"hr", "Croatian"},
      {"sr", "Serbian"}, {"lt", "Lithuanian"}, {"lv", "Latvian"},
    };
    return languages;
  }
  static std::string chat_translation_language_name(const std::string& code) {
    std::string base = code;
    for (std::size_t i = 0; i < base.size(); ++i) {
      if (base[i] == '-' || base[i] == '_') {
        base.resize(i);
        break;
      }
    }
    for (auto& c : base) {
      c = (char)std::tolower((unsigned char)c);
    }
    for (const auto& language : chat_translation_languages()) {
      if (base == language.code) {
        return fan::tr(language.name);
      }
    }
    return code;
  }
  static std::string chat_translation_system_language();
  // names are what the suggestion says, the key is what is saved and compared
  static std::string chat_translation_user_key(const std::string& name) {
    std::size_t from = name.find_first_not_of(" \t\r\n");
    std::size_t to = name.find_last_not_of(" \t\r\n");
    std::string key = from == std::string::npos ? std::string() : name.substr(from, to - from + 1);
    for (auto& c : key) {
      c = (char)std::tolower((unsigned char)c);
    }
    return key;
  }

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
    fan::graphics::image_t& at_size(f32_t size) {
      fan::graphics::image_t* best = &image;
      int half = side / 2;
      for (auto& i : smaller) {
        if ((f32_t)half < size) {
          break;
        }
        best = &i;
        half /= 2;
      }
      return *best;
    }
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

  void chat_add_line(std::string text, std::string after, bool whole, fan::vec2 min, fan::vec2 max) {
    chat_line_t line;
    line.message_id = chat_line_message;
    line.key = ((std::uint64_t)chat_line_message << 20) | chat_line_number++;
    line.min = min;
    line.max = max;
    line.text = std::move(text);
    line.after = std::move(after);
    line.whole = whole;
    chat_lines.push_back(std::move(line));
  }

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


  int chat_line_index(std::uint64_t key) const {
    for (std::size_t i = 0; i < chat_lines.size(); ++i) {
      if (chat_lines[i].key == key) {
        return (int)i;
      }
    }
    return -1;
  }

  static f32_t chat_prefix_width(const chat_line_t& line, std::size_t at) {
    if (at == 0) {
      return 0.f;
    }
    if (line.whole || at >= line.text.size()) {
      return line.max.x - line.min.x;
    }
    return gui::calc_text_size(line.text.substr(0, at)).x;
  }

  // the place in the text under the mouse: above all lines the start, below them the end
  chat_mark_t chat_hit(fan::vec2 m) const {
    if (chat_lines.empty()) {
      return {};
    }
    if (m.y < chat_lines.front().min.y) {
      return {chat_lines.front().key, 0};
    }
    for (std::size_t i = 0; i < chat_lines.size(); ++i) {
      const auto& line = chat_lines[i];
      if (i + 1 < chat_lines.size() && m.y >= chat_lines[i + 1].min.y) {
        continue;
      }
      if (m.y > line.max.y) {
        return {line.key, line.text.size()};
      }
      if (line.whole) {
        return {line.key, m.x < (line.min.x + line.max.x) * 0.5f ? 0 : line.text.size()};
      }
      f32_t x = m.x - line.min.x;
      std::size_t previous = 0;
      f32_t previous_width = 0.f;
      while (previous < line.text.size()) {
        std::size_t next = previous + 1;
        while (next < line.text.size() && ((unsigned char)line.text[next] & 0xC0) == 0x80) {
          ++next;
        }
        f32_t width = gui::calc_text_size(line.text.substr(0, next)).x;
        if (x < (previous_width + width) * 0.5f) {
          return {line.key, previous};
        }
        previous = next;
        previous_width = width;
      }
      return {line.key, line.text.size()};
    }
    return {chat_lines.back().key, chat_lines.back().text.size()};
  }

  // the marked part, first to last; false when nothing is marked
  bool chat_mark_range(int& a, std::size_t& a_at, int& b, std::size_t& b_at) const {
    if (!chat_has_mark) {
      return false;
    }
    a = chat_line_index(chat_mark_from.key);
    b = chat_line_index(chat_mark_to.key);
    if (a < 0 || b < 0) {
      return false;
    }
    a_at = chat_mark_from.at;
    b_at = chat_mark_to.at;
    if (b < a || (a == b && b_at < a_at)) {
      std::swap(a, b);
      std::swap(a_at, b_at);
    }
    a_at = std::min(a_at, chat_lines[a].text.size());
    b_at = std::min(b_at, chat_lines[b].text.size());
    return !(a == b && a_at == b_at);
  }

  std::string chat_marked_text() const {
    int a, b;
    std::size_t a_at, b_at;
    if (!chat_mark_range(a, a_at, b, b_at)) {
      return {};
    }
    std::string out;
    for (int i = a; i <= b; ++i) {
      const auto& line = chat_lines[i];
      std::size_t from = i == a ? a_at : 0;
      std::size_t to = i == b ? b_at : line.text.size();
      if (to > from) {
        out += line.text.substr(from, to - from);
      }
      if (i != b) {
        out += line.after;
      }
    }
    return out;
  }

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
  void chat_remember_file(const std::string& name, const std::string& path) {
    fan::json files = config.contains("chat_files") ? config["chat_files"] : fan::json::object();
    if (files.contains(name) && files[name].get<std::string>() == path) {
      return;
    }
    // the ones whose file is gone are forgotten when the list grows
    if (files.size() > 300) {
      fan::json kept = fan::json::object();
      for (auto it = files.begin(); it != files.end(); ++it) {
        std::error_code ec;
        if (std::filesystem::exists(ecps_backend_t::file_fs_path(it.value().get<std::string>()), ec)) {
          kept[it.key()] = it.value();
        }
      }
      files = kept;
    }
    files[name] = path;
    write_to_config("chat_files", files);
  }

  std::string chat_remembered_file(const std::string& name) {
    if (!config.contains("chat_files") || !config["chat_files"].contains(name)) {
      return {};
    }
    std::string path = config["chat_files"][name].get<std::string>();
    std::error_code ec;
    return std::filesystem::exists(ecps_backend_t::file_fs_path(path), ec) ? path : std::string();
  }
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
  bool chat_announced(const ecps_backend_t::file_transfer_view_t& v) const {
    if (!ecps_backend.is_channel_joined(v.channel_id)) {
      return false;
    }
    std::string line = "[file] " + v.name + " (";
    for (const auto& message : ecps_backend.chat_of(v.channel_id)) {
      if (message.from == (std::uint32_t)v.peer.i && message.text.rfind(line, 0) == 0) {
        return true;
      }
    }
    return false;
  }

  // a file line of someone else: how far it is, or Open and Show in folder when it is here
  void render_chat_file_actions(const std::string& text, std::uint32_t message_id, std::uint32_t from);


  // the picture at path, loaded the first time it is asked for: read and decoded off the gui thread at its original
  // size, so the viewer and zoom show every pixel. ready or failed tell when it is done
  chat_picture_t& chat_picture_for(const std::string& path) {
    auto& picture = chat_pictures[path];
    if (!picture.ready && !picture.failed && !picture.loading.valid()) {
      picture.loading = std::async(std::launch::async, [path]() {
        auto loaded = ecps_load_image(path);
        return loaded ? std::move(*loaded) : fan::image::owned_t{};
      });
    }
    if (picture.loading.valid() && picture.loading.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
      auto owned = picture.loading.get();
      if (owned.valid()) {
        fan::image::info_t info;
        info.data = owned.data.get();
        info.size = fan::vec2i(owned.size.x, owned.size.y);
        info.channels = owned.channels;
        picture.image = engine.image_load(info, smooth_image());
        picture.size = fan::vec2((f32_t)owned.size.x, (f32_t)owned.size.y);
        picture.ready = true;
        // the log got taller: down to it, so a pasted or new picture is seen
        chat_scroll_down = true;
      }
      else {
        picture.failed = true;
      }
    }
    return picture;
  }

  static bool chat_is_picture_name(const std::string& name) {
    std::string extension = std::filesystem::path(name).extension().string();
    for (auto& c : extension) {
      c = (char)std::tolower((unsigned char)c);
    }
    return extension == ".png" || extension == ".jpg" || extension == ".jpeg" || extension == ".gif" ||
      extension == ".bmp" || extension == ".webp" || extension == ".tga";
  }

  static std::string chat_picture_folder() {
    std::error_code ec;
    auto folder = std::filesystem::temp_directory_path(ec) / "ecps" / "chat_pictures";
    std::filesystem::create_directories(folder, ec);
    return ecps_backend_t::file_utf8(folder);
  }

  bool chat_takes_picture(const ecps_backend_t::file_transfer_view_t& v) const {
    return chat_is_picture_name(v.name) && v.size <= chat_picture_max;
  }

  static void chat_open_path(const std::string& path) {
    fan::open_with_system(path);
  }

  // a copy of a file where the user picks
  // the name the save dialog starts with: the file's own, or a GUID when it has none of its own (a pasted picture
  // is sent as image-<time>.png)
  static std::string chat_save_name(const std::string& source) {
    std::filesystem::path path = ecps_backend_t::file_fs_path(source);
    std::string stem = ecps_backend_t::file_utf8(path.stem());
    std::string extension = ecps_backend_t::file_utf8(path.extension());
    bool generic = stem.empty() || stem == "ecps_clipboard";
    if (!generic && stem.rfind("image-", 0) == 0) {
      generic = stem.size() > 6 && std::all_of(stem.begin() + 6, stem.end(), [](char c) { return c >= '0' && c <= '9'; });
    }
    if (!generic) {
      return stem + extension;
    }
    std::random_device device;
    std::mt19937_64 random(((std::uint64_t)device() << 32) ^ device() ^ (std::uint64_t)std::chrono::steady_clock::now().time_since_epoch().count());
    std::uint64_t high = random(), low = random();
    high = (high & ~0xf000ull) | 0x4000ull;                     // version 4
    low = (low & 0x3fffffffffffffffull) | 0x8000000000000000ull; // variant 1
    char guid[40];
    std::snprintf(guid, sizeof(guid), "%08x-%04x-%04x-%04x-%012llx", (unsigned)(high >> 32), (unsigned)((high >> 16) & 0xffff),
      (unsigned)(high & 0xffff), (unsigned)(low >> 48), (unsigned long long)(low & 0xffffffffffffull));
    return guid + (extension.empty() ? std::string(".png") : extension);
  }

  // where the save dialog opens: Windows remembers the last folder itself, elsewhere it would be the program's
  // own folder, so Pictures (or Downloads, or home)
  static std::string chat_save_folder() {
  #if defined(_WIN32)
    return {};
  #else
    const char* home = std::getenv("HOME");
    if (!home || !*home) {
      return {};
    }
    std::error_code ec;
    for (const char* sub : { "Pictures", "Kuvat", "Downloads", "Lataukset" }) {
      auto folder = std::filesystem::path(home) / sub;
      if (std::filesystem::is_directory(folder, ec)) {
        return folder.string();
      }
    }
    return home;
  #endif
  }

  // the picture as WebP at the quality picked, lossless when that is smaller (a screenshot of text)
  static bool chat_write_webp(const std::string& source, const std::filesystem::path& to, int quality) {
    auto image = ecps_load_image(source);
    if (!image || !image->valid() || (image->channels != 3 && image->channels != 4)) {
      return false;
    }
    std::size_t pixels = (std::size_t)image->size.x * image->size.y;
    std::vector<std::uint8_t> rgba(pixels * 4);
    if (image->channels == 4) {
      std::memcpy(rgba.data(), image->data.get(), rgba.size());
    }
    else {
      fan::image::convert_channels(image->data.get(), rgba.data(), pixels, 3, 4);
    }
    fan::vec2 size((f32_t)image->size.x, (f32_t)image->size.y);
    std::uint8_t* lossy = nullptr;
    std::uint8_t* lossless = nullptr;
    std::size_t lossy_size = fan::webp::encode_rgba(rgba.data(), size, (f32_t)quality, &lossy);
    std::size_t lossless_size = fan::webp::encode_lossless_rgba(rgba.data(), size, &lossless);
    bool use_lossless = lossless_size && (!lossy_size || lossless_size < lossy_size);
    std::uint8_t* best = use_lossless ? lossless : lossy;
    std::size_t best_size = use_lossless ? lossless_size : lossy_size;
    bool written = best && best_size &&
      fan::io::file::write(ecps_backend_t::file_utf8(to), std::string((const char*)best, best_size), std::ios_base::binary);
    if (lossy) {
      fan::webp::free_image(lossy);
    }
    if (lossless) {
      fan::webp::free_image(lossless);
    }
    return written;
  }

  // a picture that isn't WebP yet can be saved as one: offered first while Compress pictures is on, the original
  // type is the other choice. The type of the name picked decides: .webp is converted, anything else is the file as it is
  void chat_save_copy(const std::string& source) {
    std::string name = chat_save_name(source);
    std::string type = ecps_backend_t::file_utf8(std::filesystem::path(name).extension());
    if (!type.empty() && type[0] == '.') {
      type.erase(0, 1);
    }
    std::string filter = type;
    if (chat_compressible_picture(source)) {
      if (picture_compress) {
        filter = "webp;" + type;
        name = ecps_backend_t::file_utf8(std::filesystem::path(name).replace_extension(".webp"));
      }
      else {
        filter = type + ";webp";
      }
    }
    int quality = std::clamp(picture_quality, 1, 100);
    fan::graphics::save_file_named(filter, name, chat_save_folder(), [source, name, quality](std::string_view target) {
      std::filesystem::path to = ecps_backend_t::file_fs_path(std::string(target));
      if (!to.has_extension()) {
        to += std::filesystem::path(name).extension();
      }
      std::string extension = ecps_backend_t::file_utf8(to.extension());
      for (auto& c : extension) {
        c = (char)std::tolower((unsigned char)c);
      }
      if (extension == ".webp" && chat_compressible_picture(source)) {
        // a 4K picture takes a moment to encode: a short worker, the window doesn't wait
        std::thread([source, to, quality] {
          worker_thread_scope_t worker_scope;
          if (!chat_write_webp(source, to, quality)) {
            fan::print("picture: could not save " + ecps_backend_t::file_utf8(to.filename()) + " as WebP");
            gui::notify("Could not save the picture", gui::notice_e::problem);
          }
          else {
            gui::notify("Picture saved", gui::notice_e::done, ecps_backend_t::file_utf8(to.filename()));
          }
        }).detach();
        return;
      }
      std::error_code ec;
      std::filesystem::copy_file(ecps_backend_t::file_fs_path(source), to, std::filesystem::copy_options::overwrite_existing, ec);
      if (ec) {
        gui::notify("Could not save the picture", gui::notice_e::problem, ec.message());
      }
      else {
        gui::notify("Picture saved", gui::notice_e::done, ecps_backend_t::file_utf8(to.filename()));
      }
    });
  }

  // the picture itself onto the clipboard, to paste it into another program
  void chat_copy_picture(const std::string& path) {
  #if defined(_WIN32)
    void* window = (void*)engine.window.get_win32_handle();
  #else
    void* window = nullptr;
  #endif
    if (!clipboard_set_image(path, window)) {
      fan::printcl("could not copy the picture to the clipboard");
      gui::notify(fan::tr("Could not copy the picture"), gui::notice_e::problem);
    }
    else {
      gui::notify(fan::tr("Picture copied"), gui::notice_e::done);
    }
  }

  // the menu a chat picture has on right-click, in the chat and in the viewer
  void chat_picture_menu_items(const std::string& path, std::uint32_t message_id, bool in_viewer) {
    if (gui::menu_item(fan::tr("Reply"))) {
      chat_reply_request = message_id;
      if (in_viewer) {
        chat_viewer_path.clear();
      }
    }
    if (!in_viewer && gui::menu_item(fan::tr("View"))) {
      chat_view_picture(path, message_id);
    }
    if (gui::menu_item(fan::tr("Copy"))) {
      chat_copy_picture(path);
    }
    if (gui::menu_item(fan::tr("Save a copy"))) {
      chat_save_copy(path);
    }
    if (gui::menu_item(fan::tr("Open in another program"))) {
      chat_open_path(path);
    }
  }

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

  void chat_view_picture(const std::string& path, std::uint32_t message_id) {
    chat_viewer_path = path;
    chat_viewer_message = message_id;
    chat_viewer_zoom = 1.f;
    chat_viewer_offset = 0;
    chat_viewer_wheel = 0.f;
  }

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
  int side_grip_dragging = -1;
  static constexpr f32_t side_hide_below = 140.f; // dragged smaller than this, the side hides on release
  static constexpr f32_t side_grip_size = 14.f;
  // the tab of a hidden side shows only with the mouse near it, fading in and out
  f32_t side_grip_alpha[3] = {};

  static const char* side_panel_name(int panel) {
    return panel == side_chat ? fan::tr("Chat") : panel == side_channels ? fan::tr("Channels") :
      panel == side_debug ? fan::tr("Debug") : fan::tr("Settings");
  }
  static icon_e side_panel_icon(int panel) {
    return panel == side_chat ? icon_e::chat : panel == side_channels ? icon_e::server :
      panel == side_debug ? icon_e::chip : icon_e::gear;
  }
  // the panels open on a side, hidden or not
  std::vector<int> panels_docked(int side) {
    std::vector<int> out;
    for (int panel = 0; panel < side_panel_count; ++panel) {
      if (side_open[panel] && side_of[panel] == side) {
        out.push_back(panel);
      }
    }
    return out;
  }
  // in the lower half of its side. The bottom side isn't split, everything there is one panel
  bool lower_of(int panel) const {
    return side_of[panel] != 1 && side_lower[panel];
  }
  // the panels shown on a side, -1 for full screen's right, -2 for its left: there only Settings and Chat, the stream
  // keeps the rest. What is docked on the left stays on the left, unless that side is tucked away.
  // group 0 the upper half of the side, 1 the lower one, -1 both
  std::vector<int> panels_on(int side, int group = -1) {
    if ((side >= 0 && side_hidden[side]) || (side == -2 && side_hidden[2])) {
      return {};
    }
    std::vector<int> out;
    for (int panel = 0; panel < side_panel_count; ++panel) {
      bool fullscreen_here = side == -2 ? side_of[panel] == 2 : side_of[panel] != 2 || side_hidden[2];
      if (side_open[panel] && (side < 0 ? panel != side_channels && fullscreen_here : side_of[panel] == side &&
          (group < 0 || (int)lower_of(panel) == group))) {
        out.push_back(panel);
      }
    }
    return out;
  }
  // which tab a panel's half shows
  int& front_of(int panel) {
    return lower_of(panel) ? side_front_lower[side_of[panel]] : side_front[side_of[panel]];
  }
  // the tab shown on a side (or the half of one)
  int side_shown(int side, int group = 0) {
    auto panels = panels_on(side, side < 0 ? -1 : group);
    if (panels.empty()) {
      return -1;
    }
    int front = side < 0 ? side_front[3] : group == 1 ? side_front_lower[side] : side_front[side];
    return std::find(panels.begin(), panels.end(), front) != panels.end() ? front : panels.front();
  }
  // open, and the tab shown where it is
  bool panel_shown(int panel) {
    return side_open[panel] && (side_shown(side_of[panel], (int)lower_of(panel)) == panel ||
      (panel != side_channels && is_fullscreen_stream && !fullscreen_panel_hidden && side_shown(-1) == panel) ||
      (panel != side_channels && is_fullscreen_stream && side_shown(-2) == panel));
  }
  bool any_side_panel_open() const {
    return side_open[side_settings] || side_open[side_chat] || side_open[side_channels] || side_open[side_debug];
  }
  // Settings or Chat: what full screen shows beside the stream
  void sync_panels_shown() {
    stream_settings.show_in_stream_view = side_open[side_settings] || side_open[side_chat];
  }

  void load_side_panel_layout() {
    if (side_panel_loaded) {
      return;
    }
    side_panel_loaded = true;
    side_open[side_settings] = stream_settings.show_in_stream_view;
    if (config.contains("side_panel")) {
      fan::json layout = config["side_panel"];
      side_of[side_settings] = std::clamp(layout.value("settings_side", layout.value("side", 0)), 0, 2);
      side_of[side_chat] = std::clamp(layout.value("chat_side", side_of[side_settings]), 0, 2);
      side_of[side_channels] = std::clamp(layout.value("channels_side", 2), 0, 2);
      side_of[side_debug] = std::clamp(layout.value("debug_side", 0), 0, 2);
      side_panel_height = layout.value("height", side_panel_height);
      stream_settings.settings_panel_width = layout.value("width", stream_settings.settings_panel_width);
      side_left_width = layout.value("left_width", 0.f);
      // a layout saved before Debug was a panel has one entry less: the ones it has are used
      if (layout.contains("lower") && layout["lower"].is_array() && layout["lower"].size() >= 3) {
        for (int panel = 0; panel < std::min<int>(side_panel_count, (int)layout["lower"].size()); ++panel) {
          side_lower[panel] = layout["lower"][panel].is_boolean() && layout["lower"][panel].get<bool>();
        }
      }
      if (layout.contains("split") && layout["split"].is_array() && layout["split"].size() == 3) {
        for (int side = 0; side < 3; ++side) {
          if (layout["split"][side].is_number()) {
            side_split[side] = std::clamp((f32_t)layout["split"][side].get<double>(), 0.15f, 0.85f);
          }
        }
      }
      window_handler.channels_list_height = layout.value("channels_list_height", 0.f);
      if (layout.contains("open") && layout["open"].is_array() && layout["open"].size() >= 3) {
        for (int panel = 0; panel < std::min<int>(side_panel_count, (int)layout["open"].size()); ++panel) {
          side_open[panel] = layout["open"][panel].is_boolean() && layout["open"][panel].get<bool>();
        }
      }
      if (layout.contains("hidden") && layout["hidden"].is_array() && layout["hidden"].size() == 3) {
        for (int side = 0; side < 3; ++side) {
          side_hidden[side] = layout["hidden"][side].is_boolean() && layout["hidden"][side].get<bool>();
        }
      }
    }
    sync_panels_shown();
  }

  void save_side_panel_layout() {
    fan::json layout;
    layout["settings_side"] = side_of[side_settings];
    layout["chat_side"] = side_of[side_chat];
    layout["channels_side"] = side_of[side_channels];
    layout["debug_side"] = side_of[side_debug];
    layout["height"] = side_panel_height;
    layout["width"] = stream_settings.settings_panel_width;
    layout["left_width"] = side_left_width;
    layout["channels_list_height"] = window_handler.channels_list_height;
    fan::json open = fan::json::array();
    for (int panel = 0; panel < side_panel_count; ++panel) {
      open.push_back(side_open[panel]);
    }
    layout["open"] = open;
    fan::json hidden = fan::json::array();
    for (int side = 0; side < 3; ++side) {
      hidden.push_back(side_hidden[side]);
    }
    layout["hidden"] = hidden;
    fan::json lower = fan::json::array();
    for (int panel = 0; panel < side_panel_count; ++panel) {
      lower.push_back(side_lower[panel]);
    }
    layout["lower"] = lower;
    fan::json split = fan::json::array();
    for (int side = 0; side < 3; ++side) {
      split.push_back(side_split[side]);
    }
    layout["split"] = split;
    write_to_config("side_panel", layout);
  }

  // something came in that the chat hasn't shown yet
  bool chat_unread() const {
    return !chat_showing() && ecps_backend.chat_revision.load() != chat_seen_revision &&
      ecps_backend.chat_revision.load() != ecps_backend.chat_history_revision.load() &&
      ecps_backend.chat_known(selected_channel_id);
  }

  void open_side_panel(int panel) {
    load_side_panel_layout();
    side_open[panel] = true;
    side_hidden[side_of[panel]] = false;
    front_of(panel) = panel;
    if (panel != side_channels) {
      side_front[3] = panel;
      // full screen shows it too, also when its panel was tucked away there
      fullscreen_panel_hidden = false;
    }
    if (panel == side_chat) {
      chat_focus_input = true;
    }
    sync_panels_shown();
    save_side_panel_layout();
  }
  void close_side_panel(int panel) {
    side_open[panel] = false;
    sync_panels_shown();
    save_side_panel_layout();
  }
  // the toolbar buttons: open their panel (or its tab), the same again closes it
  void toggle_side_panel(int panel) {
    load_side_panel_layout();
    if (panel_shown(panel)) {
      close_side_panel(panel);
    }
    else {
      open_side_panel(panel);
    }
  }

  // the chat icon of the stream toolbars, with a dot while there is something unread
  void render_side_chat_button(const char* id, f32_t size) {
    fan::vec2 at = gui::get_cursor_screen_pos();
    if (gui::icon_button(id, icon_e::chat, panel_shown(side_chat) ? fan::tr("Hide chat") : fan::tr("Chat"), size, icon_style_e::overlay)) {
      toggle_side_panel(side_chat);
    }
    if (panel_shown(side_chat)) {
      gui::active_mark(at, at + fan::vec2(size));
    }
    if (chat_unread()) {
      gui::get_window_draw_list()->AddCircleFilled(at + fan::vec2(size * 0.86f, size * 0.14f), size * 0.16f, 0xff4040ffu, 16);
    }
  }

  // the settings panel open on its Profile tab (a right click on your name at the top)
  bool settings_profile_requested = false;
  void open_profile_settings() {
    load_side_panel_layout();
    settings_search.clear();
    open_side_panel(side_settings);
    settings_profile_requested = true;
  }

  // the gear of the stream toolbars
  void render_side_settings_button(const char* id, f32_t size) {
    fan::vec2 at = gui::get_cursor_screen_pos();
    if (gui::icon_button(id, icon_e::gear, panel_shown(side_settings) ? fan::tr("Hide settings") : fan::tr("Settings"), size, icon_style_e::overlay)) {
      toggle_side_panel(side_settings);
    }
    if (panel_shown(side_settings)) {
      gui::active_mark(at, at + fan::vec2(size));
    }
  }

  // the arrows at the end of a panel's top line: the side becomes a strip of icons
  void render_side_collapse_button(int side, f32_t height) {
    fan::vec2 at = gui::get_cursor_screen_pos();
    bool clicked = gui::invisible_button("##side_collapse", fan::vec2(height, height));
    bool hovered = gui::is_item_hovered();
    auto* list = gui::get_window_draw_list();
    if (hovered) {
      list->AddRectFilled(at, at + fan::vec2(height, height), gui::tone::button_hover, height * 0.28f);
      gui::set_tooltip(fan::tr("Collapse to icons"));
    }
    fan::vec2 c = at + fan::vec2(height * 0.5f, height * 0.5f);
    f32_t arm = height * 0.16f;
    f32_t dir = side == 2 ? -1.f : 1.f;
    std::uint32_t ink = hovered ? 0xffffffffu : 0xffa0a0a0u;
    for (f32_t x : {-arm * 0.6f, arm * 0.6f}) {
      fan::vec2 tip = c + fan::vec2(x + dir * arm * 0.5f, 0.f);
      list->PathLineTo(tip + fan::vec2(-dir * arm, -arm));
      list->PathLineTo(tip);
      list->PathLineTo(tip + fan::vec2(-dir * arm, arm));
      list->PathStroke(ink, 0, 1.8f);
    }
    if (clicked) {
      side_hidden[side] = true;
      save_side_panel_layout();
    }
  }
  bool side_can_collapse(int panel) {
    return !is_fullscreen_stream && side_of[panel] != 1 && (!lower_of(panel) || panels_on(side_of[panel], 0).empty());
  }

  // the tabs at the top of a panel. Dragging a tab moves that panel, dragging the panel's edge to the side closes it,
  // the toolbar under the stream opens it again: no close button of its own
  void render_side_panel_header(const std::vector<int>& panels, int shown) {
    if (panels.empty()) {
      return;
    }
    f32_t height = gui::get_frame_height();
    // left and right: a button at the end makes the side a strip of icons
    int side = side_of[panels.front()];
    bool can_collapse = side_can_collapse(panels.front());
    bool alone = panels.size() == 1; // a title then, not a tab: nothing to choose
    f32_t collapse_room = can_collapse ? height + 4.f : 0.f;
    f32_t all_width = gui::get_content_region_avail().x - collapse_room - 4.f * (panels.size() - 1);
    f32_t even_width = std::max(all_width / panels.size(), 8.f);
    // no room for every name: only icons, the open one keeps its name when that fits beside them
    f32_t icon_size = height * 0.55f;
    bool narrow = false;
    for (int panel : panels) {
      narrow |= !alone && gui::calc_text_size(side_panel_name(panel)).x + icon_size + 14.f > even_width;
    }
    f32_t icon_width = std::min(height * 1.2f, even_width);
    f32_t open_width = std::max(all_width - icon_width * (panels.size() - 1), 8.f);
    bool open_named = gui::calc_text_size(side_panel_name(shown)).x + icon_size + 14.f <= open_width;
    for (std::size_t panel_index = 0; panel_index < panels.size(); ++panel_index) {
      int panel = panels[panel_index];
      bool selected = panel == shown;
      const char* text = side_panel_name(panel);
      bool named = !narrow || (selected && open_named);
      f32_t width = !narrow || !open_named ? even_width : selected ? open_width : icon_width;
      fan::vec2 at = gui::get_cursor_screen_pos();
      gui::push_id(panel);
      bool clicked = gui::invisible_button("##side_tab", fan::vec2(width, height));
      gui::pop_id();
      bool hovered = gui::is_item_hovered();
      if (hovered && !named) {
        gui::set_tooltip(text);
      }
      if (!is_fullscreen_stream && gui::is_item_active() && gui::is_mouse_dragging(0, 6.f)) {
        side_panel_moving = panel;
      }
      if (clicked && side_panel_moving < 0) {
        if (is_fullscreen_stream) {
          side_front[3] = panel;
        }
        else {
          front_of(panel) = panel;
        }
        if (panel == side_chat) {
          chat_focus_input = true;
        }
      }
      auto* list = gui::get_window_draw_list();
      if (f32_t hot = gui::slide_to(("##tab_hot" + std::to_string(panel)).c_str(), hovered && !alone ? 1.f : 0.f); hot > 0.f) {
        list->AddRectFilled(at, at + fan::vec2(width, height), gui::faded(gui::tone::hover, hot), height * 0.3f);
      }
      std::string shown_text = named ? gui::fit_title(text, std::max(width - icon_size - 14.f, 10.f)) : std::string();
      f32_t content = named ? icon_size + 6.f + gui::calc_text_size(shown_text).x : icon_size;
      fan::vec2 start = at + fan::vec2(alone ? 6.f : std::max((width - content) * 0.5f, named ? 4.f : 0.f), 0);
      if (selected && !alone) {
        gui::tab_underline(fan::vec2(start.x, at.y), fan::vec2(start.x + content, at.y + height));
      }
      std::uint32_t ink = selected || hovered ? 0xffffffffu : 0xffa0a0a0u;
      icon_e icon = side_panel_icon(panel);
      gui::draw_icon(list, icon, start + fan::vec2(icon_size * 0.5f, height * 0.5f), icon_size, ink);
      list->AddText(start + fan::vec2(icon_size + 6.f, (height - gui::get_font_size()) * 0.5f), ink, shown_text.c_str());
      if (panel == side_chat && chat_unread()) {
        list->AddCircleFilled(start + fan::vec2(content + 7.f, height * 0.3f), 3.5f, 0xff4040ffu, 12);
      }
      if (panel_index + 1 < panels.size() || can_collapse) {
        gui::same_line(0, 4.f);
      }
    }
    if (can_collapse) {
      render_side_collapse_button(side, height);
    }
    gui::spacing();
  }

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
  void render_side_strip(fan::vec2 size, int side, f32_t glass_width) {
    fan::vec2 at = gui::get_cursor_screen_pos();
    auto* list = gui::get_window_draw_list();
    f32_t button = gui::get_frame_height();
    fan::vec2 glass_at = side == 0 ? fan::vec2(at.x + size.x - glass_width, at.y) : at;
    docked_glass(list, glass_at, glass_at + fan::vec2(glass_width, size.y), side, true);
    f32_t y = at.y + 8.f;
    for (int panel : panels_docked(side)) {
      if (y + button > at.y + size.y) {
        break;
      }
      icon_e icon = side_panel_icon(panel);
      fan::vec2 button_at(at.x + (size.x - button) * 0.5f, y);
      gui::set_cursor_screen_pos(button_at);
      gui::push_id(panel);
      bool clicked = gui::icon_button("##side_strip", icon, side_panel_name(panel), button);
      gui::pop_id();
      if (panel == side_chat && chat_unread()) {
        list->AddCircleFilled(button_at + fan::vec2(button * 0.84f, button * 0.16f), button * 0.13f, 0xff4040ffu, 12);
      }
      if (clicked) {
        open_side_panel(panel);
      }
      y += button + 6.f;
    }
  }


  // while a tab is dragged: where it would go, and on release it goes there
  void render_side_panel_drop();


  bool chat_showing() const {
    return std::chrono::steady_clock::now() - chat_tab_seen_at < std::chrono::milliseconds(250);
  }

  // the day a message is from, counted so two days compare. Days since 1970 in local time
  static std::int64_t chat_day(std::int64_t time) {
    std::time_t t = (std::time_t)time;
    std::tm local{};
  #if defined(_WIN32)
    localtime_s(&local, &t);
  #else
    localtime_r(&t, &local);
  #endif
    return std::chrono::sys_days(std::chrono::year(local.tm_year + 1900) / (local.tm_mon + 1) / local.tm_mday).time_since_epoch().count();
  }
  static std::string chat_day_label(std::int64_t time) {
    std::int64_t day = chat_day(time);
    std::int64_t today = chat_day((std::int64_t)std::time(nullptr));
    if (day == today) {
      return fan::tr("Today");
    }
    if (day == today - 1) {
      return fan::tr("Yesterday");
    }
    std::chrono::year_month_day date{std::chrono::sys_days(std::chrono::days(day))};
    static const char* const months[] = {"{} January", "{} February", "{} March", "{} April", "{} May", "{} June", "{} July",
      "{} August", "{} September", "{} October", "{} November", "{} December"};
    std::string label = fan::tr(months[(unsigned)date.month() - 1]);
    if (std::size_t place = label.find("{}"); place != std::string::npos) {
      label.replace(place, 2, std::to_string((unsigned)date.day()));
    }
    // the year only when it is another one
    std::chrono::year_month_day now{std::chrono::sys_days(std::chrono::days(today))};
    return now.year() == date.year() ? label : label + " " + std::to_string((int)date.year());
  }
  static std::string chat_time_label(std::int64_t time) {
    std::time_t t = (std::time_t)time;
    std::tm local{};
  #if defined(_WIN32)
    localtime_s(&local, &t);
  #else
    localtime_r(&t, &local);
  #endif
    char buffer[16];
    std::strftime(buffer, sizeof(buffer), "%H:%M", &local);
    return buffer;
  }

  static std::string chat_size_label(std::uintmax_t bytes) {
    const char* units[] = {"B", "KB", "MB", "GB"};
    double value = (double)bytes;
    int unit = 0;
    while (value >= 1024.0 && unit < 3) {
      value /= 1024.0;
      ++unit;
    }
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), unit == 0 ? "%.0f %s" : "%.1f %s", value, units[unit]);
    return buffer;
  }

  // files into the chat: offered to everyone else in the channel, one line in the chat for each
  // a still picture that WebP can make smaller: not a GIF (it may move) and not WebP already
  static bool chat_compressible_picture(const std::string& path) {
    std::string extension = std::filesystem::path(path).extension().string();
    for (auto& c : extension) {
      c = (char)std::tolower((unsigned char)c);
    }
    return extension == ".png" || extension == ".jpg" || extension == ".jpeg" || extension == ".bmp" || extension == ".tga";
  }

  // the WebP copy of a picture next to the other chat pictures, or the picture itself when that fails or isn't smaller
  static std::string chat_compress_picture(const std::string& path, int quality) {
    auto image = ecps_load_image(path);
    if (!image || !image->valid() || (image->channels != 3 && image->channels != 4)) {
      fan::print("picture: " + ecps_backend_t::file_utf8(ecps_backend_t::file_fs_path(path).filename()) +
        " sent as it is, it could not be read for WebP");
      return path;
    }
    std::size_t pixels = (std::size_t)image->size.x * image->size.y;
    std::vector<std::uint8_t> rgba(pixels * 4);
    if (image->channels == 4) {
      std::memcpy(rgba.data(), image->data.get(), rgba.size());
    }
    else {
      fan::image::convert_channels(image->data.get(), rgba.data(), pixels, 3, 4);
    }
    std::filesystem::path source = ecps_backend_t::file_fs_path(path);
    // a name of its own: an earlier one of the same name may still be on its way
    std::filesystem::path folder = ecps_backend_t::file_fs_path(chat_picture_folder());
    std::filesystem::path target = folder / source.stem();
    target += ".webp";
    std::error_code exists_ec;
    for (int i = 1; std::filesystem::exists(target, exists_ec) && i < 1000; ++i) {
      target = folder / source.stem();
      target += "-" + std::to_string(i) + ".webp";
    }
    std::string target_utf8 = ecps_backend_t::file_utf8(target);
    std::error_code ec;
    std::uintmax_t before = std::filesystem::file_size(source, ec);
    std::string name = ecps_backend_t::file_utf8(source.filename());
    // lossy at the quality picked; a screenshot of text or a window is often smaller as a PNG than that, then
    // lossless WebP, which is still smaller than the PNG. The smallest goes, the picture itself when neither is
    fan::vec2 size((f32_t)image->size.x, (f32_t)image->size.y);
    std::uint8_t* lossy = nullptr;
    std::uint8_t* lossless = nullptr;
    std::size_t lossy_size = fan::webp::encode_rgba(rgba.data(), size, (f32_t)quality, &lossy);
    std::size_t lossless_size = 0;
    if (!lossy_size || lossy_size >= before) {
      lossless_size = fan::webp::encode_lossless_rgba(rgba.data(), size, &lossless);
    }
    bool use_lossless = lossless_size && (!lossy_size || lossless_size < lossy_size);
    std::uint8_t* best = use_lossless ? lossless : lossy;
    std::size_t best_size = use_lossless ? lossless_size : lossy_size;
    bool written = false;
    if (best && best_size && best_size < before) {
      written = fan::io::file::write(target_utf8, std::string((const char*)best, best_size), std::ios_base::binary);
    }
    if (lossy) {
      fan::webp::free_image(lossy);
    }
    if (lossless) {
      fan::webp::free_image(lossless);
    }
    if (!written) {
      fan::print("picture: " + name + " sent as it is, WebP would not make it smaller (" + std::to_string(before / 1024) + " KB)");
      std::filesystem::remove(target, ec);
      return path;
    }
    fan::print("picture: " + name + " " + std::to_string(before / 1024) + " KB -> " + std::to_string(best_size / 1024) +
      " KB WebP " + (use_lossless ? std::string("(lossless, smaller than lossy for this one)") : "quality " + std::to_string(quality)));
    return target_utf8;
  }

  // compressed pictures that are ready go out now
  void chat_send_compressed_done() {
    std::vector<compressed_send_t> done;
    {
      std::lock_guard<std::mutex> lock(compressed_mutex);
      done.swap(compressed_done);
    }
    for (auto& item : done) {
      chat_send_files_now(item.channel_id, { item.path });
    }
  }

  void chat_send_files(ecps_backend_t::Protocol_ChannelID_t channel_id, const std::vector<std::string>& paths) {
    if (!picture_compress_asked && std::any_of(paths.begin(), paths.end(), chat_compressible_picture)) {
      // asked once: these wait for the answer, more sent meanwhile join them
      picture_ask_channel = channel_id;
      picture_ask_paths.insert(picture_ask_paths.end(), paths.begin(), paths.end());
      picture_ask_requested = true;
      return;
    }
    if (!picture_compress) {
      chat_send_files_now(channel_id, paths);
      return;
    }
    std::vector<std::string> now;
    std::vector<std::string> pictures;
    for (const auto& path : paths) {
      (chat_compressible_picture(path) ? pictures : now).push_back(path);
    }
    chat_send_files_now(channel_id, now);
    if (pictures.empty()) {
      return;
    }
    // a big picture takes a moment to encode: a short worker of its own, like a pasted picture's save, so the
    // window doesn't stop meanwhile. It ends when they are done
    std::thread([this, channel_id, pictures, quality = std::clamp(picture_quality, 1, 100)] {
      worker_thread_scope_t worker_scope; // closing waits for it
      for (const auto& path : pictures) {
        if (app_stopping.load()) {
          return;
        }
        std::string sent = chat_compress_picture(path, quality);
        std::lock_guard<std::mutex> lock(compressed_mutex);
        compressed_done.push_back({ channel_id, std::move(sent) });
      }
    }).detach();
  }

  void chat_send_files_now(ecps_backend_t::Protocol_ChannelID_t channel_id, const std::vector<std::string>& paths) {
    auto peers = drop_peers(channel_id);
    for (const auto& path : paths) {
      std::error_code ec;
      if (!std::filesystem::is_regular_file(path, ec)) {
        continue;
      }
      // the line first: the others take an offer without asking when its line is in the chat
      std::string name = ecps_backend_t::file_utf8(ecps_backend_t::file_fs_path(path).filename());
      chat_sent_files[name] = path;
      chat_remember_file(name, path);
      std::string line = "[file] " + name + " (" +
        chat_size_label(std::filesystem::file_size(ecps_backend_t::file_fs_path(path), ec)) + ")" +
        (peers.empty() ? "  - nobody else here to send it to" : "");
      backend_queue([channel_id, line]() -> fan::event::task_t {
        return ecps_backend.send_chat(channel_id, line);
      });
      for (const auto& peer : peers) {
        backend_queue([channel_id, peer = peer.session_id, path]() -> fan::event::task_t {
          return ecps_backend.send_file(channel_id, peer, path);
        });
      }
    }
  }

  // a line of only whitespace, like pressing Enter in an empty box, is not a message
  static bool chat_has_text_content(const std::string& text) {
    return text.find_first_not_of(" \t\r\n\v\f") != std::string::npos;
  }

  // a message, or a .txt file when it is too long for one
  void chat_send_text(ecps_backend_t::Protocol_ChannelID_t channel_id, const std::string& text) {
    if (!chat_has_text_content(text)) {
      return;
    }
    if (text.size() <= chat_inline_max) {
      backend_queue([channel_id, text]() -> fan::event::task_t {
        return ecps_backend.send_chat(channel_id, text);
      });
      return;
    }
    chat_send_files(channel_id, { chat_text_to_file(text) });
  }

  // text too long for one message, written to a .txt file to go as a file
  std::string chat_text_to_file(const std::string& text) {
    std::error_code ec;
    auto folder = std::filesystem::temp_directory_path(ec) / "ecps";
    std::filesystem::create_directories(folder, ec);
    auto path = folder / ("message-" + std::to_string((long long)std::time(nullptr)) + ".txt");
    {
      std::ofstream out(path, std::ios::binary);
      out << text;
    }
    return path.string();
  }

  // Files waiting above the input, pictures shown small: they go with Enter or Send, together with the text, and
  // the x takes one out again. Pasted, dropped and attached files all wait here first
  void render_chat_pending_files();


  // the files on the clipboard: Explorer's copied files on Windows, file:// lines or paths elsewhere. A picture is
  // saved in the background (clipboard_image_begin), it joins the pending files when it is done
  std::vector<std::string> chat_clipboard_files() {
    std::vector<std::string> paths;
  #if defined(_WIN32)
    paths = clipboard_file_paths();
    if (!paths.empty()) {
      return paths;
    }
  #endif
    std::string text = engine.window.get_clipboard();
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) {
      while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) {
        line.pop_back();
      }
      if (line.empty()) {
        continue;
      }
      if (line.rfind("file://", 0) == 0) {
        line = line.substr(7);
        // %20 and the like
        std::string decoded;
        for (std::size_t i = 0; i < line.size(); ++i) {
          if (line[i] == '%' && i + 2 < line.size() && std::isxdigit((unsigned char)line[i + 1]) && std::isxdigit((unsigned char)line[i + 2])) {
            decoded += (char)std::stoi(line.substr(i + 1, 2), nullptr, 16);
            i += 2;
          }
          else {
            decoded += line[i];
          }
        }
        line = decoded;
      }
      std::error_code ec;
      if (!std::filesystem::is_regular_file(line, ec)) {
        return {};
      }
      paths.push_back(line);
    }
    return paths;
  }

  void render_chat_tab(ecps_backend_t::Protocol_ChannelID_t channel_id);


  // ---- the page a phone on the same network sends pictures from ------------------------------------------------
  bool phone_upload_enabled = false;
  bool phone_upload_started = false;
  bool phone_upload_popup_requested = false;
  std::string phone_upload_token;
  std::string phone_upload_url;

  void update_phone_upload();


  void render_phone_upload_popup();

