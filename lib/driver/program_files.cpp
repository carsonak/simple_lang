/// @file
/// @brief Finds the files of a program by looking for `fun main`.

#include "program_files.hpp"

#include "parsed_files.hpp"

#include "slang/diag/diagnostic.hpp"
#include "slang/lexer/lexer.hpp"
#include "slang/source/source_buffer.hpp"
#include "slang/support/format.hpp"

#include <algorithm>
#include <cstddef>
#include <system_error>
#include <utility>

namespace slang::driver {

namespace {

/// @brief Splits a text into tokens and ignores what is wrong in it.
/// @param text Source text; the tokens refer to it.
/// @return The tokens.
std::vector<lexer::Token> tokens_of(const source::SourceBuffer& text) {
  diag::DiagnosticEngine quiet;
  lexer::Lexer lexer(text, quiet);
  return lexer.tokenize_all();
}

/// @brief Looks for `fun main` outside of braces.
/// @param tokens Tokens of a file.
/// @return `true` if it is there.
bool has_main(const std::vector<lexer::Token>& tokens) {
  std::size_t depth = 0;
  for (std::size_t i = 0; i + 1 < tokens.size(); ++i) {
    const lexer::TokenKind kind = tokens[i].kind;
    if (kind == lexer::TokenKind::LBrace)
      ++depth;
    else if (kind == lexer::TokenKind::RBrace && depth > 0)
      --depth;
    else if (kind == lexer::TokenKind::KwFun && depth == 0 && tokens[i + 1].lexeme == "main")
      return true;
  }
  return false;
}

} // namespace

bool declares_main(std::string_view text) {
  const source::SourceBuffer buffer("", std::string(text), 0);
  return has_main(tokens_of(buffer));
}

ProgramFiles files_beside(const std::filesystem::path& entry) {
  ProgramFiles found;
  const auto folder = entry.has_parent_path() ? entry.parent_path() : std::filesystem::path(".");
  const auto files = module::discover_module_files(folder, true);
  if (!files)
    return found;
  std::error_code ec;
  for (const auto& path : *files) {
    if (std::filesystem::equivalent(path, entry, ec))
      continue;
    auto text = read_file_contents(path.string());
    if (!text)
      continue;
    const source::SourceBuffer buffer(path.string(), std::move(*text), 0);
    const auto tokens = tokens_of(buffer);
    if (!module::is_test_file(path) && !has_main(tokens)) {
      found.shared.push_back(entry.has_parent_path() ? path : path.filename());
      continue;
    }
    for (const lexer::Token& token : tokens) {
      if (token.kind == lexer::TokenKind::Identifier)
        found.names_elsewhere.emplace_back(token.lexeme);
    }
  }
  auto& names = found.names_elsewhere;
  std::ranges::sort(names);
  names.erase(std::ranges::unique(names).begin(), names.end());
  return found;
}

std::expected<std::vector<std::filesystem::path>, std::string>
programs_in(const std::filesystem::path& folder) {
  auto files = module::discover_module_files(folder, false);
  if (!files)
    return std::unexpected(std::move(files.error()));
  std::erase_if(*files, [](const std::filesystem::path& path) {
    const auto text = read_file_contents(path.string());
    return !text || !declares_main(*text);
  });
  return files;
}

std::expected<std::filesystem::path, std::string>
only_program_in(const std::filesystem::path& folder) {
  const auto programs = programs_in(folder);
  if (!programs)
    return std::unexpected(programs.error());
  if (programs->empty())
    return std::unexpected(support::format("no file in '{}' has a 'fun main'", folder.string()));
  if (programs->size() == 1)
    return programs->front();
  std::string names;
  for (const auto& path : *programs)
    names += support::format("{}'{}'", names.empty() ? "" : ", ", path.filename().string());
  return std::unexpected(support::format("'{}' has {} programs: {}; name the file of one",
                                         folder.string(), programs->size(), names));
}

std::expected<std::filesystem::path, std::string>
program_of_project(const module::ModuleSearchConfig& cfg) {
  std::error_code ec;
  if (!std::filesystem::exists(cfg.project_root / "slang.toml", ec))
    return std::unexpected("no input file, and no slang.toml here or in a directory above");
  auto entry = module::entry_of(cfg);
  if (std::filesystem::is_regular_file(entry, ec))
    return entry;
  return only_program_in(entry).transform_error(
      [](const std::string& why) { return support::format("no input file, and {}", why); });
}

} // namespace slang::driver
