// The log on disk and the logs of others (log_capture.h, remote_logs.h)
#include "gui_std.h" // precompiled, first
#include "ecps_system.h"
#include "ecps_core.h"

// ---- log_capture.h

void log_capture_t::start() {
    if (started) {
      return;
    }
    started = true;
#if defined(_WIN32)
    // a windowed build (releases): no console, so what is printed goes to a file. The working folder is the exe's
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (out == nullptr || out == INVALID_HANDLE_VALUE) {
      // After an update the new run starts while the old one still writes its last lines. It removed the .prev
      // file, could not rename the open log, then cut the log to nothing under the old run, which wrote on at its
      // own place (a long gap of empty bytes, the update's lines lost). Now: the log is opened so that it can be
      // renamed while open (the old run's last lines follow it into .prev), the rename replaces .prev in one step
      // (no .prev lost when it fails), and when it can not be renamed (a version before this one has it open)
      // the new run adds to its end instead of cutting it
      bool moved = MoveFileExW(L"ecps_log.txt", L"ecps_log.prev.txt", MOVEFILE_REPLACE_EXISTING) != 0;
      HANDLE handle = CreateFileW(L"ecps_log.txt", FILE_APPEND_DATA | SYNCHRONIZE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, moved ? CREATE_ALWAYS : OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL, nullptr);
      if (handle != INVALID_HANDLE_VALUE) {
        int fd = _open_osfhandle((intptr_t)handle, _O_APPEND | _O_BINARY);
        if (fd >= 0) {
          file = _fdopen(fd, "ab");
          if (!file) {
            _close(fd);
          }
        }
        else {
          CloseHandle(handle);
        }
      }
      if (file && !moved) {
        static constexpr char separator[] = "\n---- a new run (the one before still had this file open) ----\n";
        std::fwrite(separator, 1, sizeof(separator) - 1, file);
      }
    }
#endif
    hook(1);
    hook(2);
  }

void log_capture_t::restore() {
#if !defined(_WIN32)
    for (int i = 0; i < 2; ++i) {
      int target = originals[i];
      bool opened = false;
      if (target < 0) {
        target = open("/dev/null", O_WRONLY);
        opened = true;
      }
      if (target >= 0) {
        dup2(target, i + 1);
        if (opened) {
          close(target);
        }
      }
    }
#endif
  }

auto log_capture_t::read_since(std::uint64_t cursor, std::size_t limit) -> std::vector<chunk_t> {
    std::vector<chunk_t> out;
    std::lock_guard<std::mutex> lock(mutex);
    std::size_t total = 0;
    // seq only grows, so skip what the reader already has without walking it
    auto first = std::upper_bound(chunks.begin(), chunks.end(), cursor, [](std::uint64_t value, const chunk_t& chunk) {
      return value < chunk.seq;
    });
    for (auto it = first; it != chunks.end(); ++it) {
      const auto& chunk = *it;
      if (total != 0 && total + chunk.data.size() > limit) {
        break;
      }
      total += chunk.data.size();
      out.push_back(chunk);
    }
    return out;
  }

std::uint64_t log_capture_t::backlog_cursor(std::size_t bytes) {
    std::lock_guard<std::mutex> lock(mutex);
    std::size_t total = 0;
    std::uint64_t cursor = chunks.empty() ? counter : chunks.front().seq - 1;
    for (auto it = chunks.rbegin(); it != chunks.rend(); ++it) {
      total += it->data.size();
      if (total > bytes) {
        cursor = it->seq;
        break;
      }
    }
    return cursor;
  }

void log_capture_t::push(std::uint8_t stream, const char* data, std::size_t size) {
    std::lock_guard<std::mutex> lock(mutex);
    // each line starts with the time it was written ([18:46:57.123]), in the file and in the copy other clients
    // read: how long a step took, and when two people's logs (and the server's) show the same moment
    std::string stamped;
    stamped.reserve(size + 64);
    std::size_t start = 0;
    for (std::size_t i = 0; i <= size; ++i) {
      if (i == size || data[i] == '\n') {
        std::size_t end = i < size ? i + 1 : i;
        if (end > start) {
          if (at_line_start) {
            char stamp[24];
            auto now = std::chrono::system_clock::now();
            std::time_t seconds = std::chrono::system_clock::to_time_t(now);
            int ms = (int)(std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000);
            std::tm local {};
#if defined(_WIN32)
            localtime_s(&local, &seconds);
#else
            localtime_r(&seconds, &local);
#endif
            std::snprintf(stamp, sizeof(stamp), "[%02d:%02d:%02d.%03d] ", local.tm_hour, local.tm_min, local.tm_sec, ms);
            stamped += stamp;
          }
          stamped.append(data + start, end - start);
          at_line_start = data[end - 1] == '\n';
        }
        start = end;
      }
    }
    if (file) {
      std::fwrite(stamped.data(), 1, stamped.size(), file);
      std::fflush(file);
    }
    stored += stamped.size();
    chunks.push_back({++counter, stream, std::move(stamped)});
    while (stored > max_bytes && chunks.size() > 1) {
      stored -= chunks.front().data.size();
      chunks.pop_front();
    }
  }

