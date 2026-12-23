/// @file
/// @brief Finds source lines in the DWARF line table that `--trace=lines` adds.
#ifndef SLANG_RUNTIME_TRACE_LINE_TABLE_HPP
#define SLANG_RUNTIME_TRACE_LINE_TABLE_HPP

#if defined(__linux__)

#include "../rt_trace.hpp"
#include "byte_reader.hpp"
#include "elf_image.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <string_view>
#include <vector>

namespace slang::rt {

/// @brief The line table of one ELF file, versions 4 and 5 of DWARF.
class LineTable {
public:
  /// @brief Takes the image whose table to read.
  /// @param image Must outlive the table.
  explicit LineTable(const ElfImage& image) : image_(image) {}

  /// @brief Finds the source line of @p pc.
  /// @param pc An address of an instruction.
  /// @param frame Gets the file and line when found.
  void find(std::uintptr_t pc, TraceFrame& frame);

private:
  /// @brief Reads @p n bytes at the reader's position, or the value that a relocation puts there.
  /// @param r Reader of `.debug_line`.
  /// @param n Width of the value.
  /// @return The value.
  std::uint64_t relocated(ByteReader& r, std::size_t n) const;

  /// @brief Reads one entry field of a DWARF 5 directory or file table.
  /// @param r Reader.
  /// @param form `DW_FORM_*` of the field.
  /// @param offset_size 4 or 8 bytes.
  /// @param text Gets the string of a string form.
  /// @param number Gets the value of a number form.
  void field(ByteReader& r, std::uint64_t form, std::size_t offset_size, std::string_view& text,
             std::uint64_t& number) const;

  /// @brief Runs one unit of the line table, looking for @p pc.
  /// @param r Reader at the start of the unit; left at its end.
  /// @param pc The address looked for.
  /// @param frame Gets the file and line when found.
  void line_unit(ByteReader& r, std::uintptr_t pc, TraceFrame& frame) const;

  /// @brief Runs the line program of one unit.
  /// @param r Reader of the program, ending with the unit.
  /// @param pc The address looked for.
  /// @param address_size Width of an address.
  /// @param min_length Minimum instruction length.
  /// @param line_base Smallest line step of a special opcode.
  /// @param line_range Number of line steps of special opcodes.
  /// @param opcode_base First special opcode.
  /// @param lengths Operand counts of the standard opcodes.
  /// @param files Names of the unit's files.
  /// @param frame Gets the file and line when found.
  void run_program(ByteReader& r, std::uintptr_t pc, std::size_t address_size, unsigned min_length,
                   std::int8_t line_base, unsigned line_range, unsigned opcode_base,
                   const std::vector<unsigned>& lengths, const std::vector<std::string_view>& files,
                   TraceFrame& frame) const;

  const ElfImage& image_;
  std::map<std::uint64_t, std::uint64_t> relocations_; ///< Of `.debug_line`.
};

} // namespace slang::rt

#endif // __linux__

#endif // SLANG_RUNTIME_TRACE_LINE_TABLE_HPP
