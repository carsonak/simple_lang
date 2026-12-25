/// @file
/// @brief The functions of rt_process.h.

#include "io_handle.hpp"
#include "system_io.hpp"
#include "system_process.hpp"
#include "worker.hpp"

#include "slang/runtime/rt_process.h"
#include "slang/runtime/rt_string.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace slang::rt;

IoHandle* unwrap(SlangIo* io) {
  return reinterpret_cast<IoHandle*>(io);
}

SlangIo* adopt(int fd) {
  return slang_rt_io_adopt(fd);
}

std::string_view text_of(const std::uint8_t* bytes, std::int64_t length) {
  return {reinterpret_cast<const char*>(bytes), static_cast<std::size_t>(length)};
}

/// @brief Splits a text at the 0 byte behind each word.
std::vector<std::string> words_of(std::string_view text) {
  std::vector<std::string> words;
  while (!text.empty()) {
    const std::size_t end = text.find('\0');
    words.emplace_back(text.substr(0, end));
    text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
  }
  return words;
}

} // namespace

// Documented in rt_process.h.
/// @cond
extern "C" {

int32_t slang_rt_process_start(const uint8_t* words, int64_t words_len, const uint8_t* dir,
                               int64_t dir_len, const int32_t* streams, SlangIo** pipes,
                               SlangIo** child, int64_t* id) {
  ProgramToStart program{.words = words_of(text_of(words, words_len)),
                         .directory = std::string(text_of(dir, dir_len)),
                         .streams = {}};
  for (std::size_t i = 0; i < program.streams.size(); ++i)
    program.streams[i] = static_cast<StreamTarget>(streams[i]);

  // What this program has printed comes before what the other one prints.
  (void)slang_rt_stdout_flush();
  StartedProgram started;
  bool is_not_found = false;
  std::int32_t error = 0;
  {
    const BlockingScope makes_up_for_this_worker;
    error = start_program(program, started, is_not_found);
  }
  if (error != 0)
    return is_not_found ? SLANG_PROCESS_NOT_FOUND : error;
  *child = adopt(started.descriptor);
  *id = started.id;
  for (std::size_t i = 0; i < started.pipes.size(); ++i)
    pipes[i] = started.pipes[i] >= 0 ? adopt(started.pipes[i]) : nullptr;
  return 0;
}

int64_t slang_rt_process_try_wait(SlangIo* child, uint32_t* seen) {
  *seen = unwrap(child)->changes(Side::Read);
  return collect_program(unwrap(child)->fd());
}

int32_t slang_rt_process_end(SlangIo* child, int32_t at_once) {
  return end_program_of(unwrap(child)->fd(), at_once != 0);
}

int64_t slang_rt_process_id(void) {
  return this_process_id();
}

void slang_rt_process_exit(int32_t status) {
  restore_stop_signals(); // the last write may have to wait for a reader; then a signal ends it
  slang_rt_stdout_finish();
  end_this_process(status);
}

int32_t slang_rt_process_watch_stops(SlangIo** requests) {
  int descriptor = -1;
  if (const std::int32_t error = watch_stop_requests(descriptor); error != 0)
    return error;
  *requests = adopt(descriptor);
  return 0;
}

} // extern "C"
/// @endcond
