/// @file
/// @brief system_process.hpp for Linux.

#include "kept_errno.hpp"
#include "sync_layer.hpp"
#include "system_io.hpp"
#include "system_process.hpp"

#include "slang/runtime/rt_io.h"

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstddef>
#include <fcntl.h>
#include <spawn.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>

/// @brief The environment, which POSIX does not declare anywhere.
extern char** environ; // NOLINT(readability-redundant-declaration): glibc declares it

#if defined(__GLIBC__) && __GLIBC_PREREQ(2, 39)
/// @brief Whose descriptor it is. <sys/pidfd.h> declares it as a C++ function, which does not link.
extern "C" pid_t pidfd_getpid(int descriptor) noexcept;
#endif

namespace slang::rt {

namespace {

/// @brief A descriptor that is closed unless somebody takes it.
class OwnDescriptor {
public:
  explicit OwnDescriptor(int fd = -1) noexcept : fd_(fd) {}

  ~OwnDescriptor() {
    reset(-1);
  }

  OwnDescriptor(const OwnDescriptor&) = delete;
  OwnDescriptor& operator=(const OwnDescriptor&) = delete;

  [[nodiscard]] int get() const noexcept {
    return fd_;
  }

  void reset(int fd) noexcept {
    if (fd_ >= 0)
      close_descriptor(fd_);
    fd_ = fd;
  }

  [[nodiscard]] int take() noexcept {
    return std::exchange(fd_, -1);
  }

private:
  int fd_;
};

/// @brief What happens in the new process before the program begins.
class Preparation {
public:
  Preparation() {
    (void)::posix_spawn_file_actions_init(&actions_);
    (void)::posix_spawnattr_init(&attributes_);
    sigset_t signals;
    ::sigemptyset(&signals);
    (void)::posix_spawnattr_setsigmask(&attributes_, &signals);
    // Being ignored is passed on to a new program, unlike a handler.
    ::sigaddset(&signals, SIGPIPE); // see make_pipe()
    (void)::posix_spawnattr_setsigdefault(&attributes_, &signals);
    (void)::posix_spawnattr_setflags(&attributes_, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF);
  }

  ~Preparation() {
    (void)::posix_spawnattr_destroy(&attributes_);
    (void)::posix_spawn_file_actions_destroy(&actions_);
  }

  Preparation(const Preparation&) = delete;
  Preparation& operator=(const Preparation&) = delete;

  posix_spawn_file_actions_t* actions() noexcept {
    return &actions_;
  }

