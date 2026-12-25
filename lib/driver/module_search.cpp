/// @file
/// @brief Looking for the project, its packages, and `std`.

#include "module_search.hpp"

#include "slang/module/lockfile.hpp"
#include "slang/module/manifest.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <system_error>
#include <unistd.h>
#include <utility>

namespace slang::driver {

std::filesystem::path get_self_exe_dir() {
  char buf[4096];
  const ssize_t n = ::readlink("/proc/self/exe", buf, sizeof(buf) - 1);
  if (n <= 0)
    return {};
  buf[n] = '\0';
  return std::filesystem::path(buf).parent_path();
}

module::ModuleSearchConfig build_search_config(const std::filesystem::path& entry_dir,
                                               std::string_view std_override) {
  module::ModuleSearchConfig cfg;
  std::error_code ec;
  std::filesystem::path cur = entry_dir.empty() ? std::filesystem::current_path(ec)
                                                : std::filesystem::absolute(entry_dir, ec);
  while (!cur.empty()) {
    if (std::filesystem::exists(cur / "slang.toml", ec)) {
      cfg.project_root = cur;
      if (auto m = module::load_manifest_file(cur / "slang.toml"))
        cfg.manifest = std::move(*m);
      if (std::filesystem::exists(cur / "slang.lock", ec)) {
        if (auto l = module::load_lockfile_file(cur / "slang.lock"))
          cfg.lockfile = std::move(*l);
      }
      break;
    }
    if (cur == cur.parent_path())
      break;
    cur = cur.parent_path();
  }
  if (cfg.project_root.empty()) {
    // `slangc main.sl` names no directory: look in the current one.
    cfg.project_root = entry_dir.empty() ? "." : entry_dir;
  }

  if (!std_override.empty()) {
    cfg.std_root = std::filesystem::path(std_override);
  } else if (const char* env_std = std::getenv("SLANG_STD_PATH")) {
    cfg.std_root = std::filesystem::path(env_std);
  } else {
    const auto exe_dir = get_self_exe_dir();
    const auto installed = exe_dir / kInstalledFiles / "std";
    if (!exe_dir.empty() && std::filesystem::exists(exe_dir / "../../std", ec)) {
      cfg.std_root = std::filesystem::weakly_canonical(exe_dir / "../../std", ec);
    } else if (!exe_dir.empty() && std::filesystem::exists(installed, ec)) {
      cfg.std_root = std::filesystem::weakly_canonical(installed, ec);
    } else if (!cfg.project_root.empty() && std::filesystem::exists(cfg.project_root / "std", ec)) {
      cfg.std_root = cfg.project_root / "std";
    } else if (std::filesystem::exists(SLANG_SOURCE_STD_DIR, ec)) {
      // Running from a build directory, wherever it is.
      cfg.std_root = SLANG_SOURCE_STD_DIR;
    }
  }
  return cfg;
}

bool is_foreign(const std::filesystem::path& dir, const module::ModuleSearchConfig& cfg) {
  const auto is_below = [&dir](const std::filesystem::path& root) {
    if (root.empty())
      return false;
    std::error_code ec;
    const auto rel = std::filesystem::relative(dir, root, ec);
    return !ec && !rel.empty() && *rel.begin() != "..";
  };
  if (is_below(cfg.std_root))
    return true;
  return std::ranges::any_of(cfg.lockfile.packages, [&](const auto& package) {
    std::filesystem::path root = package.root;
    if (root.is_relative() && !cfg.project_root.empty())
      root = cfg.project_root / root;
    return is_below(root);
  });
}

} // namespace slang::driver
