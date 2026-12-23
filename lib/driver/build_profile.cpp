/// @file
/// @brief Implementation of profiles and `[build]` settings.

#include "build_profile.hpp"

#include "slang/codegen/target_cpu.hpp"
#include "slang/support/format.hpp"
#include "slang/support/spelling.hpp"

#include <set>

namespace slang::driver {

namespace {

/// @brief Fills what @p into leaves open from @p from.
/// @param into Settings that win.
/// @param from Settings below them.
void fill(module::BuildSettings& into, const module::BuildSettings& from) {
  if (!into.target_cpu)
    into.target_cpu = from.target_cpu;
  if (!into.opt_level)
    into.opt_level = from.opt_level;
  if (!into.trace)
    into.trace = from.trace;
  if (!into.overflow_checks)
    into.overflow_checks = from.overflow_checks;
  if (!into.frame_pointers)
    into.frame_pointers = from.frame_pointers;
}

/// @brief The settings of a built-in profile.
/// @param name A profile name.
/// @param[out] known Set when the profile is built in.
/// @return Its settings; none for `dev`.
module::BuildSettings built_in(const std::string& name, bool& known) {
  module::BuildSettings out;
  known = name == "dev" || name == "release";
  if (name == "release") {
    out.opt_level = 2;
    out.trace = "names";
  }
  return out;
}

/// @brief The settings that a profile of `slang.toml` gives, with what it inherits.
/// @param name The profile.
/// @param manifest `slang.toml`, or null.
/// @param seen Profiles on the way here, to find a cycle.
/// @param[out] built Settings of the built-in profile at the root, which rank below `[build]`.
/// @return Settings of `slang.toml`'s profiles, or the error.
std::expected<module::BuildSettings, std::string> resolve(const std::string& name,
                                                          const module::Manifest* manifest,
                                                          std::set<std::string>& seen,
                                                          module::BuildSettings& built) {
  if (!seen.insert(name).second)
    return std::unexpected(support::format("profile '{}' inherits from itself", name));
  bool known = false;
  const module::BuildSettings own_built = built_in(name, known);
  const module::BuildSettings* written = nullptr;
  if (manifest != nullptr)
    if (const auto it = manifest->profiles.find(name); it != manifest->profiles.end())
      written = &it->second;
  if (written == nullptr) {
    if (!known) {
      support::Closest near(name);
      near.offer("dev");
      near.offer("release");
      if (manifest != nullptr)
        for (const auto& [other, _] : manifest->profiles)
          near.offer(other);
      const std::string hint = near.hint();
      return std::unexpected(
          support::format("there is no profile '{}'{}{}", name, hint.empty() ? "" : "; ", hint));
    }
    built = own_built;
    return module::BuildSettings{};
  }
  module::BuildSettings out = *written;
  if (!written->inherits.empty()) {
    auto parent = resolve(written->inherits, manifest, seen, built);
    if (!parent)
      return std::unexpected(parent.error());
    fill(out, *parent);
  } else {
    built = own_built;
  }
  return out;
}

} // namespace

std::expected<void, std::string> apply_build_settings(DriverOptions& opts,
                                                      const module::Manifest* manifest) {
  const std::string name = opts.profile.empty() ? "dev" : opts.profile;
  std::set<std::string> seen;
  module::BuildSettings built;
  auto settings = resolve(name, manifest, seen, built);
  if (!settings)
    return std::unexpected(settings.error());
  if (manifest != nullptr)
    fill(*settings, manifest->build);
  fill(*settings, built);
  const auto open = [&](const char* option) {
    return !opts.given.contains(option);
  };
  if (settings->opt_level && open("-O"))
    opts.opt_level = static_cast<codegen::OptLevel>(*settings->opt_level);
  if (settings->trace && open("--trace"))
    opts.trace = *settings->trace == "none"    ? TraceLevel::None
                 : *settings->trace == "names" ? TraceLevel::Names
                                               : TraceLevel::Lines;
  if (settings->overflow_checks && open("--overflow-checks"))
    opts.overflow_checks = *settings->overflow_checks;
  if (settings->frame_pointers && open("--frame-pointers"))
    opts.frame_pointers = *settings->frame_pointers;
  if (settings->target_cpu && open("--target-cpu"))
    opts.target_cpu = *settings->target_cpu;
  return {};
}

std::expected<void, std::string> select_code_target(const DriverOptions& opts) {
  if (auto target = codegen::select_target(opts.target); !target)
    return target;
  if (codegen::pointer_bits() != 64)
    return std::unexpected(support::format(
        "'{}' is a {}-bit system; simple_lang makes code for 64-bit systems only so far",
        opts.target, codegen::pointer_bits()));
  if (!codegen::targets_host()) {
    if (opts.command == Command::Run || opts.command == Command::Test ||
        opts.command == Command::Repl)
      return std::unexpected(
          support::format("code made for {} cannot run here; only build can make it", opts.target));
    if (opts.command == Command::Build && opts.emit == Emit::Exe)
      return std::unexpected(support::format(
          "a program for {} cannot be linked here; write --emit=obj and link it with "
          "that system's tools",
          opts.target));
  }
  // `run` and `test` make code for this machine unless told otherwise.
  const std::string cpu = codegen::targets_host() ? target_cpu_name(opts) : opts.target_cpu;
  return codegen::select_target_cpu(cpu);
}

} // namespace slang::driver