void log_capture_t::hook(int fd) {
    int pipe_fds[2];
    int original = -1;
#if defined(_WIN32)
    // a windowed program has no standard handle, duplicating the descriptor would trip the CRT
    HANDLE handle = GetStdHandle(fd == 1 ? STD_OUTPUT_HANDLE : STD_ERROR_HANDLE);
    bool has_original = handle != nullptr && handle != INVALID_HANDLE_VALUE;
    if (_pipe(pipe_fds, 1 << 16, _O_BINARY) != 0) {
      return;
    }
    if (has_original) {
      original = _dup(fd);
    }
    // A windowed program's stdout and stderr belong to no descriptor (_fileno is -2): pointing 1 and 2 at the pipe
    // left them unconnected, std::cout's writes failed and nothing reached the pipe or ecps_log.txt. They get one
    // first (NUL), then that one is pointed at the pipe
    FILE* std_stream = fd == 1 ? stdout : stderr;
    if (_fileno(std_stream) < 0) {
      FILE* reopened = nullptr;
      freopen_s(&reopened, "NUL", "w", std_stream);
    }
    int target = _fileno(std_stream) >= 0 ? _fileno(std_stream) : fd;
    if (_dup2(pipe_fds[1], target) != 0) {
      return;
    }
    _close(pipe_fds[1]);
    // a write that failed before this left the stream in a failed state that stops every later one
    (fd == 1 ? std::cout : std::cerr).clear();
#else
    if (pipe(pipe_fds) != 0) {
      return;
    }
    original = dup(fd);
    if (dup2(pipe_fds[1], fd) < 0) {
      return;
    }
    close(pipe_fds[1]);
#endif
    // nothing may wait in a buffer, the other side wants lines now
    originals[fd - 1] = original;
    std::setvbuf(fd == 1 ? stdout : stderr, nullptr, _IONBF, 0);
    int read_fd = pipe_fds[0];
    std::uint8_t stream = (std::uint8_t)fd;
    std::thread([this, read_fd, original, stream] {
      char buffer[4096];
      for (;;) {
#if defined(_WIN32)
        int n = _read(read_fd, buffer, sizeof(buffer));
#else
        ssize_t n = read(read_fd, buffer, sizeof(buffer));
#endif
        if (n <= 0) {
          break;
        }
        push(stream, buffer, (std::size_t)n);
        if (original >= 0) {
#if defined(_WIN32)
          _write(original, buffer, (unsigned)n);
#else
          ssize_t written = write(original, buffer, (std::size_t)n);
          (void)written;
#endif
        }
      }
    }).detach();
  }

auto log_capture() -> log_capture_t& {
  // never destroyed: its reader threads outlive main
  static log_capture_t* capture = new log_capture_t;
  return *capture;
}

// ---- remote_logs.h

void remote_logs_t::on_status(const S2C::Channel_Log_Status_t& m) {
    if (!watching.load() || m.Peer.i != watch_peer.i) {
      return;
    }
    if (m.State == 1) {
      state = state_e::live;
    }
    else {
      state = m.State == 0 ? state_e::denied : state_e::stopped;
      watching = false;
    }
  }

void remote_logs_t::on_data(const S2C::Channel_Log_Data_t& m) {
    if (!watching.load() || m.Peer.i != watch_peer.i || m.Stream < 1 || m.Stream > 2) {
      return;
    }
    append_text(m.Stream, (const char*)m.Data, std::min<std::size_t>(m.Size, sizeof(m.Data)));
  }

void remote_logs_t::stop_local() {
    if (local.exchange(false)) {
      state = state_e::idle;
    }
  }

