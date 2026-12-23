/// @file
/// @brief Reads the DWARF line table: units, their files, and their line programs.

#include "line_table.hpp"

#if defined(__linux__)

#include <string>
#include <utility>

namespace slang::rt {

void LineTable::find(std::uintptr_t pc, TraceFrame& frame) {
  const auto line = image_.section(".debug_line");
  if (!line)
    return;
  relocations_ = image_.relocations_for(*line);
  ByteReader r = image_.read_section(*line);
  while (r.pos < r.size && !r.failed && frame.line == 0)
    line_unit(r, pc, frame);
}

std::uint64_t LineTable::relocated(ByteReader& r, std::size_t n) const {
  const auto found = relocations_.find(r.pos);
  const std::uint64_t raw = r.fixed(n);
  return found != relocations_.end() ? found->second : raw;
}

void LineTable::field(ByteReader& r, std::uint64_t form, std::size_t offset_size,
                      std::string_view& text, std::uint64_t& number) const {
  switch (form) {
  case 0x08:
    text = r.cstr();
    break; // string
  case 0x1f:
    text = image_.string_in(".debug_line_str", relocated(r, offset_size));
    break; // line_strp
  case 0x0e:
    text = image_.string_in(".debug_str", relocated(r, offset_size));
    break; // strp
  case 0x0b:
    number = r.fixed(1);
    break; // data1
  case 0x05:
    number = r.fixed(2);
    break; // data2
  case 0x06:
    number = r.fixed(4);
    break; // data4
  case 0x07:
    number = r.fixed(8);
    break; // data8
  case 0x0f:
    number = r.uleb();
    break; // udata
  case 0x1e:
    r.has(16) ? void(r.pos += 16) : void();
    break;     // data16
  case 0x09: { // block
    const std::uint64_t len = r.uleb();
    if (r.has(len))
      r.pos += len;
    break;
  }
  default:
    r.failed = true;
    break;
  }
}

void LineTable::line_unit(ByteReader& r, std::uintptr_t pc, TraceFrame& frame) const {
  std::size_t offset_size = 4;
  std::uint64_t length = r.fixed(4);
  if (length == 0xFFFFFFFFU) {
    offset_size = 8;
    length = r.fixed(8);
  }
  if (r.failed || length > r.size - r.pos) {
    r.failed = true;
    return;
  }
  const std::size_t unit_end = r.pos + length;

  const auto version = static_cast<unsigned>(r.fixed(2));
  std::size_t address_size = 8;
  if (version >= 5) {
    address_size = r.fixed(1);
    r.fixed(1); // segment selector size
  }

  const std::uint64_t header_length = r.fixed(offset_size);
  const std::size_t program = r.pos + header_length;
  const auto min_length = static_cast<unsigned>(r.fixed(1));
  if (version >= 4)
    r.fixed(1); // maximum operations per instruction
  r.fixed(1);   // default is_stmt
  const auto line_base = static_cast<std::int8_t>(r.fixed(1));
  const auto line_range = static_cast<unsigned>(r.fixed(1));
  const auto opcode_base = static_cast<unsigned>(r.fixed(1));
  std::vector<unsigned> lengths;
  for (unsigned i = 1; i < opcode_base; ++i)
    lengths.push_back(static_cast<unsigned>(r.fixed(1)));

  std::vector<std::string_view> files;
  if (version >= 5) {
    // Directories first, then files; only the files' names are kept.
    for (int table = 0; table < 2 && !r.failed; ++table) {
      std::vector<std::pair<std::uint64_t, std::uint64_t>> formats;
      const auto format_count = static_cast<unsigned>(r.fixed(1));
      for (unsigned i = 0; i < format_count; ++i) {
        const std::uint64_t kind = r.uleb();
        formats.emplace_back(kind, r.uleb());
      }
      const std::uint64_t count = r.uleb();
      for (std::uint64_t i = 0; i < count && !r.failed; ++i) {
        std::string_view name;
        for (const auto& [kind, form] : formats) {
          std::string_view text;
          std::uint64_t number = 0;
          field(r, form, offset_size, text, number);
          if (kind == 1) // DW_LNCT_path
            name = text;
        }
        if (table == 1)
          files.push_back(name);
      }
    }
  } else {
    while (!r.failed && !r.cstr().empty()) {}
    files.emplace_back(); // DWARF 4 counts files from 1.
    while (!r.failed) {
      const std::string_view name = r.cstr();
      if (name.empty())
        break;
      r.uleb();
      r.uleb();
      r.uleb();
      files.push_back(name);
    }
  }
  if (r.failed || line_range == 0 || program > unit_end) {
    r.pos = unit_end;
    return;
  }
  r.pos = program;
  ByteReader body = r;
  body.size = unit_end;
  run_program(body, pc, address_size, min_length, line_base, line_range, opcode_base, lengths,
              files, frame);
  r.pos = unit_end;
}

void LineTable::run_program(ByteReader& r, std::uintptr_t pc, std::size_t address_size,
                            unsigned min_length, std::int8_t line_base, unsigned line_range,
                            unsigned opcode_base, const std::vector<unsigned>& lengths,
                            const std::vector<std::string_view>& files, TraceFrame& frame) const {
  std::uint64_t address = 0;
  std::uint64_t file = 1;
  std::int64_t line = 1;
  // The row before the current one: `pc` lies in it when the current one starts past `pc`.
  bool have_prev = false;
  std::uint64_t prev_address = 0;
  std::uint64_t prev_file = 0;
  std::int64_t prev_line = 0;
  const auto row = [&](bool end) {
    const std::uint64_t at = image_.loaded(address);
    if (have_prev && prev_address <= pc && pc < at && prev_line > 0) {
      frame.line = static_cast<unsigned>(prev_line);
      frame.file = prev_file < files.size() ? std::string(files[prev_file]) : "";
      return true;
    }
    have_prev = !end;
    prev_address = at;
    prev_file = file;
    prev_line = line;
    return false;
  };
  while (r.pos < r.size && !r.failed) {
    const auto op = static_cast<unsigned>(r.fixed(1));
    if (op >= opcode_base) {
      const unsigned adjusted = op - opcode_base;
      address += std::uint64_t{adjusted / line_range} * min_length;
      line += line_base + static_cast<int>(adjusted % line_range);
      if (row(false))
        return;
      continue;
    }
    switch (op) {
    case 0: {
      const std::uint64_t len = r.uleb();
      const std::size_t next = r.pos + len;
      const auto sub = static_cast<unsigned>(r.fixed(1));
      if (sub == 1) { // end of sequence
        if (row(true))
          return;
        address = 0;
        file = 1;
        line = 1;
      } else if (sub == 2) { // set address
        address = relocated(r, address_size);
      }
      r.pos = next;
      break;
    }
    case 1: // copy
      if (row(false))
        return;
      break;
    case 2:
      address += r.uleb() * min_length;
      break;
    case 3:
      line += r.sleb();
      break;
    case 4:
      file = r.uleb();
      break;
    case 9:
      address += r.fixed(2);
      break;
    case 8:
      address += std::uint64_t{(255 - opcode_base) / line_range} * min_length;
      break;
    default:
      for (unsigned i = 0; op - 1 < lengths.size() && i < lengths[op - 1]; ++i)
        r.uleb();
      break;
    }
  }
}

} // namespace slang::rt

#endif // __linux__
