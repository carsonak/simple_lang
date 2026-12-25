/// @file
/// @brief Reads language tests: what a file's name and header ask for.

#include "lang_test.hpp"
#include "text.hpp"

#include "slang/support/process.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <fstream>
#include <iterator>
#include <optional>
#include <set>
#include <span>
#include <utility>

namespace slang::lang_test {

namespace fs = std::filesystem;
using detail::lines;
using detail::to_number;
using detail::words;

namespace {

/// @brief Returns what a test shows according to its name.
/// @param name File name without `.sl`, or directory name.
/// @return The kind, or `std::nullopt` when the name does not say.
std::optional<Kind> kind_of(std::string_view name) {
  constexpr std::array<std::pair<std::string_view, Kind>, 5> kKinds{{
      {".ok", Kind::Ok},
      {".reject", Kind::Reject},
      {".trap", Kind::Trap},
      {".run", Kind::Run},
      {".ir", Kind::Ir},
  }};
  for (const auto& [ending, kind] : kKinds) {
    if (name.ends_with(ending))
      return kind;
  }
  return std::nullopt;
}

/// @brief Applies a line `//@ key: value` to a test.
/// @param text What follows `//@`.
/// @param test Test to change.
/// @return Nothing, or what is wrong with the line.
std::expected<void, std::string> read_header(std::string_view text, LangTest& test) {
  const std::size_t colon = text.find(':');
  const std::vector<std::string> key = words(text.substr(0, colon));
  if (colon == std::string_view::npos || key.size() != 1)
    return std::unexpected("expected '//@ key: value'");
  const std::vector<std::string> values = words(text.substr(colon + 1));
  if (values.empty())
    return std::unexpected(std::format("'{}' has no value", key[0]));

  const auto number = [&](auto use) -> std::expected<void, std::string> {
    const auto value = to_number(values[0]);
    if (!value || values.size() != 1)
      return std::unexpected(std::format("'{}' needs one number", key[0]));
    use(*value);
    return {};
  };
  if (key[0] == "rule") {
    test.rules.insert(test.rules.end(), values.begin(), values.end());
  } else if (key[0] == "args") {
    test.args = values;
  } else if (key[0] == "flags") {
    test.flags = values;
  } else if (key[0] == "stdin") {
    test.input = test.entry.parent_path() / values[0];
    if (!fs::exists(test.input))
      return std::unexpected(std::format("no file '{}'", values[0]));
  } else if (key[0] == "trap") {
    if (test.kind != Kind::Trap)
      return std::unexpected("'trap' is for x.trap.sl");
    test.trap = values[0];
  } else if (key[0] == "exit") {
    if (test.kind != Kind::Run && test.kind != Kind::Ok)
      return std::unexpected("'exit' is for x.run.sl and x.ok.sl");
    return number([&test](int n) { test.exit_status = n; });
  } else if (key[0] == "timeout") {
    return number([&test](int n) { test.timeout = std::chrono::seconds(n); });
  } else if (key[0] == "matrix") {
    if (test.kind != Kind::Run && test.kind != Kind::Trap)
      return std::unexpected("'matrix' is for x.run.sl and x.trap.sl");
    return add_matrix_line(values, test.matrix);
  } else if (key[0] == "processor") {
    if (values[0] != "x86_64" && values[0] != "aarch64")
      return std::unexpected(std::format("'processor' is x86_64 or aarch64, not '{}'", values[0]));
    test.processor = values[0];
  } else {
    return std::unexpected(std::format("unknown key '{}'", key[0]));
  }
  return {};
}

/// @brief Reads the marks and the header lines of one file.
/// @param file File to read.
/// @param name Its name relative to the test.
/// @param test Test to extend.
/// @return Nothing, or what is wrong, with the line.
std::expected<void, std::string> read_marks(const fs::path& file, const std::string& name,
                                            LangTest& test) {
  const std::string text = read_file(file);
  std::size_t number = 0;
  for (const std::string_view line : lines(text)) {
    ++number;
    const auto fail = [&](std::string_view what) {
      return std::unexpected(std::format("{}:{}: {}", file.string(), number, what));
    };
    if (line.starts_with("//@")) {
      if (auto res = read_header(line.substr(3), test); !res)
        return fail(res.error());
    }
    const std::size_t mark = line.find("//~");
    if (mark == std::string_view::npos)
      continue;
    if (test.kind != Kind::Reject)
      return fail("'//~' is for x.reject.sl");
    std::string_view rest = line.substr(mark + 3);
    std::size_t up = 0;
    while (rest.starts_with('^')) {
      rest.remove_prefix(1);
      ++up;
    }
    const std::vector<std::string> codes = words(rest);
    if (codes.empty() || up >= number)
      return fail("'//~' needs a code and a line to belong to");
    for (const std::string& code : codes)
      test.expected.push_back({.file = name, .line = number - up, .code = code});
  }
  return {};
}

} // namespace

std::string read_file(const fs::path& path) {
  std::ifstream file(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

std::expected<LangTest, std::string> read_test(const fs::path& path) {
  const bool is_project = fs::is_directory(path);
  LangTest test{.path = fs::absolute(path).lexically_normal()};
  test.entry = is_project ? test.path / "main.sl" : test.path;
  const auto kind = kind_of(is_project ? path.filename().string() : path.stem().string());
  if (!kind) {
    return std::unexpected(std::format("{}: the name does not say what it tests; use .ok, .reject, "
                                       ".trap, .run, or .ir before the end",
                                       path.string()));
  }
  test.kind = *kind;

  std::vector<fs::path> files;
  if (is_project) {
    for (const auto& file : fs::recursive_directory_iterator(test.path)) {
      if (file.path().extension() == ".sl")
        files.push_back(file.path());
      if (file.path().filename().string().ends_with("_test.sl"))
        test.is_test_files = true;
    }
  } else {
    files.push_back(test.entry);
  }
  for (const fs::path& file : files) {
    const std::string name = file.lexically_relative(test.entry.parent_path()).string();
    if (auto res = read_marks(file, name, test); !res)
      return std::unexpected(res.error());
  }
  if (test.kind == Kind::Reject && test.expected.empty())
    return std::unexpected(std::format("{}: no line is marked with '//~'", path.string()));
  if (test.kind == Kind::Trap && test.trap.empty())
    return std::unexpected(std::format("{}: no '//@ trap: code'", path.string()));
  return test;
}

TestList find_tests(const fs::path& root) {
  TestList found;
  const auto add = [&found](const fs::path& path) {
    if (auto test = read_test(path))
      found.tests.push_back(*std::move(test));
    else
      found.problems.push_back(std::move(test.error()));
  };
  const auto add_document = [&found](const fs::path& path) {
    TestList examples = doc_tests(path);
    std::ranges::move(examples.tests, std::back_inserter(found.tests));
    std::ranges::move(examples.problems, std::back_inserter(found.problems));
  };
  const auto is_project = [](const fs::path& path) {
    return fs::is_directory(path) && fs::exists(path / "slang.toml");
  };
  if (!fs::exists(root)) {
    found.problems.push_back(std::format("{} does not exist", root.string()));
    return found;
  }
  if (root.extension() == ".md") {
    add_document(root);
    return found;
  }
  if (!fs::is_directory(root) || is_project(root)) {
    add(root);
    return found;
  }
  for (auto it = fs::recursive_directory_iterator(root); it != fs::recursive_directory_iterator{};
       ++it) {
    if (is_project(it->path())) {
      it.disable_recursion_pending();
      add(it->path());
    } else if (it->path().extension() == ".sl") {
      add(it->path());
    } else if (it->path().extension() == ".md") {
      add_document(it->path());
    }
  }
  std::ranges::sort(found.tests, {}, &LangTest::path);
  std::ranges::sort(found.problems);

  // Name up to the first dot, with its directory.
  const auto stem = [](const LangTest& test) {
    const std::string name = test.path.filename().string();
    return test.path.parent_path() / name.substr(0, name.find('.'));
  };
  std::set<fs::path> accepted;
  for (const LangTest& test : found.tests) {
    if (test.kind == Kind::Ok || test.kind == Kind::Run)
      accepted.insert(stem(test));
  }
  for (const LangTest& test : found.tests) {
    if (test.source.empty() && (test.kind == Kind::Reject || test.kind == Kind::Trap) &&
        !accepted.contains(stem(test)))
      found.problems.push_back(std::format("{}: no accepted twin {}.ok.sl or .run.sl",
                                           test.path.string(), stem(test).filename().string()));
  }
  return found;
}

} // namespace slang::lang_test