void remote_logs_t::append_text(std::uint8_t stream, const char* data, std::size_t size) {
    std::lock_guard<std::mutex> lock(view_mutex);
    std::string& pending = partial[stream];
    pending.append(data, size);
    for (;;) {
      std::size_t end = pending.find('\n');
      if (end == std::string::npos) {
        break;
      }
      std::string text = pending.substr(0, end);
      if (!text.empty() && text.back() == '\r') {
        text.pop_back();
      }
      pending.erase(0, end + 1);
      lines.push_back({stream, std::move(text)});
    }
    // a line that never ends must not grow forever
    if (pending.size() > 64 * 1024) {
      lines.push_back({stream, std::move(pending)});
      pending.clear();
    }
    ++revision;
  }

void remote_logs_t::clear_lines() {
    std::lock_guard<std::mutex> lock(view_mutex);
    lines.clear();
    idx.clear();
    indexed = 0;
    ++revision;
  }

std::uint64_t remote_logs_t::current_revision() {
    std::lock_guard<std::mutex> lock(view_mutex);
    return revision;
  }

auto remote_logs_t::snapshot(std::size_t count, bool out, bool err, std::uint64_t* seen_revision) -> std::vector<line_t> {
    std::vector<line_t> result;
    std::lock_guard<std::mutex> lock(view_mutex);
    for (auto it = lines.rbegin(); it != lines.rend() && result.size() < count; ++it) {
      if ((it->stream == 1 && out) || (it->stream == 2 && err)) {
        result.push_back(*it);
      }
    }
    std::reverse(result.begin(), result.end());
    if (seen_revision) {
      *seen_revision = revision;
    }
    return result;
  }

std::string remote_logs_t::all_text(bool out, bool err) {
    std::string text;
    std::lock_guard<std::mutex> lock(view_mutex);
    for (const auto& line : lines) {
      if ((line.stream == 1 && out) || (line.stream == 2 && err)) {
        text += line.text;
        text += '\n';
      }
    }
    return text;
  }

void remote_logs_t::remove_watcher(sid_t peer) {
    for (auto it = watchers.begin(); it != watchers.end();) {
      it = it->peer.i == peer.i ? watchers.erase(it) : it + 1;
    }
  }

// ---- delay_meter.h

auto delay_meter_t::pack(cid_t channel, sid_t peer, const message_t& message) -> C2S::Channel_Log_Data_t {
    static_assert(sizeof(message_t) == 32); // the browser's and the desktop's must be the same
    C2S::Channel_Log_Data_t packet;
    std::memset(&packet, 0, sizeof(packet));
    packet.ChannelID = channel;
    packet.Peer = peer;
    packet.Stream = stream;
    packet.Size = sizeof(message);
    std::memcpy(packet.Data, &message, sizeof(message));
    return packet;
  }

void delay_meter_t::frame_came(std::uint64_t came, std::uint64_t made_ns) {
    std::lock_guard<std::mutex> lock(mutex);
    frames[frame_at++ % frames.size()] = {came, made_ns, 0};
  }

void delay_meter_t::frame_shown(std::uint64_t came, std::uint64_t now_ns) {
    std::lock_guard<std::mutex> lock(mutex);
    for (auto& frame : frames) {
      if (frame.made_ns && frame.came == came && !frame.shown_ns) {
        frame.shown_ns = now_ns;
      }
    }
    finish();
  }

void delay_meter_t::on_answer(const message_t& message) {
    std::lock_guard<std::mutex> lock(mutex);
    if (!open || message.id != id || host_ns) {
      return;
    }
    host_ns = message.host_ns;
    trip_ms = (precise_now_ns() - sent_ns) / 1e6f;
    finish(); // the picture can be here before the answer
  }

void delay_meter_t::finish() {
    if (!open || !host_ns) {
      return;
    }
    std::uint64_t first = 0;
    for (const auto& frame : frames) {
      if (frame.shown_ns > sent_ns && frame.made_ns >= host_ns && (!first || frame.shown_ns < first)) {
        first = frame.shown_ns;
      }
    }
    if (first) {
      total_ms = (first - sent_ns) / 1e6f;
      open = false;
    }
  }

