/// @file
/// @brief The arguments that the program was started with, for `std.env.args()`.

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

SlangStr slang_rt_arg_at(int64_t index) {
  auto& store = process_args_store();
  std::scoped_lock lock(store.mu);
  if (index < 0 || static_cast<std::size_t>(index) >= store.args.size())
    return SlangStr{.ptr = "", .len = 0};
  const auto& s = store.args[static_cast<std::size_t>(index)];
  return SlangStr{.ptr = s.c_str(), .len = static_cast<int64_t>(s.size())};
}

} // extern "C"
/// @endcond
