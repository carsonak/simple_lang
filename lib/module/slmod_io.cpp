/// @file
/// @brief Implementation of binary `.slmod` interface serialization and deserialization.

#include "slang/module/slmod_io.hpp"

#include "slang/hir/module.hpp"
#include "slang/support/format.hpp"

#include <cstring>
#include <fstream>

namespace slang::module {

namespace {

constexpr char kSlmodMagic[8] = {'S', 'L', 'M', 'O', 'D', '\0', '\1', '\0'};

/// @brief Writes a trivially copyable scalar value in the byte order of this machine:
/// the files stay in its own cache.
/// @tparam T Integral type.
/// @param os Output stream.
/// @param val Scalar value.
template <typename T> void write_scalar(std::ostream& os, T val) {
  os.write(reinterpret_cast<const char*>(&val), sizeof(T));
}

/// @brief Reads a trivially copyable scalar value from a binary stream.
/// @tparam T Integral type.
/// @param is Input stream.
/// @param out Destination scalar.
/// @return `true` if bytes were read successfully.
template <typename T> bool read_scalar(std::istream& is, T& out) {
  return static_cast<bool>(is.read(reinterpret_cast<char*>(&out), sizeof(T)));
}

/// @brief Writes a length-prefixed UTF-8 string to a binary stream.
/// @param os Output stream.
/// @param s String view to write.
void write_string(std::ostream& os, std::string_view s) {
  write_scalar<std::uint32_t>(os, static_cast<std::uint32_t>(s.size()));
  if (!s.empty())
    os.write(s.data(), static_cast<std::streamsize>(s.size()));
}

/// @brief Reads a length-prefixed UTF-8 string from a binary stream.
/// @param is Input stream.
/// @param out Destination string.
/// @return `true` on success.
bool read_string(std::istream& is, std::string& out) {
  std::uint32_t len = 0;
  if (!read_scalar(is, len) || len > (16U * 1024U * 1024U))
    return false;
  out.resize(len);
  if (len == 0)
    return true;
  return static_cast<bool>(is.read(out.data(), static_cast<std::streamsize>(len)));
}

} // namespace

std::uint64_t compute_source_hash(std::string_view text) noexcept {
  std::uint64_t hash = 14695981039346656037ULL;
  for (unsigned char b : text) {
    hash ^= b;
    hash *= 1099511628211ULL;
  }
  return hash;
}

SlmodArtifact extract_slmod(const hir::HirModule& mod, std::uint64_t source_hash) {
  SlmodArtifact art;
  art.module_name = mod.name;
  art.source_hash = source_hash;

  for (const auto& s : mod.structs) {
    if (!s.is_pub || s.name.starts_with("std."))
      continue;
    SlmodStruct ss{
        .name = s.name,
        .is_packed = s.is_packed,
        .implements_drop = s.implements_drop,
    };
    for (const auto& f : s.fields)
      ss.fields.emplace_back(f.name, mod.types.to_string(f.type));
    art.structs.push_back(std::move(ss));
  }

  for (const auto& fn : mod.functions) {
    if (!fn.is_pub || fn.name.starts_with("std."))
      continue;
    SlmodFunction sf{
        .name = fn.name,
        .ret_type = mod.types.to_string(fn.ret_type),
        .allocates = fn.allocates,
        .is_suspending = fn.is_suspending,
        .waits = fn.waits,
        .has_loop = fn.has_loop,
        .hides_region = fn.hides_region,
        .hides_one_coroutine = fn.hides_one_coroutine,
        .hides_destructor = fn.hides_destructor,
        .no_capture_params = fn.no_capture_params,
    };
    for (hir::LocalId pid : fn.params)
      sf.params.push_back(mod.types.to_string(fn.locals[pid].type));
    art.functions.push_back(std::move(sf));
  }
  return art;
}

SlmodArtifact extract_slmod_summary(const hir::HirModule& mod, std::string_view module_name,
                                    std::uint64_t source_hash) {
  SlmodArtifact art;
  art.module_name = std::string(module_name);
  art.source_hash = source_hash;
  for (const auto& fn : mod.functions) {
    if (fn.is_instance || fn.is_closure_lifted || fn.module != module_name)
      continue;
    SlmodFunction sf{
        .name = fn.name,
        .ret_type = mod.types.to_string(fn.ret_type),
        .allocates = fn.allocates,
        .is_suspending = fn.is_suspending,
        .waits = fn.waits,
        .has_loop = fn.has_loop,
        .hides_region = fn.hides_region,
        .hides_one_coroutine = fn.hides_one_coroutine,
        .hides_destructor = fn.hides_destructor,
        .no_capture_params = fn.no_capture_params,
    };
    art.functions.push_back(std::move(sf));
  }
  return art;
}

std::expected<void, std::string> write_slmod_file(const SlmodArtifact& artifact,
                                                  const std::filesystem::path& path) {
  std::ofstream os(path, std::ios::binary | std::ios::trunc);
  if (!os) {
    return std::unexpected(support::format("failed to open '{}' for writing", path.string()));
  }
  os.write(kSlmodMagic, sizeof(kSlmodMagic));
  write_scalar<std::uint32_t>(os, artifact.format_version);
  write_string(os, artifact.module_name);
  write_scalar<std::uint64_t>(os, artifact.source_hash);

  write_scalar<std::uint32_t>(os, static_cast<std::uint32_t>(artifact.structs.size()));
  for (const auto& s : artifact.structs) {
    write_string(os, s.name);
    write_scalar<std::uint8_t>(os, s.is_packed ? 1U : 0U);
    write_scalar<std::uint8_t>(os, s.implements_drop ? 1U : 0U);
    write_scalar<std::uint32_t>(os, static_cast<std::uint32_t>(s.fields.size()));
    for (const auto& [fname, fty] : s.fields) {
      write_string(os, fname);
      write_string(os, fty);
    }
  }

  write_scalar<std::uint32_t>(os, static_cast<std::uint32_t>(artifact.functions.size()));
  for (const auto& f : artifact.functions) {
    write_string(os, f.name);
    write_scalar<std::uint32_t>(os, static_cast<std::uint32_t>(f.params.size()));
    for (const auto& p : f.params)
      write_string(os, p);
    write_string(os, f.ret_type);
    write_scalar<std::uint8_t>(os, f.allocates ? 1U : 0U);
    write_scalar<std::uint8_t>(os, f.is_suspending ? 1U : 0U);
    write_scalar<std::uint8_t>(os, f.waits ? 1U : 0U);
    write_scalar<std::uint8_t>(os, f.has_loop ? 1U : 0U);
    write_scalar<std::uint8_t>(os, f.hides_region ? 1U : 0U);
    write_scalar<std::uint8_t>(os, f.hides_one_coroutine ? 1U : 0U);
    write_scalar<std::uint8_t>(os, f.hides_destructor ? 1U : 0U);
    write_scalar<std::uint64_t>(os, f.no_capture_params);
  }

  if (!os.good()) {
    return std::unexpected(support::format("I/O error writing '{}'", path.string()));
  }
  return {};
}

std::expected<SlmodArtifact, std::string> read_slmod_file(const std::filesystem::path& path) {
  std::ifstream is(path, std::ios::binary);
  if (!is) {
    return std::unexpected(support::format("failed to open '{}' for reading", path.string()));
  }

  char magic[sizeof(kSlmodMagic)]{};
  if (!is.read(magic, sizeof(magic)) || std::memcmp(magic, kSlmodMagic, sizeof(magic)) != 0) {
    return std::unexpected(support::format("'{}' is not a valid .slmod file", path.string()));
  }

  SlmodArtifact art;
  if (!read_scalar(is, art.format_version) || !read_string(is, art.module_name) ||
      !read_scalar(is, art.source_hash)) {
    return std::unexpected(support::format("truncated .slmod header in '{}'", path.string()));
  }
  if (art.format_version != 6) {
    return std::unexpected(support::format("unsupported .slmod version {} in '{}'",
                                           art.format_version, path.string()));
  }

  std::uint32_t n_structs = 0;
  if (!read_scalar(is, n_structs))
    return std::unexpected(std::string("truncated .slmod structs"));
  for (std::uint32_t i = 0; i < n_structs; ++i) {
    SlmodStruct s;
    std::uint8_t packed = 0;
    std::uint8_t drop = 0;
    std::uint32_t n_fields = 0;
    if (!read_string(is, s.name) || !read_scalar(is, packed) || !read_scalar(is, drop) ||
        !read_scalar(is, n_fields)) {
      return std::unexpected(std::string("truncated .slmod struct"));
    }
    s.is_packed = packed != 0;
    s.implements_drop = drop != 0;
    for (std::uint32_t j = 0; j < n_fields; ++j) {
      std::string fn;
      std::string ft;
      if (!read_string(is, fn) || !read_string(is, ft))
        return std::unexpected(std::string("truncated .slmod field"));
      s.fields.emplace_back(std::move(fn), std::move(ft));
    }
    art.structs.push_back(std::move(s));
  }

  std::uint32_t n_funs = 0;
  if (!read_scalar(is, n_funs))
    return std::unexpected(std::string("truncated .slmod functions"));
  for (std::uint32_t i = 0; i < n_funs; ++i) {
    SlmodFunction f;
    std::uint32_t n_params = 0;
    std::uint8_t allocs = 0;
    std::uint8_t susp = 0;
    std::uint8_t waits = 0;
    std::uint8_t has_loop = 0;
    std::uint8_t hides_reg = 0;
    std::uint8_t hides_coro = 0;
    std::uint8_t hides_drop = 0;
    if (!read_string(is, f.name) || !read_scalar(is, n_params))
      return std::unexpected(std::string("truncated .slmod function"));
    // The count is not trusted: memory is only taken for what the file really has.
    for (std::uint32_t j = 0; j < n_params; ++j) {
      if (!read_string(is, f.params.emplace_back()))
        return std::unexpected(std::string("truncated .slmod param"));
    }
    if (!read_string(is, f.ret_type) || !read_scalar(is, allocs) || !read_scalar(is, susp) ||
        !read_scalar(is, waits) || !read_scalar(is, has_loop) || !read_scalar(is, hides_reg) ||
        !read_scalar(is, hides_coro) || !read_scalar(is, hides_drop) ||
        !read_scalar(is, f.no_capture_params)) {
      return std::unexpected(std::string("truncated .slmod metadata"));
    }
    f.allocates = allocs != 0;
    f.is_suspending = susp != 0;
    f.waits = waits != 0;
    f.has_loop = has_loop != 0;
    f.hides_region = hides_reg != 0;
    f.hides_one_coroutine = hides_coro != 0;
    f.hides_destructor = hides_drop != 0;
    art.functions.push_back(std::move(f));
  }

  return art;
}

} // namespace slang::module
