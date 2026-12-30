// The system calls of update_swap.h on Linux
#if defined(__linux__)

#include "update_swap.h"

#include <csignal>
#include <cstdlib>
#include <new>
#include <poll.h>
#include <spawn.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

bool update_swap_t::start(const std::string& program, int out, int err, std::chrono::milliseconds longest) {
  close();
  int fd = memfd_create("ecps_swap", MFD_CLOEXEC);
  if (fd < 0) {
    return false;
  }
  if (ftruncate(fd, sizeof(shared_t)) != 0 || !map(fd)) {
    ::close(fd);
    return false;
  }
  new (shared) shared_t;
  std::string option = std::string(argument) + std::to_string(getpid());
  char* arguments[] = {(char*)program.c_str(), option.data(), nullptr};
  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  if (out >= 0) {
    posix_spawn_file_actions_adddup2(&actions, out, 1);
  }
  if (err >= 0) {
    posix_spawn_file_actions_adddup2(&actions, err, 2);
  }
  posix_spawn_file_actions_adddup2(&actions, fd, shared_fd);
  posix_spawn_file_actions_addclosefrom_np(&actions, shared_fd + 1);
  pid_t child = 0;
  int error = posix_spawn(&child, program.c_str(), &actions, nullptr, arguments, environ);
  posix_spawn_file_actions_destroy(&actions);
  ::close(fd);
  if (error != 0) {
    close();
    return false;
  }
  other = child;
  own_child = true;
  until = clock_t::now() + longest;
  return true;
}

auto update_swap_t::state() const -> state_e {
  if (!other) {
    return state_e::none;
  }
  if (is_set(ready_flag)) {
    return is_gone() ? state_e::failed : state_e::ready;
  }
  return is_gone() || clock_t::now() > until ? state_e::failed : state_e::starting;
}

void update_swap_t::go(bool stays, bool focused) {
  if (stays) {
    set(stay_flag);
  }
  if (focused) {
    set(focus_flag);
  }
  set(go_flag);
}

void update_swap_t::end_new() {
  if (own_child && !is_gone()) {
    kill(other, SIGKILL);
    waitpid(other, nullptr, 0);
  }
  close();
}

bool update_swap_t::open(std::string_view old_process) {
  close();
  pid_t id = (pid_t)std::strtol(std::string(old_process).c_str(), nullptr, 10);
  struct stat info {};
  if (id <= 0 || fstat(shared_fd, &info) != 0 || info.st_size != (off_t)sizeof(shared_t) || !map(shared_fd)) {
    return false;
  }
  if (shared->magic != magic_value) { // something else's descriptor
    close();
    return false;
  }
  ::close(shared_fd);
  process = (int)syscall(SYS_pidfd_open, id, 0);
  if (process < 0) {
    close();
    return false;
  }
  other = id;
  return true;
}

bool update_swap_t::is_gone() const {
  if (!other || gone) {
    return true;
  }
  if (own_child) {
    gone = waitpid(other, nullptr, WNOHANG) != 0; // ended, or somebody else asked for it first
  }
  else {
    pollfd ended {process, POLLIN, 0};
    gone = poll(&ended, 1, 0) > 0;
  }
  return gone;
}

void update_swap_t::close() {
  if (shared) {
    munmap(shared, sizeof(shared_t));
  }
  if (process >= 0) {
    ::close(process);
  }
  shared = nullptr;
  process = -1;
  other = 0;
  own_child = gone = false;
}

bool update_swap_t::map(int fd) {
  void* memory = mmap(nullptr, sizeof(shared_t), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  shared = memory == MAP_FAILED ? nullptr : (shared_t*)memory;
  return shared != nullptr;
}

bool update_swap_t::wait(int i, std::chrono::milliseconds longest) const {
  auto end = clock_t::now() + longest;
  while (!is_set(i)) {
    if (is_gone() || clock_t::now() > end) {
      return is_set(i);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return true;
}

#endif
