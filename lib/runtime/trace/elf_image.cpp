/// @file
/// @brief Sections, symbols, strings and relocations of an ELF file in memory.

#include "elf_image.hpp"

#if defined(__linux__)

#include <cstring>

namespace slang::rt {

ElfImage::ElfImage(const unsigned char* data, std::size_t size, std::uintptr_t bias)
    : data_(data), size_(size), bias_(bias) {
  if (size_ < sizeof(Elf64_Ehdr) || std::memcmp(data_, ELFMAG, SELFMAG) != 0 ||
      data_[EI_CLASS] != ELFCLASS64)
    return;
  const auto eh = load<Elf64_Ehdr>(data_);
  if (eh.e_shoff == 0 || eh.e_shentsize != sizeof(Elf64_Shdr) ||
      eh.e_shoff + std::uint64_t{eh.e_shnum} * sizeof(Elf64_Shdr) > size_)
    return;
  relocatable_ = eh.e_type == ET_REL;
  for (unsigned i = 0; i < eh.e_shnum; ++i)
    sections_.push_back(load<Elf64_Shdr>(data_ + eh.e_shoff + i * sizeof(Elf64_Shdr)));
  if (eh.e_shstrndx < sections_.size())
    names_ = sections_[eh.e_shstrndx];
}

std::optional<std::string> ElfImage::function_at(std::uintptr_t pc) const {
  for (std::size_t s = 0; s < sections_.size(); ++s) {
    const Elf64_Shdr& tab = sections_[s];
    if (tab.sh_type != SHT_SYMTAB || tab.sh_link >= sections_.size() ||
        tab.sh_entsize != sizeof(Elf64_Sym) || !inside(tab))
      continue;
    const Elf64_Shdr& strtab = sections_[tab.sh_link];
    if (!inside(strtab))
      continue;
    const std::size_t count = tab.sh_size / sizeof(Elf64_Sym);
    for (std::size_t i = 0; i < count; ++i) {
      const auto sym = load<Elf64_Sym>(data_ + tab.sh_offset + i * sizeof(Elf64_Sym));
      if (ELF64_ST_TYPE(sym.st_info) != STT_FUNC || sym.st_size == 0 ||
          sym.st_name >= strtab.sh_size)
        continue;
      const std::uintptr_t start = symbol_address(sym);
      if (pc >= start && pc - start < sym.st_size) {
        const auto* name = reinterpret_cast<const char*>(data_ + strtab.sh_offset + sym.st_name);
        return std::string(name, strnlen(name, strtab.sh_size - sym.st_name));
      }
    }
  }
  return std::nullopt;
}

std::optional<std::size_t> ElfImage::section(std::string_view name) const {
  if (!inside(names_))
    return std::nullopt;
  for (std::size_t i = 0; i < sections_.size(); ++i) {
    if (sections_[i].sh_name >= names_.sh_size || !inside(sections_[i]))
      continue;
    const auto* text =
        reinterpret_cast<const char*>(data_ + names_.sh_offset + sections_[i].sh_name);
    if (std::string_view(text, strnlen(text, names_.sh_size - sections_[i].sh_name)) == name)
      return i;
  }
  return std::nullopt;
}

ByteReader ElfImage::read_section(std::size_t index) const {
  ByteReader reader;
  reader.begin = data_ + sections_[index].sh_offset;
  reader.size = sections_[index].sh_size;
  return reader;
}

std::string_view ElfImage::string_in(std::string_view name, std::uint64_t offset) const {
  const auto s = section(name);
  if (!s || offset >= sections_[*s].sh_size)
    return {};
  const auto* text = reinterpret_cast<const char*>(data_ + sections_[*s].sh_offset + offset);
  return {text, strnlen(text, sections_[*s].sh_size - offset)};
}

std::map<std::uint64_t, std::uint64_t> ElfImage::relocations_for(std::size_t target) const {
  std::map<std::uint64_t, std::uint64_t> out;
  if (!relocatable_)
    return out;
  for (const Elf64_Shdr& rel : sections_) {
    if (rel.sh_type != SHT_RELA || rel.sh_info != target || !inside(rel) ||
        rel.sh_link >= sections_.size() || !inside(sections_[rel.sh_link]))
      continue;
    const Elf64_Shdr& symtab = sections_[rel.sh_link];
    const std::size_t count = rel.sh_size / sizeof(Elf64_Rela);
    for (std::size_t i = 0; i < count; ++i) {
      const auto r = load<Elf64_Rela>(data_ + rel.sh_offset + i * sizeof(Elf64_Rela));
      const std::uint64_t index = ELF64_R_SYM(r.r_info);
      if ((index + 1) * sizeof(Elf64_Sym) > symtab.sh_size)
        continue;
      const auto sym = load<Elf64_Sym>(data_ + symtab.sh_offset + index * sizeof(Elf64_Sym));
      out[r.r_offset] = symbol_address(sym) + static_cast<std::uint64_t>(r.r_addend);
    }
  }
  return out;
}

bool ElfImage::inside(const Elf64_Shdr& s) const {
  return s.sh_type != SHT_NOBITS && s.sh_offset <= size_ && s.sh_size <= size_ - s.sh_offset;
}

std::uintptr_t ElfImage::symbol_address(const Elf64_Sym& sym) const {
  if (!relocatable_)
    return bias_ + sym.st_value;
  const std::uint64_t base = sym.st_shndx < sections_.size() && sym.st_shndx != SHN_UNDEF
                                 ? sections_[sym.st_shndx].sh_addr
                                 : 0;
  return static_cast<std::uintptr_t>(base + sym.st_value);
}

} // namespace slang::rt

#endif // __linux__
