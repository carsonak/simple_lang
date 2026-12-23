/// @file
/// @brief The help of `slangc` and of each command, made from command_table.hpp.

#include "command_table.hpp"

#include "slang/driver/driver.hpp"
#include "slang/support/format.hpp"

#include <algorithm>
#include <optional>

namespace slang::driver {

namespace {

/// @brief Writes one entry of a list: a head, and its text in a column that is wrapped at 80
///        characters.
/// @param out Destination.
/// @param head What is described.
/// @param text Its description.
void print_entry(std::ostream& out, std::string_view head, std::string_view text) {
  constexpr std::size_t kColumn = 28;
  constexpr std::size_t kWidth = 80;
  out << "  " << head;
  std::size_t at = 2 + head.size();
  if (at >= kColumn - 1) {
    out << '\n';
    at = 0;
  }
  bool first = true;
  while (!text.empty()) {
    const std::size_t room = kWidth - kColumn;
    std::size_t cut = text.size();
    if (cut > room) {
      cut = text.rfind(' ', room);
      if (cut == std::string_view::npos)
        cut = room;
    }
    out << std::string(first ? kColumn - at : kColumn, ' ') << text.substr(0, cut) << '\n';
    text.remove_prefix(std::min(text.size(), cut + 1));
    first = false;
  }
}

/// @brief Writes a paragraph wrapped at 80 characters.
/// @param out Destination.
/// @param text The paragraph.
void print_paragraph(std::ostream& out, std::string_view text) {
  constexpr std::size_t kWidth = 80;
  while (!text.empty()) {
    std::size_t cut = text.size();
    if (cut > kWidth) {
      cut = text.rfind(' ', kWidth);
      if (cut == std::string_view::npos)
        cut = kWidth;
    }
    out << text.substr(0, cut) << '\n';
    text.remove_prefix(std::min(text.size(), cut + 1));
  }
}

/// @brief Writes the options that a command takes.
/// @param out Destination.
/// @param commands The command, or `kAll` for those that every command takes.
void print_options(std::ostream& out, Commands commands) {
  for (const OptionInfo& o : kOptions) {
    if (commands == kAll ? o.commands != kAll : (o.commands & commands) == 0)
      continue;
    std::string head(o.name);
    if (o.name == "-O")
      head = "-O0 | -O1 | -O2 | -O3";
    else if (o.name == "--count")
      head += "[=alloc,region,coro]";
    else if (!o.value.empty())
      head += (o.name == "-o" ? " " : "=") + std::string(o.value);
    print_entry(out, head, o.help);
  }
}

} // namespace

void print_usage(std::ostream& out, std::optional<Command> topic) {
  if (topic && *topic != Command::Version) {
    const CommandInfo& c = info(*topic);
    out << "Usage: slangc " << c.name << " [options] " << c.args << "\n\n" << c.summary << ".\n";
    if (!c.details.empty())
      print_paragraph(out, c.details);
    out << "\nOptions:\n";
    print_options(out, bit(*topic));
    if (topic == Command::Run || topic == Command::Check || topic == Command::Build)
      out << "\nA file named '-' is read from standard input.\n";
    return;
  }
  out << "Usage: slangc <command> [options] [files]\n\nCommands:\n";
  for (const CommandInfo& c : kCommands)
    print_entry(out, support::format("{} {}", c.name, c.args), c.summary);
  out << "\nOptions of every command:\n";
  print_options(out, kAll);
  print_entry(out, "--version", "Show the version of slangc");
  out << "\n'slangc help <command>' shows the options of a command.\n";
}

std::string version_text() {
  return support::format("slangc {}", SLANG_VERSION);
}

} // namespace slang::driver
