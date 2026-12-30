// The parts of the chat that gui_chat.cpp draws with: texts, links, pictures, translation (gui/chat.h)
#include "gui_std.h" // precompiled, first
#include "ecps_app.h"

// ---- gui/chat.h

std::string render_thread_t::ecps_gui_t::utf8_of_codepoint(std::uint32_t c) {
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

const std::vector<std::pair<const char*, std::uint32_t>>& render_thread_t::ecps_gui_t::emoji_shortcodes() {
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

std::string render_thread_t::ecps_gui_t::chat_expand_shortcodes(const std::string& text) {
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

bool render_thread_t::ecps_gui_t::chat_link_at(const std::string& s, std::size_t at, std::size_t& end) {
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

void render_thread_t::ecps_gui_t::chat_wrap(chat_wrapped_t& wrapped, const std::string& text, f32_t width) {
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

auto render_thread_t::ecps_gui_t::chat_parse_tag(const std::string& text) -> chat_tag_t {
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

std::string render_thread_t::ecps_gui_t::chat_snippet(const std::string& text, std::size_t max) {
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

auto render_thread_t::ecps_gui_t::chat_pins(const std::vector<ecps_backend_t::chat_message_t>& messages) -> std::vector<chat_pin_t> {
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

const char* render_thread_t::ecps_gui_t::chat_translation_backend_name(int backend) {
    static const char* names[] = { "Google Translate", "Lingva API", "MyMemory API", "Dummy (Rate Limit Test)" };
    return names[std::clamp(backend, 0, (int)chat_translation_backend_count - 1)];
  }

auto render_thread_t::ecps_gui_t::chat_translation_languages() -> const std::vector<chat_translation_language_t>& {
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

std::string render_thread_t::ecps_gui_t::chat_translation_language_name(const std::string& code) {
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

std::string render_thread_t::ecps_gui_t::chat_translation_user_key(const std::string& name) {
    std::size_t from = name.find_first_not_of(" \t\r\n");
    std::size_t to = name.find_last_not_of(" \t\r\n");
    std::string key = from == std::string::npos ? std::string() : name.substr(from, to - from + 1);
    for (auto& c : key) {
      c = (char)std::tolower((unsigned char)c);
    }
    return key;
  }

auto render_thread_t::ecps_gui_t::profile_picture_t::at_size(f32_t size) -> fan::graphics::image_t& {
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

void render_thread_t::ecps_gui_t::chat_add_line(std::string text, std::string after, bool whole, fan::vec2 min, fan::vec2 max) {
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

int render_thread_t::ecps_gui_t::chat_line_index(std::uint64_t key) const {
    for (std::size_t i = 0; i < chat_lines.size(); ++i) {
      if (chat_lines[i].key == key) {
        return (int)i;
      }
    }
    return -1;
  }

f32_t render_thread_t::ecps_gui_t::chat_prefix_width(const chat_line_t& line, std::size_t at) {
    if (at == 0) {
      return 0.f;
    }
    if (line.whole || at >= line.text.size()) {
      return line.max.x - line.min.x;
    }
    return gui::calc_text_size(line.text.substr(0, at)).x;
  }

auto render_thread_t::ecps_gui_t::chat_hit(fan::vec2 m) const -> chat_mark_t {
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

bool render_thread_t::ecps_gui_t::chat_mark_range(int& a, std::size_t& a_at, int& b, std::size_t& b_at) const {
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

std::string render_thread_t::ecps_gui_t::chat_marked_text() const {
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

void render_thread_t::ecps_gui_t::chat_remember_file(const std::string& name, const std::string& path) {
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

std::string render_thread_t::ecps_gui_t::chat_remembered_file(const std::string& name) {
    if (!config.contains("chat_files") || !config["chat_files"].contains(name)) {
      return {};
    }
    std::string path = config["chat_files"][name].get<std::string>();
    std::error_code ec;
    return std::filesystem::exists(ecps_backend_t::file_fs_path(path), ec) ? path : std::string();
  }

bool render_thread_t::ecps_gui_t::chat_announced(const ecps_backend_t::file_transfer_view_t& v) const {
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

auto render_thread_t::ecps_gui_t::chat_picture_for(const std::string& path) -> chat_picture_t& {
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
        picture.image = owner->engine.image_load(info, smooth_image());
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

bool render_thread_t::ecps_gui_t::chat_is_picture_name(const std::string& name) {
    std::string extension = std::filesystem::path(name).extension().string();
    for (auto& c : extension) {
      c = (char)std::tolower((unsigned char)c);
    }
    return extension == ".png" || extension == ".jpg" || extension == ".jpeg" || extension == ".gif" ||
      extension == ".bmp" || extension == ".webp" || extension == ".tga";
  }

std::string render_thread_t::ecps_gui_t::chat_picture_folder() {
    std::error_code ec;
    auto folder = std::filesystem::temp_directory_path(ec) / "ecps" / "chat_pictures";
    std::filesystem::create_directories(folder, ec);
    return ecps_backend_t::file_utf8(folder);
  }

std::string render_thread_t::ecps_gui_t::chat_save_name(const std::string& source) {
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

std::string render_thread_t::ecps_gui_t::chat_save_folder() {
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

bool render_thread_t::ecps_gui_t::chat_write_webp(const std::string& source, const std::filesystem::path& to, int quality) {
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

void render_thread_t::ecps_gui_t::chat_save_copy(const std::string& source) {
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

void render_thread_t::ecps_gui_t::chat_copy_picture(const std::string& path) {
  #if defined(_WIN32)
    void* window = (void*)owner->engine.window.get_win32_handle();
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

void render_thread_t::ecps_gui_t::chat_picture_menu_items(const std::string& path, std::uint32_t message_id, bool in_viewer) {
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

void render_thread_t::ecps_gui_t::chat_view_picture(const std::string& path, std::uint32_t message_id) {
    chat_viewer_path = path;
    chat_viewer_message = message_id;
    chat_viewer_zoom = 1.f;
    chat_viewer_offset = 0;
    chat_viewer_wheel = 0.f;
  }

const char* render_thread_t::ecps_gui_t::side_panel_name(int panel) {
    return panel == side_chat ? fan::tr("Chat") : panel == side_channels ? fan::tr("Channels") :
      panel == side_debug ? fan::tr("Debug") : fan::tr("Settings");
  }

auto render_thread_t::ecps_gui_t::side_panel_icon(int panel) -> icon_e {
    return panel == side_chat ? icon_e::chat : panel == side_channels ? icon_e::server :
      panel == side_debug ? icon_e::chip : icon_e::gear;
  }

std::vector<int> render_thread_t::ecps_gui_t::panels_docked(int side) {
    std::vector<int> out;
    for (int panel = 0; panel < side_panel_count; ++panel) {
      if (side_open[panel] && side_of[panel] == side) {
        out.push_back(panel);
      }
    }
    return out;
  }

std::vector<int> render_thread_t::ecps_gui_t::panels_on(int side, int group) {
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

int render_thread_t::ecps_gui_t::side_shown(int side, int group) {
    auto panels = panels_on(side, side < 0 ? -1 : group);
    if (panels.empty()) {
      return -1;
    }
    int front = side < 0 ? side_front[3] : group == 1 ? side_front_lower[side] : side_front[side];
    return std::find(panels.begin(), panels.end(), front) != panels.end() ? front : panels.front();
  }

bool render_thread_t::ecps_gui_t::panel_shown(int panel) {
    return side_open[panel] && ((!side_away[side_of[panel]] && side_shown(side_of[panel], (int)lower_of(panel)) == panel) ||
      (panel != side_channels && is_fullscreen_stream && !fullscreen_panel_hidden && side_shown(-1) == panel) ||
      (panel != side_channels && is_fullscreen_stream && side_shown(-2) == panel));
  }

void render_thread_t::ecps_gui_t::load_side_panel_layout() {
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
      if (layout.contains("unpinned") && layout["unpinned"].is_array() && layout["unpinned"].size() == 3) {
        for (int side = 0; side < 3; ++side) {
          side_unpinned[side] = layout["unpinned"][side].is_boolean() && layout["unpinned"][side].get<bool>();
        }
      }
    }
    sync_panels_shown();
  }

void render_thread_t::ecps_gui_t::save_side_panel_layout() {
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
    fan::json unpinned = fan::json::array();
    for (int side = 0; side < 3; ++side) {
      unpinned.push_back(side_unpinned[side]);
    }
    layout["unpinned"] = unpinned;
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

bool render_thread_t::ecps_gui_t::chat_unread() const {
    return !chat_showing() && ecps_backend.chat_revision.load() != chat_seen_revision &&
      ecps_backend.chat_revision.load() != ecps_backend.chat_history_revision.load() &&
      ecps_backend.chat_known(selected_channel_id);
  }

void render_thread_t::ecps_gui_t::open_side_panel(int panel) {
    load_side_panel_layout();
    side_open[panel] = true;
    side_hidden[side_of[panel]] = false;
    side_called[side_of[panel]] = true;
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

void render_thread_t::ecps_gui_t::close_side_panel(int panel) {
    side_open[panel] = false;
    sync_panels_shown();
    save_side_panel_layout();
  }

void render_thread_t::ecps_gui_t::toggle_side_panel(int panel) {
    load_side_panel_layout();
    if (panel_shown(panel)) {
      close_side_panel(panel);
    }
    else {
      open_side_panel(panel);
    }
  }

void render_thread_t::ecps_gui_t::render_side_chat_button(const char* id, f32_t size) {
    fan::vec2 at = gui::get_cursor_screen_pos();
    if (gui::icon_button(id, icon_e::chat, panel_shown(side_chat) ? fan::tr("Hide chat") : fan::tr("Chat"), size, icon_style_e::overlay)) {
      toggle_side_panel(side_chat);
    }
    if (panel_shown(side_chat)) {
      gui::active_mark(at, at + fan::vec2(size));
    }
    if (chat_unread()) {
      gui::get_window_draw_list()->add_circle_filled(at + fan::vec2(size * 0.86f, size * 0.14f), size * 0.16f, 0xff4040ffu, 16);
    }
  }

void render_thread_t::ecps_gui_t::open_profile_settings() {
    load_side_panel_layout();
    settings_search.clear();
    open_side_panel(side_settings);
    settings_profile_requested = true;
  }

void render_thread_t::ecps_gui_t::render_side_settings_button(const char* id, f32_t size) {
    fan::vec2 at = gui::get_cursor_screen_pos();
    if (gui::icon_button(id, icon_e::gear, panel_shown(side_settings) ? fan::tr("Hide settings") : fan::tr("Settings"), size, icon_style_e::overlay)) {
      toggle_side_panel(side_settings);
    }
    if (panel_shown(side_settings)) {
      gui::active_mark(at, at + fan::vec2(size));
    }
  }

bool render_thread_t::ecps_gui_t::update_side_peek(int side, f32_t width) {
    bool over = side_unpinned[side] && width > 0.f;
    std::uint64_t now = fan::event::now();
    fan::vec2 m = gui::get_io().MousePos;
    f32_t distance = side == 2 ? m.x - side_view_min.x : side_view_max.x - m.x;
    bool out = side_peek[side] > 0.05f;
    // the window's bottom corner brings it, once it is there all of it keeps it. Along the whole edge it came whenever the
    // mouse passed there. A game played on the other computer has
    // the mouse for itself, and something dragged to the edge doesn't call it
    bool near_edge = distance >= -2.f && distance <= (out ? width + 12.f : side_corner) && m.y >= (out ? side_view_min.y : side_view_max.y - side_corner) && m.y <= side_view_max.y + 2.f &&
      !input_forward.game && (out || !fan::window::is_mouse_down(0));
    if (side_dropped[side]) {
      side_dropped[side] = over && (out || (distance >= -2.f && distance <= side_corner + 8.f));
      near_edge = false;
    }
    if (near_edge || (side_called[side] && fan::window::is_mouse_clicked(0))) {
      side_called[side] = false;
    }
    bool held = side_in_use[side] || side_split_resizing || side_panel_moving >= 0 || side_strip_dragging == side || (side_panel_resizing && side_resizing_side == side) ||
      (out && gui::is_any_popup_open());
    if (!over || near_edge || held || side_called[side]) {
      side_keep_until[side] = now + 500'000'000ull;
    }
    if (!over) {
      side_called[side] = false;
    }
    side_away[side] = now >= side_keep_until[side];
    side_in_use[side] = false; // the side says it again when it is drawn
    gui::approach(side_peek[side], side_away[side] ? 0.f : 1.f, 16.f, 0.004f);
    if (width > 0.f) {
      gui::approach(side_room[side], over ? 0.f : 1.f, 16.f, 0.004f);
    }
    else {
      side_room[side] = side_unpinned[side] ? 0.f : 1.f; // nothing there: what opens next doesn't move the stream
    }
    return over;
  }

void render_thread_t::ecps_gui_t::tuck_side_away(int side) {
    side_unpinned[side] = true;
    side_dropped[side] = true;
    side_called[side] = false;
    side_keep_until[side] = 0;
    save_side_panel_layout();
  }

void render_thread_t::ecps_gui_t::render_side_strip_drag(const char* id, fan::vec2 size, int side) {
    if (size.x < 1.f || size.y < 1.f) {
      return;
    }
    fan::vec2 at = gui::get_cursor_screen_pos();
    gui::push_id(side);
    gui::invisible_button(id, size);
    gui::pop_id();
    bool active = gui::is_item_active();
    if (gui::is_item_hovered() || active) {
      gui::set_mouse_cursor(gui::mouse_cursor_resize_ew);
    }
    f32_t x = gui::get_io().MousePos.x;
    f32_t distance = side == 2 ? x - side_view_min.x : side_view_max.x - x;
    f32_t smallest = 250.f;
    bool away = distance < side_strip_width() * 0.4f, open = distance > smallest * 0.6f;
    if (active && gui::is_mouse_dragging(0, 4.f)) {
      side_strip_dragging = side;
      if (away) {
        gui::set_tooltip(fan::tr("Let go to hide it. The mouse in the bottom corner brings it back"));
      }
      else if (open) {
        gui::set_tooltip(fan::tr("Let go to open it"));
      }
    }
    else if (side_strip_dragging == side && !active) {
      side_strip_dragging = -1;
      if (away) {
        tuck_side_away(side);
      }
      else if (open) {
        (side == 0 ? stream_settings.settings_panel_width : side_left_width) =
          std::clamp(distance, smallest, std::max(smallest, (side_view_max.x - side_view_min.x) * 0.7f));
        side_hidden[side] = false;
        save_side_panel_layout();
      }
    }
    if (side_strip_dragging == side && away) {
      f32_t line = side == 2 ? side_view_min.x : side_view_max.x - 2.f;
      gui::get_foreground_draw_list()->add_rect_filled(fan::vec2(line, side_view_min.y), fan::vec2(line + 2.f, side_view_max.y), 0xff4040ffu);
    }
    gui::set_cursor_screen_pos(at);
  }

void render_thread_t::ecps_gui_t::render_side_pin_button(int side, f32_t height) {
    if (!side_unpinned[side]) {
      return;
    }
    fan::vec2 at = gui::get_cursor_screen_pos();
    gui::push_id(side);
    bool clicked = gui::icon_button("##side_pin", icon_e::pin, fan::tr("Pin: keep it open"), height);
    gui::pop_id();
    if (clicked) {
      side_unpinned[side] = false;
      save_side_panel_layout();
    }
    gui::set_cursor_screen_pos(at + fan::vec2(height + 4.f, 0.f));
  }

void render_thread_t::ecps_gui_t::render_side_collapse_button(int side, f32_t height) {
    render_side_pin_button(side, height);
    fan::vec2 at = gui::get_cursor_screen_pos();
    bool clicked = gui::invisible_button("##side_collapse", fan::vec2(height, height));
    bool hovered = gui::is_item_hovered();
    auto* list = gui::get_window_draw_list();
    if (hovered) {
      list->add_rect_filled(at, at + fan::vec2(height, height), gui::tone::button_hover, height * 0.28f);
      gui::set_tooltip(fan::tr("Collapse to icons"));
    }
    fan::vec2 c = at + fan::vec2(height * 0.5f, height * 0.5f);
    f32_t arm = height * 0.16f;
    f32_t dir = side == 2 ? -1.f : 1.f;
    std::uint32_t ink = hovered ? 0xffffffffu : 0xffa0a0a0u;
    for (f32_t x : {-arm * 0.6f, arm * 0.6f}) {
      fan::vec2 tip = c + fan::vec2(x + dir * arm * 0.5f, 0.f);
      list->path_line_to(tip + fan::vec2(-dir * arm, -arm));
      list->path_line_to(tip);
      list->path_line_to(tip + fan::vec2(-dir * arm, arm));
      list->path_stroke(ink, 0, 1.8f);
    }
    if (clicked) {
      side_hidden[side] = true;
      save_side_panel_layout();
    }
  }

void render_thread_t::ecps_gui_t::render_side_panel_header(const std::vector<int>& panels, int shown) {
    if (panels.empty()) {
      return;
    }
    f32_t height = gui::get_frame_height();
    // left and right: a button at the end makes the side a strip of icons
    int side = side_of[panels.front()];
    bool can_collapse = side_can_collapse(panels.front());
    bool alone = panels.size() == 1; // a title then, not a tab: nothing to choose
    f32_t collapse_room = can_collapse ? side_buttons_width(side, height) + 4.f : 0.f;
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
        list->add_rect_filled(at, at + fan::vec2(width, height), gui::faded(gui::tone::hover, hot), height * 0.3f);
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
      list->add_text(start + fan::vec2(icon_size + 6.f, (height - gui::get_font_size()) * 0.5f), ink, shown_text.c_str());
      if (panel == side_chat && chat_unread()) {
        list->add_circle_filled(start + fan::vec2(content + 7.f, height * 0.3f), 3.5f, 0xff4040ffu, 12);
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

void render_thread_t::ecps_gui_t::render_side_strip(fan::vec2 size, int side, f32_t glass_width) {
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
        list->add_circle_filled(button_at + fan::vec2(button * 0.84f, button * 0.16f), button * 0.13f, 0xff4040ffu, 12);
      }
      if (clicked) {
        open_side_panel(panel);
      }
      y += button + 6.f;
    }
    f32_t pin_y = at.y + size.y - button - 8.f;
    // held anywhere under its icons, or by its inner edge like a panel
    gui::set_cursor_screen_pos(fan::vec2(at.x, y));
    render_side_strip_drag("##side_strip_drag", fan::vec2(size.x, (side_unpinned[side] ? pin_y - 6.f : at.y + size.y) - y), side);
    if (y <= pin_y) {
      gui::set_cursor_screen_pos(fan::vec2(at.x + (size.x - button) * 0.5f, pin_y));
      render_side_pin_button(side, button);
    }
  }

std::int64_t render_thread_t::ecps_gui_t::chat_day(std::int64_t time) {
    std::time_t t = (std::time_t)time;
    std::tm local{};
  #if defined(_WIN32)
    localtime_s(&local, &t);
  #else
    localtime_r(&t, &local);
  #endif
    return std::chrono::sys_days(std::chrono::year(local.tm_year + 1900) / (local.tm_mon + 1) / local.tm_mday).time_since_epoch().count();
  }

std::string render_thread_t::ecps_gui_t::chat_day_label(std::int64_t time) {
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

std::string render_thread_t::ecps_gui_t::chat_time_label(std::int64_t time) {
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

std::string render_thread_t::ecps_gui_t::chat_size_label(std::uintmax_t bytes) {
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

bool render_thread_t::ecps_gui_t::chat_compressible_picture(const std::string& path) {
    std::string extension = std::filesystem::path(path).extension().string();
    for (auto& c : extension) {
      c = (char)std::tolower((unsigned char)c);
    }
    return extension == ".png" || extension == ".jpg" || extension == ".jpeg" || extension == ".bmp" || extension == ".tga";
  }

std::string render_thread_t::ecps_gui_t::chat_compress_picture(const std::string& path, int quality) {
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

void render_thread_t::ecps_gui_t::chat_send_compressed_done() {
    std::vector<compressed_send_t> done;
    {
      std::lock_guard<std::mutex> lock(compressed_mutex);
      done.swap(compressed_done);
    }
    for (auto& item : done) {
      chat_send_files_now(item.channel_id, { item.path });
    }
  }

void render_thread_t::ecps_gui_t::chat_send_files(ecps_backend_t::Protocol_ChannelID_t channel_id, const std::vector<std::string>& paths) {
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

void render_thread_t::ecps_gui_t::chat_send_files_now(ecps_backend_t::Protocol_ChannelID_t channel_id, const std::vector<std::string>& paths) {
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

void render_thread_t::ecps_gui_t::chat_send_text(ecps_backend_t::Protocol_ChannelID_t channel_id, const std::string& text) {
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

std::string render_thread_t::ecps_gui_t::chat_text_to_file(const std::string& text) {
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

std::vector<std::string> render_thread_t::ecps_gui_t::chat_clipboard_files() {
    std::vector<std::string> paths;
  #if defined(_WIN32)
    paths = clipboard_file_paths();
    if (!paths.empty()) {
      return paths;
    }
  #endif
    std::string text = owner->engine.window.get_clipboard();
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