bool delay_meter_t::next_probe(bool controlling, float shown_fps, float ping_ms, std::uint64_t now_ns, message_t& out, int waited,
  float decode_ms) {
    std::lock_guard<std::mutex> lock(mutex);
    if (!controlling) {
      open = false;
      total_ms = -1.f;
      return false;
    }
    ++draws;
    if (now_ns - sent_ns < (open ? give_up_ns : interval_ns)) {
      return false;
    }
    if (open) {
      total_ms = 0.f;
    }
    out = {};
    id = (++count & 0xffff) | (std::uint32_t)std::clamp(waited, 0, 255) << 16 | (std::uint32_t)std::clamp(decode_ms, 0.f, 255.f) << 24;
    out.id = id;
    out.host_ns = sent_ns ? (std::uint64_t)(std::exchange(draws, 0) * 1e9 / (now_ns - sent_ns) + 0.5) : 0;
    out.host_ns |= (std::uint64_t)gamepad << 32 | (std::uint64_t)std::clamp(work_ms + 0.5f, 0.f, 255.f) << 34;
    out.kind = probe;
    out.total_ms = total_ms;
    out.trip_ms = trip_ms;
    out.shown_fps = shown_fps;
    out.ping_ms = ping_ms;
    total_ms = -1.f;
    trip_ms = 0.f;
    host_ns = 0;
    sent_ns = now_ns;
    open = true;
    return true;
  }

auto delay_meter_t::on_probe(std::uint32_t peer, const std::string& name, const message_t& message) -> message_t {
    std::uint64_t now = precise_now_ns();
    float capture = stage_times.capture.ms.load(), encode = stage_times.encode.ms.load();
    // the values come from someone else
    auto sane = [](float value) { return value >= 0.f && value < 100'000.f ? value : 0.f; };
    if (seen.size() > 64 && !seen.contains(peer)) {
      seen.clear();
    }
    auto& s = seen[peer];
    if (now - s.printed_ns > 30'000'000'000ull) {
      s = {}; // they came back: the first result is told at once
    }
    s.waited = std::max(s.waited, (int)(message.id >> 16 & 0xff));
    s.draws = (int)std::min<std::uint64_t>(message.host_ns & 0xffffffff, 9999);
    s.gamepad = (int)(message.host_ns >> 32 & 3);
    s.work_ms = std::max(s.work_ms, (int)(message.host_ns >> 34 & 0xff));
    s.decode_ms = std::max(s.decode_ms, (int)(message.id >> 24));
    if (message.total_ms == 0.f) {
      ++s.missed;
    }
    else if (float total = sane(message.total_ms); total > 0.f) {
      s.best = s.count ? std::min(s.best, total) : total;
      s.worst = std::max(s.worst, total);
      s.total += total;
      s.trip += sane(message.trip_ms);
      ++s.count;
    }
    if (s.count + s.missed && now - s.printed_ns >= 5'000'000'000ull) {
      auto ms = [](float value) { return fan::number_text(value, 0) + " ms"; };
      std::string line = "delay: " + name + " controls: ";
      if (s.count) {
        float average = s.total / s.count, trip = s.trip / s.count;
        line += "from input to picture " + ms(average) + " (best " + ms(s.best) + ", worst " + ms(s.worst) + ", " +
          std::to_string(s.count) + " measured), the line alone there and back " + ms(trip) +
          (average > 150.f ? ", SLOW" : "");
      }
      else {
        line += "no picture came back";
      }
      if (s.missed) {
        line += ", " + std::to_string(s.missed) + " times no picture within 2 s";
      }
      line += ". Their screen: " + fan::number_text(sane(message.shown_fps), 0) + " fps" + (s.draws ? " (drawn " + std::to_string(s.draws) + " times a second" + (s.work_ms ? ", at most " + std::to_string(s.work_ms) + " ms of work each" : std::string()) + ")" : std::string()) +
        (s.gamepad ? s.gamepad == 1 ? ", no gamepad there" : s.gamepad == 2 ? ", a gamepad there, not used yet" : ", their gamepad plays" : "") +
        ", ping " + ms(sane(message.ping_ms)) +
        ", at most " + std::to_string(s.waited) + " frames waited for the decoder, " + std::to_string(s.decode_ms) + " ms each" +
        ". Here: capture " + fan::number_text(capture, 1) + " ms, encode " + fan::number_text(encode, 1) + " ms, ping " +
        ms(ecps_backend.ping_ms);
      fan::print(line);
      s = {};
      s.printed_ns = now;
    }
    message_t reply;
    reply.kind = answer;
    reply.id = message.id;
    // a picture's time is when the encoder gave it: one that came out just now was taken before the input
    reply.host_ns = now + (std::uint64_t)((capture + encode) * 1e6f);
    return reply;
  }
