// The web page (web/) ships with the server: the server starts its gateway (node web/gateway/server.js) as a child
// process, points it at itself, and starts it again if it stops. No thread: a timer in the server's own loop checks it.
// ECPS_WEB=0 turns it off, ECPS_WEB_DIR says where web/ is, ECPS_NODE which node to run. WEB_PORT, WEB_HOST and
// WEB_PASSWORD go to the gateway as they are.
#pragma once

#include <string>
#include <vector>
#include <cstdlib>
#include <filesystem>

#if defined(_WIN32)
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #include <windows.h>
#else
  #include <unistd.h>
  #include <signal.h>
  #include <fcntl.h>
  #include <sys/wait.h>
  #if defined(__linux__)
    #include <sys/prctl.h>
  #endif
#endif

namespace web_gateway {
  namespace fs = std::filesystem;

  inline std::string env(const char* name) {
    const char* v = std::getenv(name);
    return v ? v : "";
  }

  inline void set_env(const char* name, const std::string& value) {
  #if defined(_WIN32)
    _putenv_s(name, value.c_str());
  #else
    setenv(name, value.c_str(), 1);
  #endif
  }

  inline fs::path exe_dir() {
  #if defined(_WIN32)
    wchar_t buf[MAX_PATH * 4];
    DWORD n = GetModuleFileNameW(nullptr, buf, (DWORD)(sizeof(buf) / sizeof(buf[0])));
    if (n == 0) {
      return fs::current_path();
    }
    return fs::path(std::wstring(buf, n)).parent_path();
  #else
    std::error_code ec;
    fs::path p = fs::read_symlink("/proc/self/exe", ec);
    return ec ? fs::current_path() : p.parent_path();
  #endif
  }

  // a web folder that has the gateway in it
  inline bool is_web_dir(const fs::path& p) {
    std::error_code ec;
    return fs::is_regular_file(p / "gateway" / "server.js", ec);
  }

  // ECPS_WEB_DIR, else web/ next to the server or in a folder above it (the repo layout), else the same from the
  // working folder
  inline fs::path find_web_dir() {
    if (std::string d = env("ECPS_WEB_DIR"); !d.empty()) {
      return fs::path(d);
    }
    std::error_code ec;
    for (fs::path start : { exe_dir(), fs::current_path(ec) }) {
      for (fs::path p = start; !p.empty(); p = p.parent_path()) {
        if (is_web_dir(p / "web")) {
          return p / "web";
        }
        if (p == p.parent_path()) {
          break;
        }
      }
    }
    return {};
  }

  // the node program: ECPS_NODE, else node on PATH
  inline fs::path find_node() {
    if (std::string n = env("ECPS_NODE"); !n.empty()) {
      return fs::path(n);
    }
    std::string path = env("PATH");
  #if defined(_WIN32)
    const char sep = ';';
    const char* name = "node.exe";
  #else
    const char sep = ':';
    const char* name = "node";
  #endif
    size_t start = 0;
    while (start <= path.size()) {
      size_t end = path.find(sep, start);
      if (end == std::string::npos) {
        end = path.size();
      }
      if (end > start) {
        fs::path p = fs::path(path.substr(start, end - start)) / name;
        std::error_code ec;
        if (fs::is_regular_file(p, ec)) {
          return p;
        }
      }
      start = end + 1;
    }
    return {};
  }

  struct state_t {
    EV_timer_t timer;
    fs::path dir;
    fs::path node;
    double started = 0; // seconds, steady clock
    double next_start = 0;
    double backoff = 2;
    bool running = false;
  #if defined(_WIN32)
    HANDLE process = nullptr;
    HANDLE job = nullptr; // closes with the server, and takes the gateway with it
  #else
    pid_t pid = -1;
  #endif
  };
  inline state_t* g_state = nullptr;

