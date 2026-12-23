/// @file
/// @brief Reads the sources of the compiler and the runtime and looks for code that would only be
///        right on some systems.
///
/// Such code works on the machine of whoever writes it, so no other test notices. What a system
/// needs belongs in the few files named here, or comes from the description of the target.

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

namespace {

/// What compilers define for one architecture.
constexpr std::array<std::string_view, 18> kArchitectureMacros{
    "__x86_64__", "__i386__",      "__aarch64__", "__arm__",     "__ARM_",   "__riscv",
    "__s390",     "__powerpc",     "__mips",      "__loongarch", "__wasm",   "__AVX",
    "__SSE",      "__BYTE_ORDER_", "_M_X64",      "_M_ARM",      "__LP64__", "__SIZEOF_"};

/// Files that may ask for the architecture that they are compiled for.
constexpr std::array<std::string_view, 5> kKnowArchitectures{
    "bigint_internal.hpp", "rt_cpu_features.cpp", "rt_stack.cpp", "target_constants.hpp",
    "target_features.cpp"};

/// Types of C whose size differs between systems.
constexpr std::array<std::string_view, 5> kVaryingTypes{"size_t", "intptr_t", "ptrdiff_t", "long",
                                                        "off_t"};

/// @brief Reads a file without its comments.
/// @param path The file.
/// @return Its lines; places in them are those of the file.
std::vector<std::string> code_lines(const std::filesystem::path& path) {
  std::ifstream source(path);
  std::vector<std::string> lines;
  for (std::string line; std::getline(source, line);)
    lines.push_back(line.substr(0, line.find("//")));
  return lines;
}

/// @brief Lists the C++ sources and headers of a folder of the project.
/// @param folder The folder, from the root of the project.
/// @return Their paths.
std::vector<std::filesystem::path> sources_in(std::string_view folder) {
  std::vector<std::filesystem::path> found;
  const auto root = std::filesystem::path(SLANG_PROJECT_FOLDER) / folder;
  for (const auto& entry : std::filesystem::recursive_directory_iterator(root)) {
    const std::string kind = entry.path().extension().string();
    if (kind == ".cpp" || kind == ".hpp" || kind == ".h")
      found.push_back(entry.path());
  }
  return found;
}

/// @brief Tells whether code asks for an architecture.
/// @param line A line without comments.
/// @return Whether it names a macro of kArchitectureMacros.
bool names_architecture(std::string_view line) {
  return std::ranges::any_of(kArchitectureMacros,
                             [&](std::string_view macro) { return line.contains(macro); });
}

/// @brief Finds the first choice by architecture that leaves the other architectures without code.
/// @param lines Code of a file.
/// @return The number of the line where it ends, or 0.
int find_incomplete_choice(const std::vector<std::string>& lines) {
  /// One `#if` that is not closed yet.
  struct Choice {
    bool is_by_architecture; ///< One of its conditions names an architecture.
    bool has_else;           ///< It covers the rest.
  };

  std::vector<Choice> open;
  int number = 0;
  for (const std::string_view line : lines) {
    ++number;
    if (line.starts_with("#if"))
      open.push_back({.is_by_architecture = names_architecture(line), .has_else = false});
    else if (open.empty())
      continue;
    else if (line.starts_with("#elif"))
      open.back().is_by_architecture |= names_architecture(line);
    else if (line.starts_with("#else"))
      open.back().has_else = true;
    else if (line.starts_with("#endif")) {
      if (open.back().is_by_architecture && !open.back().has_else)
        return number;
      open.pop_back();
    }
  }
  return 0;
}

/// @brief Finds a type whose size differs between systems in the declaration of a C function.
/// @param lines Code of a header.
/// @return The declaration, or nothing.
std::string find_varying_signature(const std::vector<std::string>& lines) {
  std::string declaration;
  for (const std::string& line : lines) {
    if (declaration.empty() && (!line.contains("slang_rt_") || line.starts_with('#')))
      continue;
    declaration += line + ' ';
    if (!line.contains(';'))
      continue;
    const bool varies = std::ranges::any_of(kVaryingTypes, [&](std::string_view type) {
      return declaration.contains(std::string(type) + ' ') ||
             declaration.contains(std::string(type) + '*');
    });
    if (varies)
      return declaration;
    declaration.clear();
  }
  return {};
}

} // namespace

TEST_CASE("Few files ask for the architecture that they are compiled for", "[portability]") {
  int files = 0;
  for (const std::string_view folder : {"lib", "include", "tools"}) {
    for (const auto& path : sources_in(folder)) {
      ++files;
      if (std::ranges::contains(kKnowArchitectures, path.filename().string()))
        continue;
      int number = 0;
      for (const std::string& line : code_lines(path)) {
        ++number;
        INFO(path.string() << ':' << number << ": " << line);
        CHECK_FALSE(names_architecture(line));
      }
    }
  }
  CHECK(files > 200);
}

TEST_CASE("Each choice by architecture has code for the ones that nobody thought of",
          "[portability]") {
  CHECK(find_incomplete_choice({"#if defined(__x86_64__)", "#endif"}) == 2);
  CHECK(find_incomplete_choice({"#if A", "#elif defined(__arm__)", "#endif"}) == 3);
  CHECK(find_incomplete_choice({"#if defined(__arm__)", "#if A", "#else", "#endif", "#endif"}) ==
        5);
  CHECK(find_incomplete_choice({"#if defined(__arm__)", "#else", "#endif", "#if A", "#endif"}) ==
        0);
  for (const std::string_view folder : {"lib", "include", "tools"}) {
    for (const auto& path : sources_in(folder)) {
      INFO(path.string());
      CHECK(find_incomplete_choice(code_lines(path)) == 0);
    }
  }
}

TEST_CASE("The runtime's functions take and return the same on every system", "[portability]") {
  CHECK_FALSE(find_varying_signature({"void slang_rt_a(int x,", "  size_t size);"}).empty());
  CHECK_FALSE(find_varying_signature({"size_t slang_rt_b(void);"}).empty());
  CHECK_FALSE(find_varying_signature({"void slang_rt_c(size_t* out);"}).empty());
  CHECK(find_varying_signature({"  size_t length;", "void slang_rt_d(uint64_t size);"}).empty());
  for (const auto& path : sources_in("include/slang/runtime")) {
    INFO(path.string());
    CHECK(find_varying_signature(code_lines(path)) == "");
  }
}
