/// @file
/// @brief Persistent `slangc --batch` worker process for language tests.

#ifndef SLANG_TESTS_LANG_BATCH_WORKER_HPP
#define SLANG_TESTS_LANG_BATCH_WORKER_HPP

#include "slang/support/process.hpp"

#include <chrono>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <span>
#include <string>

namespace slang::lang_test {

/// @brief Manages one persistent `slangc --batch` child process, reusing its in-memory `std` AST
///        and `.slmod` caches across test compilations.
class BatchWorker {
public:
  /// @brief Constructs a worker targeting @p slangc.
  /// @param slangc Path to the `slangc` executable.
  /// @param most_memory Bytes of memory after which the next request gets a new child. It grows
  /// with
  ///        each program, above all with a sanitizer, and several run side by side.
  explicit BatchWorker(std::filesystem::path slangc, std::size_t most_memory = kMostMemory);
  BatchWorker(const BatchWorker&) = delete;
  BatchWorker& operator=(const BatchWorker&) = delete;
  ~BatchWorker();

  /// @brief Runs one `slangc` invocation inside the persistent worker.
  /// @param args Full argv starting with `slangc`.
  /// @param cwd Working directory for the invocation.
  /// @param timeout Maximum duration before killing and respawning the worker.
  /// @return Process result, or an error message if spawning failed.
  [[nodiscard]] std::expected<support::ProcessResult, std::string>
  run(std::span<const std::string> args, const std::filesystem::path& cwd,
      std::chrono::seconds timeout);

  /// @brief The process id of the active child, or -1 without one.
  [[nodiscard]] int process() const noexcept {
    return pid_;
  }

  /// Enough for `std` and some programs with a compiler built with AddressSanitizer
  static constexpr std::size_t kMostMemory = std::size_t{450} << 20U;

private:
  /// @brief Spawns a fresh `slangc --batch` child if none is active.
  [[nodiscard]] std::expected<void, std::string> ensure_started();

  /// @brief Kills/closes the active child and resets state.
  void reset(bool force_kill) noexcept;

  std::filesystem::path slangc_;
  std::size_t most_memory_;
  int pid_ = -1;
  int in_fd_ = -1;
  int out_fd_ = -1;
  std::size_t requests_ = 0;
};

} // namespace slang::lang_test

#endif // SLANG_TESTS_LANG_BATCH_WORKER_HPP
