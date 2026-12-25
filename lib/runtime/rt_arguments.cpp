/// @file
/// @brief The arguments that the program was started with, for `std.env.args()`.

#include "program_start.hpp"

#include "slang/runtime/rt_os.h"

#include <mutex>
#include <string>
#include <vector>

namespace {

/// @brief Stores process-wide CLI arguments for `std.env.args()`.
struct ProcessArgsStore {
  std::mutex mu;
  std::vector<std::string> args;
};

/// @brief Returns the process-wide ProcessArgsStore singleton.
/// @return Reference to ProcessArgsStore.
ProcessArgsStore& process_args_store() {
  static ProcessArgsStore store;
  return store;
}

} // namespace

// Documented in rt_os.h.
/// @cond
extern "C" {

void slang_rt_set_args(int32_t argc, const char* const* argv) {
  slang::rt::prepare_process(); // every program calls this first
  auto& store = process_args_store();
  std::scoped_lock lock(store.mu);
  store.args.clear();
  if (argv == nullptr || argc <= 0)
    return;
  store.args.reserve(static_cast<std::size_t>(argc));
  for (int32_t i = 0; i < argc; ++i)
    store.args.emplace_back(argv[i] != nullptr ? argv[i] : "");
}

int64_t slang_rt_args_count(void) {
  auto& store = process_args_store();
  std::scoped_lock lock(store.mu);
  return static_cast<int64_t>(store.args.size());
}

void slang_rt_arg_at(int64_t index, SlangStr* out) {
  auto& store = process_args_store();
  std::scoped_lock lock(store.mu);
  *out = {.ptr = "", .len = 0};
  if (index < 0 || static_cast<std::uint64_t>(index) >= store.args.size())
    return;
  const auto& s = store.args[static_cast<std::size_t>(index)];
  *out = {.ptr = s.c_str(), .len = s.size()};
}

} // extern "C"
/// @endcond