  const posix_spawnattr_t* attributes() const noexcept {
    return &attributes_;
  }

private:
  posix_spawn_file_actions_t actions_{};
  posix_spawnattr_t attributes_{};
};

/// @brief Moves a descriptor out of the numbers of the standard streams, which it gets when this
///        program has closed one of them.
/// @return 0, or the error negated.
std::int32_t keep_off_standard_streams(OwnDescriptor& fd) {
  if (fd.get() > STDERR_FILENO)
    return 0;
  const int moved = ::fcntl(fd.get(), F_DUPFD_CLOEXEC, STDERR_FILENO + 1);
  if (moved < 0)
    return -errno;
  fd.reset(moved);
  return 0;
}

/// @brief Makes the pipe of one stream.
/// @param is_input Whether the program reads from it.
/// @param own Set to this program's end.
/// @param given Set to the other end, which blocks as programs expect.
/// @return 0, or the error negated.
std::int32_t make_stream_pipe(bool is_input, OwnDescriptor& own, OwnDescriptor& given) {
  std::array<int, 2> ends{};
  if (const std::int32_t error = make_pipe(ends); error != 0)
    return error;
  own.reset(ends[is_input ? 1 : 0]);
  given.reset(ends[is_input ? 0 : 1]);
  const int flags = ::fcntl(given.get(), F_GETFL);
  if (flags < 0 || ::fcntl(given.get(), F_SETFL, flags & ~O_NONBLOCK) < 0)
    return -errno;
  return keep_off_standard_streams(given);
}

/// @brief Makes sure that ended programs wait to be collected. The program that started this one
///        may have asked the system to drop them.
void keep_ended_programs() {
  struct sigaction now{};
  if (::sigaction(SIGCHLD, nullptr, &now) == 0 &&
      (now.sa_handler == SIG_IGN || (now.sa_flags & SA_NOCLDWAIT) != 0)) {
    now = {};
    now.sa_handler = SIG_DFL;
    (void)::sigaction(SIGCHLD, &now, nullptr);
  }
}

/// @brief Starts a program and opens a descriptor for it.
/// @param words Its name and arguments, with a null pointer at the end.
/// @param preparation What the new process does first.
/// @param started Receives the descriptor and the number of the process.
/// @return 0, or the error; then nothing runs.
int spawn(std::vector<char*>& words, Preparation& preparation, StartedProgram& started) {
  pid_t id = 0;
#if defined(__GLIBC__) && __GLIBC_PREREQ(2, 39)
  // One step, so that no descriptor can be missing for a program that runs already
  int descriptor = -1;
  if (const int error = ::pidfd_spawnp(&descriptor, words.front(), preparation.actions(),
                                       preparation.attributes(), words.data(), environ);
      error != 0)
    return error;
  id = ::pidfd_getpid(descriptor);
#else
  // Kept until the program runs, whose own descriptor then takes its place
  OwnDescriptor reserve(::open("/dev/null", O_RDONLY | O_CLOEXEC));
  if (reserve.get() < 0)
    return errno;
  if (const int error = ::posix_spawnp(&id, words.front(), preparation.actions(),
                                       preparation.attributes(), words.data(), environ);
      error != 0)
    return error;
  reserve.reset(-1);
  // Nobody else collects it, so the number still means this program.
  const int descriptor = static_cast<int>(::syscall(SYS_pidfd_open, id, 0));
  if (descriptor < 0) {
    const int error = errno; // another thread was faster
    (void)::kill(id, SIGKILL);
    (void)::waitpid(id, nullptr, 0);
    return error;
  }
#endif
  started.descriptor = descriptor;
  started.id = id;
  return 0;
}

constexpr std::array<int, 2> kStopSignals{SIGINT, SIGTERM};
/// Where the signal handler writes; -1 until somebody watches.
sync::Atomic<int> g_stop_pipe{-1};
/// Whether the handler is there, and what was before it, in the order of kStopSignals.
sync::Atomic<bool> g_watches_stops{false};
std::array<struct sigaction, 2> g_before_watching;

void on_stop_signal(int signal) {
  const KeptErrno kept;
  const char kind = signal == SIGINT ? 0 : 1;
  // A full pipe already has more requests than anybody has read.
  [[maybe_unused]] const ssize_t written = ::write(g_stop_pipe.load(), &kind, 1);
}

} // namespace

std::int32_t start_program(const ProgramToStart& program, StartedProgram& started,
                           bool& is_not_found) {
  is_not_found = false;
  Preparation preparation;
  OwnDescriptor directory;
  if (!program.directory.empty()) {
    // Opened here, so that its errors are not taken for those of the program.
    directory.reset(::open(program.directory.c_str(), O_PATH | O_DIRECTORY | O_CLOEXEC));
    if (directory.get() < 0)
      return -errno;
    if (const std::int32_t error = keep_off_standard_streams(directory); error != 0)
      return error;
    (void)::posix_spawn_file_actions_addfchdir_np(preparation.actions(), directory.get());
  }
  std::array<OwnDescriptor, 3> own;
  std::array<OwnDescriptor, 3> given;
  for (int stream = 0; stream < 3; ++stream) {
    const auto at = static_cast<std::size_t>(stream);
    const bool is_input = stream == STDIN_FILENO;
    switch (program.streams[at]) {
    case StreamTarget::Inherit:
      break;
    case StreamTarget::Null:
      (void)::posix_spawn_file_actions_addopen(preparation.actions(), stream, "/dev/null",
                                               is_input ? O_RDONLY : O_WRONLY, 0);
      break;
    case StreamTarget::Pipe:
      if (const std::int32_t error = make_stream_pipe(is_input, own[at], given[at]); error != 0)
        return error;
      (void)::posix_spawn_file_actions_adddup2(preparation.actions(), given[at].get(), stream);
      break;
    }
  }
  // Also those that a C library has opened without marking them.
  (void)::posix_spawn_file_actions_addclosefrom_np(preparation.actions(), STDERR_FILENO + 1);
  keep_ended_programs();

  std::vector<char*> words;
  words.reserve(program.words.size() + 1);
  for (const std::string& word : program.words)
    words.push_back(const_cast<char*>(word.c_str())); // spawn does not change them
  words.push_back(nullptr);
  if (const int error = spawn(words, preparation, started); error != 0) {
    is_not_found = error == ENOENT;
    return -error;
  }
  std::ranges::transform(own, started.pipes.begin(), &OwnDescriptor::take);
  return 0;
}

std::int64_t collect_program(int descriptor) noexcept {
  siginfo_t how{};
  while (::waitid(P_PIDFD, static_cast<id_t>(descriptor), &how, WEXITED | WNOHANG) < 0)
    if (errno != EINTR)
      return errno == EAGAIN ? SLANG_IO_NOT_NOW : -errno;
  if (how.si_pid == 0)
    return SLANG_IO_NOT_NOW;
  constexpr std::int64_t kSignals = 256;
  return how.si_code == CLD_EXITED ? how.si_status : kSignals + how.si_status;
}

std::int32_t end_program_of(int descriptor, bool at_once) noexcept {
  const int signal = at_once ? SIGKILL : SIGTERM;
  if (::syscall(SYS_pidfd_send_signal, descriptor, signal, nullptr, 0) == 0 || errno == ESRCH)
    return 0;
  return -errno;
}

std::int32_t watch_stop_requests(int& descriptor) noexcept {
  std::array<int, 2> ends{};
  if (const std::int32_t error = make_pipe(ends); error != 0)
    return error;

  int nobody = -1;
  if (!g_stop_pipe.compare_exchange_strong(nobody, ends[1])) {
    close_descriptor(ends[0]);
    close_descriptor(ends[1]);
    return -EEXIST;
  }

  struct sigaction action{};
  action.sa_handler = on_stop_signal;
  action.sa_flags = SA_RESTART;
  ::sigemptyset(&action.sa_mask);
  for (std::size_t i = 0; i < kStopSignals.size(); ++i)
    if (::sigaction(kStopSignals[i], &action, &g_before_watching[i]) != 0)
      return -errno;

  g_watches_stops.store(true);
  descriptor = ends[0];
  return 0;
}

void restore_stop_signals() noexcept {
  if (!g_watches_stops.exchange(false))
    return;
  for (std::size_t i = 0; i < kStopSignals.size(); ++i)
    (void)::sigaction(kStopSignals[i], &g_before_watching[i], nullptr);
}

std::int64_t this_process_id() noexcept {
  return ::getpid();
}

void end_this_process(std::int32_t status) noexcept {
  ::_exit(status);
}

} // namespace slang::rt