  inline double now() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
  }

  inline bool start_child(state_t& s) {
  #if defined(_WIN32)
    std::wstring cmd = L"\"" + s.node.wstring() + L"\" gateway/server.js";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    // no console of our own (a service): the gateway gets none either, never a window
    DWORD flags = CREATE_SUSPENDED | (GetConsoleWindow() ? 0 : CREATE_NO_WINDOW);
    PROCESS_INFORMATION pi{};
    // no handles go along (the server's sockets stay the server's), the console is shared as it is
    BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, flags, nullptr, s.dir.wstring().c_str(), &si, &pi);
    if (!ok) {
      fan::print("web page: could not start node, error", (uint32_t)GetLastError());
      return false;
    }
    if (s.job) {
      AssignProcessToJobObject(s.job, pi.hProcess);
    }
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    s.process = pi.hProcess;
  #else
    std::string node = s.node.string();
    std::string dir = s.dir.string();
    pid_t parent = getpid();
    pid_t pid = fork();
    if (pid < 0) {
      fan::print("web page: fork failed");
      return false;
    }
    if (pid == 0) {
    #if defined(__linux__)
      // the gateway goes when the server goes, also when the server is killed
      prctl(PR_SET_PDEATHSIG, SIGTERM);
      if (getppid() != parent) {
        _exit(0);
      }
    #endif
      // the gateway never reads the server's keyboard, and the server's sockets stay the server's
      int nul = open("/dev/null", O_RDONLY);
      if (nul >= 0) {
        dup2(nul, 0);
        close(nul);
      }
      long max_fd = sysconf(_SC_OPEN_MAX);
      if (max_fd < 0 || max_fd > 65536) {
        max_fd = 65536;
      }
      for (int fd = 3; fd < max_fd; ++fd) {
        close(fd);
      }
      if (chdir(dir.c_str()) != 0) {
        _exit(126);
      }
      execl(node.c_str(), node.c_str(), "gateway/server.js", (char*)nullptr);
      _exit(127);
    }
    s.pid = pid;
  #endif
    s.running = true;
    s.started = now();
    return true;
  }

  // true when the child is gone, with its exit code
  inline bool child_exited(state_t& s, int* code) {
  #if defined(_WIN32)
    if (!s.process || WaitForSingleObject(s.process, 0) != WAIT_OBJECT_0) {
      return false;
    }
    DWORD c = 0;
    GetExitCodeProcess(s.process, &c);
    CloseHandle(s.process);
    s.process = nullptr;
    *code = (int)c;
    return true;
  #else
    int status = 0;
    if (s.pid <= 0 || waitpid(s.pid, &status, WNOHANG) != s.pid) {
      return false;
    }
    s.pid = -1;
    *code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
    return true;
  #endif
  }

  inline void timer_cb(EV_t* listener, EV_timer_t* timer) {
    state_t& s = *g_state;
    double t = now();
    if (s.running) {
      int code = 0;
      if (!child_exited(s, &code)) {
        // up for a while: a later stop starts again soon
        if (t - s.started > 60) {
          s.backoff = 2;
        }
        return;
      }
      s.running = false;
      s.next_start = t + s.backoff;
      fan::print("web page: the gateway stopped (exit code", code, "), starting it again in", (uint32_t)s.backoff, "s");
      s.backoff = std::min(s.backoff * 2, 60.0);
      return;
    }
    if (t >= s.next_start && !start_child(s)) {
      s.next_start = t + 60;
    }
  }

  // called once the server listens on its port
  inline void start(EV_t* listener, uint16_t port) {
    std::string off = env("ECPS_WEB");
    if (off == "0" || off == "off" || off == "no") {
      fan::print("web page: off (ECPS_WEB)");
      return;
    }
    fs::path dir = find_web_dir();
    std::error_code ec;
    if (dir.empty() || !is_web_dir(dir)) {
      fan::print("web page: no web folder found next to the server (set ECPS_WEB_DIR), not started");
      return;
    }
    if (!fs::is_regular_file(dir / "dist" / "index.html", ec) || !fs::is_directory(dir / "node_modules" / "ws", ec)) {
      fan::print("web page: not built, run in", dir.string() + ":", "npm ci && npm run build");
      return;
    }
    fs::path node = find_node();
    if (node.empty() || !fs::is_regular_file(node, ec)) {
      fan::print("web page: node not found (install Node.js or set ECPS_NODE), not started");
      return;
    }

    g_state = new state_t;
    state_t& s = *g_state;
    s.dir = dir;
    s.node = node;
  #if defined(_WIN32)
    s.job = CreateJobObjectW(nullptr, nullptr);
    if (s.job) {
      JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
      info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
      SetInformationJobObject(s.job, JobObjectExtendedLimitInformation, &info, sizeof(info));
    }
  #endif
    // the gateway talks to this server; the rest of its settings come from the environment as they are
    set_env("ECPS_HOST", "127.0.0.1");
    set_env("ECPS_PORT", std::to_string(port));

    std::string web_port = env("WEB_PORT").empty() ? "8080" : env("WEB_PORT");
    std::string web_host = env("WEB_HOST").empty() ? "127.0.0.1" : env("WEB_HOST");
    fan::print("web page:", "http://" + web_host + ":" + web_port, "from", dir.string());
    start_child(s);
    EV_timer_init(&s.timer, 3, timer_cb);
    EV_timer_start(listener, &s.timer);
  }

  // the server is closing: the gateway closes with it
  inline void stop() {
    if (!g_state) {
      return;
    }
  #if defined(_WIN32)
    if (g_state->process) {
      TerminateProcess(g_state->process, 0);
    }
  #else
    if (g_state->pid > 0) {
      kill(g_state->pid, SIGTERM);
    }
  #endif
  }
}
