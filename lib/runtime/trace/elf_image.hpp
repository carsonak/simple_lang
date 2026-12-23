/// @file
/// @brief The sections and symbols of an ELF file in memory.
#ifndef SLANG_RUNTIME_TRACE_ELF_IMAGE_HPP
#define SLANG_RUNTIME_TRACE_ELF_IMAGE_HPP

#if defined(__linux__)

#include "byte_reader.hpp"

#include <cstddef>
#include <cstdint>
#include <elf.h>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slang::rt {

/// @brief One ELF file in memory: the executable, or an object of `slangc run`.
class ElfImage {
public:
  /// @brief Takes an image that someone else keeps in memory.
  /// @param data Its bytes. They must outlive the image.
  /// @param size Their count.
  /// @param bias Added to every address of an executable that is loaded elsewhere than where it was
  ///        linked for.
  ElfImage(const unsigned char* data, std::size_t size, std::uintptr_t bias);

  /// @brief Finds the function that holds @p pc.
  /// @param pc An address inside the function.
  /// @return Its symbol name, or nothing.
  [[nodiscard]] std::optional<std::string> function_at(std::uintptr_t pc) const;

  /// @brief Finds a section by name.
  /// @param name Such as `.debug_line`.
  /// @return Its index, or nothing.
  [[nodiscard]] std::optional<std::size_t> section(std::string_view name) const;

  /// @brief Gives a section to read.
  /// @param index As section() gives it.
  /// @return A reader at its start.
  [[nodiscard]] ByteReader read_section(std::size_t index) const;

  /// @brief Reads a string of a string section, such as `.debug_line_str`.
  /// @param name Section name.
  /// @param offset Offset of the string.
  /// @return The string, or empty.
  [[nodiscard]] std::string_view string_in(std::string_view name, std::uint64_t offset) const;

  /// @brief Collects the relocations of section @p target, for an object whose debug sections still
  ///        need them.
  /// @param target Index of the section.
  /// @return Offset in the section mapped to the value that goes there.
  [[nodiscard]] std::map<std::uint64_t, std::uint64_t> relocations_for(std::size_t target) const;

  /// @brief Where an address of the debug sections is while the program runs.
  /// @param address As the section has it, after relocations_for().
  /// @return In an object the same; in an executable moved by the bias.
  [[nodiscard]] std::uint64_t loaded(std::uint64_t address) const {
    return relocatable_ ? address : address + bias_;
  }

private:
  /// @brief Tells whether a section's bytes lie inside the image.
  /// @param s The section.
  /// @return `true` when they do.
  [[nodiscard]] bool inside(const Elf64_Shdr& s) const;

  /// @brief The address of a symbol where the program runs.
  /// @param sym The symbol.
  /// @return In an object, its section's address plus its value; in an executable, its value moved
  ///         by the bias.
  [[nodiscard]] std::uintptr_t symbol_address(const Elf64_Sym& sym) const;

  const unsigned char* data_;
  std::size_t size_;
  std::uintptr_t bias_;
  bool relocatable_ = false;
  std::vector<Elf64_Shdr> sections_;
  Elf64_Shdr names_{};
};

} // namespace slang::rt

#endif // __linux__

#endif // SLANG_RUNTIME_TRACE_ELF_IMAGE_HPP
