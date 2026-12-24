/// @file
/// @brief Printing to stdout, through a buffer, and to stderr.

#include "coro/race_view.hpp"
#include "rt_format.hpp"
#include "rt_unwatched.hpp"

#include "slang/runtime/rt_panic.h"
#include "slang/runtime/rt_string.h"

#include <cerrno>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <format>
#include <mutex>
#include <poll.h>
#include <string>
#include <string_view>
#if defined(__linux__)
#include <sys/syscall.h>
#endif
#include <unistd.h>
#include <utility>

namespace {

/// Memory above this size is not kept for the next text.
constexpr std::size_t kMostKept = std::size_t{1} << 16U;

/// @brief Writes all bytes to a file descriptor.
/// @param fd Where to.
/// @param bytes What.
/// @return 0, or the `errno` of the failure.
int write_all(int fd, std::string_view bytes) {
  while (!bytes.empty()) {
    const ssize_t n = ::write(fd, bytes.data(), bytes.size());
    if (n >= 0) {
      bytes.remove_prefix(static_cast<std::size_t>(n));
    } else if (errno == EAGAIN) { // On Linux and macOS, also EWOULDBLOCK.
      pollfd ready{.fd = fd, .events = POLLOUT, .revents = 0};
      (void)::poll(&ready, 1, -1);
    } else if (errno != EINTR) {
      return errno;
    }
  }
  return 0;
}

/// @brief Stdout, whose bytes are collected before they are written.
///
/// There is one, which is never destroyed: threads may print until the end.
class Output {
public:
  /// @brief Appends bytes that stay together.
  /// @param bytes Text of one call.
  /// @return 0, or the `errno` of a failure.
  int print(std::string_view bytes) {
    const std::scoped_lock lock(mutex_);
    int error = 0;
    if (bytes.size() > kBufferBytes - used_)
      error = write_out();
    if (error == 0 && bytes.size() > kBufferBytes)
      return write_all(STDOUT_FILENO, bytes);
    if (error == 0 && !bytes.empty()) {
      std::memcpy(&buffer_[used_], bytes.data(), bytes.size());
      set_used(used_ + bytes.size());
    }
    return error == 0 && is_terminal_ ? write_out() : error;
  }

  /// @brief Writes what has been collected.
  /// @return 0, or the `errno` of the failure.
  int flush() {
    const std::scoped_lock lock(mutex_);
    return write_out();
  }

  /// @brief Like flush(), but does nothing while another thread prints.
  /// @return 0, or the `errno` of the failure.
  int flush_if_free() {
    const std::unique_lock lock(mutex_, std::try_to_lock);
    return lock.owns_lock() ? write_out() : 0;
  }

  /// @brief Like flush(), but gives up when another thread holds the lock and has waited for a
  ///        reader for a while.
  /// @return 0, or the `errno` of the failure; ETIMEDOUT for giving up.
  int flush_at_end() {
    constexpr int kLongestMs = 500;
    std::unique_lock lock(mutex_, std::try_to_lock);
    for (int waited_ms = 0; !lock.owns_lock(); ++waited_ms) {
      if (waited_ms == kLongestMs)
        return ETIMEDOUT;
      // Somebody reads, so the other thread gets on, however slowly.
      pollfd room{.fd = STDOUT_FILENO, .events = POLLOUT, .revents = 0};
      if (::poll(&room, 1, 0) > 0)
        waited_ms = 0;
      (void)::poll(nullptr, 0, 1);
      (void)lock.try_lock();
    }
    return write_out();
  }

  /// @brief Writes what has been collected, without a lock.
  ///
  /// It reads the members directly: the functions of std::atomic and std::array note their calls
  /// for ThreadSanitizer, which has no room left.
  SLANG_RT_UNWATCHED void rescue() const {
    const std::size_t used = __atomic_load_n(&used_, __ATOMIC_ACQUIRE);
#if defined(__linux__)
    // ThreadSanitizer replaces write() with a function of its own.
    (void)::syscall(SYS_write, STDOUT_FILENO, &buffer_[0], used);
#else
    (void)!::write(STDOUT_FILENO, &buffer_[0], used);
#endif
  }

private:
  /// @brief Empties the buffer; what cannot be written is lost.
  /// @return 0, or the `errno` of the failure.
  int write_out() {
    const std::size_t used = used_;
    set_used(0);
    return write_all(STDOUT_FILENO, {&buffer_[0], used});
  }

  /// @brief Changes how much has been collected, as rescue() may read it.
  /// @param used Bytes in the buffer.
  void set_used(std::size_t used) {
    __atomic_store_n(&used_, used, __ATOMIC_RELEASE);
  }

  static constexpr std::size_t kBufferBytes = std::size_t{1} << 16U;

  std::mutex mutex_;
  char buffer_[kBufferBytes]; // NOLINT: see rescue()
  std::size_t used_ = 0;      ///< Changed under the lock, read by rescue().
  const bool is_terminal_ = ::isatty(STDOUT_FILENO) != 0;
};

/// The only Output, once something was printed.
Output* g_stdout = nullptr; // Not std::atomic: see Output::rescue().

/// @brief Stops the program after a failure to write.
/// @param error `errno` of the failure, or 0 for none.
void check_written(int error) {
  if (error == 0)
    return;
  if (error == EPIPE) {
    // Nobody reads any more. That ends a program quietly, also when the one that started it has
    // told it to ignore the signal.
    (void)std::signal(SIGPIPE, SIG_DFL);
    (void)std::raise(SIGPIPE);
  }
  const std::string message = std::format("cannot write to stdout: {}", std::strerror(error));
  slang_rt_panic("RT0018", message.c_str());
}

/// @brief Returns stdout, and sees to it that it is written at the end.
/// @return The only Output.
Output& output() {
  static Output* const kTheOne = [] {
    auto* out = new Output;
    __atomic_store_n(&g_stdout, out, __ATOMIC_RELEASE);
    (void)std::atexit(slang_rt_stdout_finish);
    return out;
  }();
  return *kTheOne;
}

/// @brief Memory that a thread keeps from one text to the next.
struct Kept {
  Kept() = default;
  Kept(const Kept&) = delete;
  Kept& operator=(const Kept&) = delete;

  ~Kept() {
    std::free(data);
  }

  char* data = nullptr;
  std::size_t cap = 0;
};

thread_local Kept t_kept;

} // namespace

// Documented in rt_output.h.
/// @cond
extern "C" {

void slang_rt_print_begin(SlangString* out) {
  if constexpr (slang::rt::kHasRaceDetector) {
    *out = SlangString{}; // nothing is kept: tasks in no order would share it
    return;
  }
  // A `fmt` method may print while its value is printed: it finds nothing.
  *out = SlangString{.data = std::exchange(t_kept.data, nullptr),
                     .length = 0,
                     .cap = std::exchange(t_kept.cap, 0),
                     .region = nullptr,
                     .gen = 0};
}

void slang_rt_print_end(SlangString* text, int32_t newline, int32_t to_stderr) {
  if (newline != 0)
    slang::runtime::append(*text, "\n");
  const std::string_view bytes(text->length > 0 ? text->data : "", text->length);
  if (to_stderr != 0) {
    // What was printed before comes first.
    check_written(-slang_rt_stdout_flush());
    (void)write_all(STDERR_FILENO, bytes);
  } else {
    check_written(output().print(bytes));
  }
  if (!slang::rt::kHasRaceDetector && t_kept.data == nullptr && text->cap <= kMostKept) {
    t_kept.data = text->data;
    t_kept.cap = text->cap;
  } else {
    std::free(text->data);
  }
  *text = SlangString{};
}

int32_t slang_rt_stdout_flush(void) {
  Output* const out = __atomic_load_n(&g_stdout, __ATOMIC_ACQUIRE);
  return out != nullptr ? -out->flush() : 0;
}

void slang_rt_stdout_flush_if_free(void) {
  if (Output* const out = __atomic_load_n(&g_stdout, __ATOMIC_ACQUIRE))
    check_written(out->flush_if_free());
}

void slang_rt_stdout_finish(void) {
  Output* const out = __atomic_load_n(&g_stdout, __ATOMIC_ACQUIRE);
  if (out == nullptr)
    return;
  const int error = out->flush_at_end();
  if (error == ETIMEDOUT)
    (void)write_all(STDERR_FILENO,
                    "the program ends, but nobody reads its output: the rest of what "
                    "it printed is lost\n");
  else
    check_written(error);
}

SLANG_RT_UNWATCHED void slang_rt_stdout_rescue(void) {
  if (const Output* const out = __atomic_load_n(&g_stdout, __ATOMIC_ACQUIRE))
    out->rescue();
}

} // extern "C"
/// @endcond
