/// @file
/// @brief The calls that led to a trap: frames from the unwind tables, names
///        from ELF symbol tables, lines from DWARF line tables.

#include "rt_trace.hpp"

#include <unwind.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#if defined(__linux__)
#include <elf.h>
#include <fcntl.h>
#include <link.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

/// @cond
// What a debugger reads to find code made while a program runs. `slangc run`
// registers its code there; in an executable nothing defines it.
extern "C" {
struct jit_code_entry {
    jit_code_entry* next_entry;
    jit_code_entry* prev_entry;
    const char* symfile_addr;
    std::uint64_t symfile_size;
};
struct jit_descriptor {
    std::uint32_t version;
    std::uint32_t action_flag;
    jit_code_entry* relevant_entry;
    jit_code_entry* first_entry;
};
extern jit_descriptor __jit_debug_descriptor __attribute__((weak));
}
/// @endcond

namespace slang::rt {

namespace {

/// @brief What set_running_coroutine() was told last.
thread_local const void* t_coroutine = nullptr;
thread_local std::string (*t_describe_coroutine)(const void*) = nullptr;

/// @brief Reads a value of type @p T at @p p, whatever its alignment.
/// @tparam T Trivially copyable type.
/// @param p Start of the bytes.
/// @return The value.
template <typename T>
T load(const unsigned char* p)
{
    T value;
    std::memcpy(&value, p, sizeof(T));
    return value;
}

/// @brief Bounds-checked reader of a section's bytes.
struct Reader {
    const unsigned char* begin = nullptr; ///< Start of the section.
    std::size_t size = 0;                 ///< Its length.
    std::size_t pos = 0;                  ///< Next byte to read.
    bool failed = false;                  ///< Set once a read went past the end.

    /// @brief Tells whether @p n more bytes can be read.
    /// @param n Byte count.
    /// @return `true` when they lie inside the section.
    bool has(std::size_t n)
    {
        if (failed || n > size - pos) {
            failed = true;
            return false;
        }
        return true;
    }

    /// @brief Reads an unsigned value of @p n bytes, little-endian.
    /// @param n 1, 2, 4, or 8.
    /// @return The value, 0 after a failure.
    std::uint64_t fixed(std::size_t n)
    {
        if (!has(n))
            return 0;
        std::uint64_t value = 0;
        for (std::size_t i = 0; i < n; ++i)
            value |= static_cast<std::uint64_t>(begin[pos + i]) << (8 * i);
        pos += n;
        return value;
    }

    /// @brief Reads an unsigned LEB128 number.
    /// @return The value.
    std::uint64_t uleb()
    {
        std::uint64_t value = 0;
        unsigned shift = 0;
        while (has(1)) {
            const unsigned char byte = begin[pos++];
            if (shift < 64)
                value |= static_cast<std::uint64_t>(byte & 0x7FU) << shift;
            shift += 7;
            if ((byte & 0x80U) == 0)
                break;
        }
        return value;
    }

    /// @brief Reads a signed LEB128 number.
    /// @return The value.
    std::int64_t sleb()
    {
        std::int64_t value = 0;
        unsigned shift = 0;
        unsigned char byte = 0;
        while (has(1)) {
            byte = begin[pos++];
            if (shift < 64)
                value |= static_cast<std::int64_t>(byte & 0x7FU) << shift;
            shift += 7;
            if ((byte & 0x80U) == 0)
                break;
        }
        if (shift < 64 && (byte & 0x40U) != 0)
            value |= -(static_cast<std::int64_t>(1) << shift);
        return value;
    }

    /// @brief Reads a string that ends with a zero byte.
    /// @return The string, without the zero.
    std::string_view cstr()
    {
        const auto* start = reinterpret_cast<const char*>(begin + pos);
        const void* end = std::memchr(start, 0, size - pos);
        if (failed || end == nullptr) {
            failed = true;
            return {};
        }
        const std::size_t len = static_cast<std::size_t>(static_cast<const char*>(end) - start);
        pos += len + 1;
        return {start, len};
    }
};

#if defined(__linux__)

/// @brief One ELF file in memory: the executable, or an object of `slangc run`.
class Image {
public:
    /// @brief Takes an image that someone else keeps in memory.
    /// @param data Its bytes.
    /// @param size Their count.
    /// @param bias Added to every address of an executable that is loaded
    ///        elsewhere than where it was linked for.
    Image(const unsigned char* data, std::size_t size, std::uintptr_t bias);

    /// @brief Finds the function that holds @p pc.
    /// @param pc An address inside the function.
    /// @return Its symbol name, or nothing.
    [[nodiscard]] std::optional<std::string> function_at(std::uintptr_t pc) const;

    /// @brief Finds the source line of @p pc in the DWARF line table.
    /// @param pc An address of an instruction.
    /// @param frame Gets the file and line when found.
    void line_at(std::uintptr_t pc, TraceFrame& frame) const;

private:
    /// @brief Tells whether a section's bytes lie inside the image.
    /// @param s The section.
    /// @return `true` when they do.
    [[nodiscard]] bool inside(const Elf64_Shdr& s) const;

    /// @brief Finds a section by name.
    /// @param name Such as `.debug_line`.
    /// @return Its index, or nothing.
    [[nodiscard]] std::optional<std::size_t> section(std::string_view name) const;

    /// @brief The address of a symbol where the program runs.
    /// @param sym The symbol.
    /// @return In an object, its section's address plus its value; in an
    ///         executable, its value moved by the bias.
    [[nodiscard]] std::uintptr_t symbol_address(const Elf64_Sym& sym) const;

    /// @brief Collects the relocations of section @p target, for an object
    ///        whose debug sections still need them.
    /// @param target Index of the section.
    /// @return Offset in the section mapped to the value that goes there.
    [[nodiscard]] std::map<std::uint64_t, std::uint64_t> relocations_for(std::size_t target) const;

    /// @brief Reads @p n bytes at the reader's position, or the value that a
    ///        relocation puts there.
    /// @param r Reader of `.debug_line`.
    /// @param n Width of the value.
    /// @return The value.
    std::uint64_t relocated(Reader& r, std::size_t n) const;

    /// @brief Reads a string of `.debug_line_str` or `.debug_str`.
    /// @param name Section name.
    /// @param offset Offset of the string.
    /// @return The string, or empty.
    [[nodiscard]] std::string_view string_in(std::string_view name, std::uint64_t offset) const;

    /// @brief Reads one entry field of a DWARF 5 directory or file table.
    /// @param r Reader.
    /// @param form `DW_FORM_*` of the field.
    /// @param offset_size 4 or 8 bytes.
    /// @param text Gets the string of a string form.
    /// @param number Gets the value of a number form.
    void field(Reader& r, std::uint64_t form, std::size_t offset_size, std::string_view& text,
               std::uint64_t& number) const;

    /// @brief Runs one unit of the line table, looking for @p pc.
    /// @param r Reader at the start of the unit; left at its end.
    /// @param pc The address looked for.
    /// @param frame Gets the file and line when found.
    void line_unit(Reader& r, std::uintptr_t pc, TraceFrame& frame) const;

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
    void run_program(Reader& r, std::uintptr_t pc, std::size_t address_size, unsigned min_length,
                     std::int8_t line_base, unsigned line_range, unsigned opcode_base,
                     const std::vector<unsigned>& lengths,
                     const std::vector<std::string_view>& files, TraceFrame& frame) const;

    const unsigned char* data_;
    std::size_t size_;
    std::uintptr_t bias_;
    bool relocatable_ = false;
    std::vector<Elf64_Shdr> sections_;
    Elf64_Shdr names_{};
    mutable std::map<std::uint64_t, std::uint64_t> relocs_; ///< Of the table being read.
};

Image::Image(const unsigned char* data, std::size_t size, std::uintptr_t bias)
    : data_(data), size_(size), bias_(bias)
{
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

std::optional<std::string> Image::function_at(std::uintptr_t pc) const
{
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
                const auto* name = reinterpret_cast<const char*>(
                    data_ + strtab.sh_offset + sym.st_name);
                return std::string(name, strnlen(name, strtab.sh_size - sym.st_name));
            }
        }
    }
    return std::nullopt;
}

void Image::line_at(std::uintptr_t pc, TraceFrame& frame) const
{
    const auto line = section(".debug_line");
    if (!line)
        return;
    relocs_ = relocations_for(*line);
    Reader r;
    r.begin = data_ + sections_[*line].sh_offset;
    r.size = sections_[*line].sh_size;
    while (r.pos < r.size && !r.failed && frame.line == 0)
        line_unit(r, pc, frame);
}

bool Image::inside(const Elf64_Shdr& s) const
{
    return s.sh_type != SHT_NOBITS && s.sh_offset <= size_ && s.sh_size <= size_ - s.sh_offset;
}

std::optional<std::size_t> Image::section(std::string_view name) const
{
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

std::uintptr_t Image::symbol_address(const Elf64_Sym& sym) const
{
    if (!relocatable_)
        return bias_ + sym.st_value;
    const std::uint64_t base = sym.st_shndx < sections_.size() && sym.st_shndx != SHN_UNDEF
                                   ? sections_[sym.st_shndx].sh_addr
                                   : 0;
    return static_cast<std::uintptr_t>(base + sym.st_value);
}

std::map<std::uint64_t, std::uint64_t> Image::relocations_for(std::size_t target) const
{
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
            const auto sym =
                load<Elf64_Sym>(data_ + symtab.sh_offset + index * sizeof(Elf64_Sym));
            out[r.r_offset] = symbol_address(sym) + static_cast<std::uint64_t>(r.r_addend);
        }
    }
    return out;
}

std::uint64_t Image::relocated(Reader& r, std::size_t n) const
{
    const auto found = relocs_.find(r.pos);
    const std::uint64_t raw = r.fixed(n);
    return found != relocs_.end() ? found->second : raw;
}

std::string_view Image::string_in(std::string_view name, std::uint64_t offset) const
{
    const auto s = section(name);
    if (!s || offset >= sections_[*s].sh_size)
        return {};
    const auto* text = reinterpret_cast<const char*>(data_ + sections_[*s].sh_offset + offset);
    return {text, strnlen(text, sections_[*s].sh_size - offset)};
}

void Image::field(Reader& r, std::uint64_t form, std::size_t offset_size, std::string_view& text,
           std::uint64_t& number) const
{
    switch (form) {
    case 0x08: text = r.cstr(); break;                                            // string
    case 0x1f: text = string_in(".debug_line_str", relocated(r, offset_size)); break; // line_strp
    case 0x0e: text = string_in(".debug_str", relocated(r, offset_size)); break;      // strp
    case 0x0b: number = r.fixed(1); break;                                        // data1
    case 0x05: number = r.fixed(2); break;                                        // data2
    case 0x06: number = r.fixed(4); break;                                        // data4
    case 0x07: number = r.fixed(8); break;                                        // data8
    case 0x0f: number = r.uleb(); break;                                          // udata
    case 0x1e: r.has(16) ? void(r.pos += 16) : void(); break;                     // data16
    case 0x09: {                                                                  // block
        const std::uint64_t len = r.uleb();
        if (r.has(len))
            r.pos += len;
        break;
    }
    default: r.failed = true; break;
    }
}

void Image::line_unit(Reader& r, std::uintptr_t pc, TraceFrame& frame) const
{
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
    const unsigned min_length = static_cast<unsigned>(r.fixed(1));
    if (version >= 4)
        r.fixed(1); // maximum operations per instruction
    r.fixed(1);     // default is_stmt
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
        while (!r.failed && !r.cstr().empty()) {
        }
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
    Reader body = r;
    body.size = unit_end;
    run_program(body, pc, address_size, min_length, line_base, line_range, opcode_base,
                lengths, files, frame);
    r.pos = unit_end;
}

void Image::run_program(Reader& r, std::uintptr_t pc, std::size_t address_size, unsigned min_length,
                 std::int8_t line_base, unsigned line_range, unsigned opcode_base,
                 const std::vector<unsigned>& lengths,
                 const std::vector<std::string_view>& files, TraceFrame& frame) const
{
    std::uint64_t address = 0;
    std::uint64_t file = 1;
    std::int64_t line = 1;
    // The row before the current one: `pc` lies in it when the current
    // one starts past `pc`.
    bool have_prev = false;
    std::uint64_t prev_address = 0;
    std::uint64_t prev_file = 0;
    std::int64_t prev_line = 0;
    const auto row = [&](bool end) {
        const std::uint64_t at = relocatable_ ? address : address + bias_;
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
            address += (adjusted / line_range) * min_length;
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
        case 2: address += r.uleb() * min_length; break;
        case 3: line += r.sleb(); break;
        case 4: file = r.uleb(); break;
        case 9: address += r.fixed(2); break;
        case 8: address += ((255 - opcode_base) / line_range) * min_length; break;
        default:
            for (unsigned i = 0; op - 1 < lengths.size() && i < lengths[op - 1]; ++i)
                r.uleb();
            break;
        }
    }
}

/// @brief The executable, mapped from `/proc/self/exe`, and its load bias.
struct Executable {
    const unsigned char* data = nullptr; ///< Its bytes, or null.
    std::size_t size = 0;                ///< Their count.
    std::uintptr_t bias = 0;             ///< Where it was loaded, less where it was linked for.
};

/// @brief Maps the executable into memory to read its tables.
/// @return The mapping, empty when it cannot be read.
Executable map_executable()
{
    Executable exe;
    const int fd = ::open("/proc/self/exe", O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return exe;
    struct stat st{};
    if (::fstat(fd, &st) == 0 && st.st_size > 0) {
        void* p = ::mmap(nullptr, static_cast<std::size_t>(st.st_size), PROT_READ, MAP_PRIVATE,
                         fd, 0);
        if (p != MAP_FAILED) {
            exe.data = static_cast<const unsigned char*>(p);
            exe.size = static_cast<std::size_t>(st.st_size);
        }
    }
    ::close(fd);
    // The first object that the loader reports is the executable itself.
    ::dl_iterate_phdr(
        [](dl_phdr_info* info, std::size_t, void* out) {
            *static_cast<std::uintptr_t*>(out) = info->dlpi_addr;
            return 1;
        },
        &exe.bias);
    return exe;
}

#endif // __linux__

/// @brief Collects return addresses while the unwinder walks the stack.
struct Walk {
    std::span<CallPlace> calls; ///< Room for them, most recent first.
    std::size_t count = 0;      ///< How many were found.
};

/// @brief Records one frame of the walk.
/// @param ctx The unwinder's frame.
/// @param arg The Walk.
/// @return Whether to go on.
_Unwind_Reason_Code record_frame(_Unwind_Context* ctx, void* arg)
{
    auto& walk = *static_cast<Walk*>(arg);
    int before = 0;
    std::uintptr_t pc = _Unwind_GetIPInfo(ctx, &before);
    if (pc == 0)
        return _URC_END_OF_STACK;
    // A return address is the instruction after the call; one byte back lies
    // inside the call, in the right function and on the right line.
    if (before == 0)
        --pc;
    walk.calls[walk.count++].code = pc;
    return walk.count < walk.calls.size() ? _URC_NO_REASON : _URC_END_OF_STACK;
}

/// @brief Decodes the `_xx` escapes of a type argument.
/// @param text Escaped text.
/// @return The source spelling.
std::string unescape(std::string_view text)
{
    std::string out;
    const auto hex = [](char c) -> int {
        if (c >= '0' && c <= '9')
            return c - '0';
        if (c >= 'a' && c <= 'f')
            return c - 'a' + 10;
        return -1;
    };
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '_' && i + 2 < text.size() && hex(text[i + 1]) >= 0 &&
            hex(text[i + 2]) >= 0) {
            out.push_back(static_cast<char>(hex(text[i + 1]) * 16 + hex(text[i + 2])));
            i += 2;
        } else {
            out.push_back(text[i]);
        }
    }
    return out;
}

/// @brief Tells whether a symbol belongs to the runtime or the C library,
///        whose frames are not part of the program's calls.
/// @param name Symbol name.
/// @return `true` for them.
bool is_runtime(std::string_view name)
{
    return name.starts_with("slang_rt_") || name.starts_with("_Z") ||
           name.starts_with("_Unwind") || name.starts_with("__libc") || name == "abort";
}

} // namespace

std::string source_name(std::string_view symbol)
{
    // Strip LLVM coroutine split/helper suffixes (`$coro.resume`, `$coro`, `.loop_helper`).
    for (const std::string_view suffix :
         {".resume", ".destroy", ".cleanup", ".loop_helper"}) {
        if (symbol.ends_with(suffix))
            symbol.remove_suffix(suffix.size());
    }
    if (const std::size_t coro_pos = symbol.find("$coro");
        coro_pos != std::string_view::npos) {
        symbol = symbol.substr(0, coro_pos);
    }
    if (symbol.starts_with("_."))
        symbol.remove_prefix(2);
    if (symbol == "__slang_main") // The program's `main`, beside the C entry.
        return "main";
    std::string out;
    std::size_t start = 0;
    while (start <= symbol.size()) {
        std::size_t dot = symbol.find('.', start);
        if (dot == std::string_view::npos)
            dot = symbol.size();
        const std::string_view part = symbol.substr(start, dot - start);
        if (!out.empty() || start > 0)
            out.push_back('.');
        // Type arguments follow the first `__` that is not at the start.
        const std::size_t args = part.find("__", 1);
        if (args == std::string_view::npos || part.starts_with("__")) {
            out += part;
        } else {
            out += part.substr(0, args);
            out += "![";
            std::size_t a = args + 2;
            bool first = true;
            while (a <= part.size()) {
                std::size_t next = part.find("__", a);
                if (next == std::string_view::npos)
                    next = part.size();
                if (!first)
                    out += ", ";
                out += unescape(part.substr(a, next - a));
                first = false;
                a = next + 2;
            }
            out += "]";
        }
        start = dot + 1;
    }
    return out;
}

std::string format_frame(const TraceFrame& frame)
{
    char address[32];
    std::snprintf(address, sizeof address, "0x%llx",
                  static_cast<unsigned long long>(frame.address));
    if (frame.name.empty())
        return std::string("  at ") + address + " (no name)\n";
    std::string out = "  at " + source_name(frame.name);
    if (frame.line != 0) {
        out += " (" + frame.file + ":" + std::to_string(frame.line) + ")";
    }
    return out + "\n";
}

void set_running_coroutine(const void* coroutine, std::string (*describe)(const void*))
{
    t_coroutine = coroutine;
    t_describe_coroutine = describe;
}

const void* running_coroutine() noexcept { return t_coroutine; }

#if defined(__linux__)
namespace {

/// @brief The symbols and lines of the program, read for one report.
class Symbols {
public:
    Symbols()
    {
        // Inside `slangc run`, the executable is the compiler, whose own frames
        // are not the program's; the program's code is registered as for a
        // debugger, unless `--trace=none` left it out.
        const bool in_compiler = &__jit_debug_descriptor != nullptr;
        if (!in_compiler)
            executable_ = map_executable();
        if (executable_.data != nullptr)
            images_.emplace_back(executable_.data, executable_.size, executable_.bias);
        if (!in_compiler)
            return;
        for (const jit_code_entry* e = __jit_debug_descriptor.first_entry; e != nullptr;
             e = e->next_entry)
            images_.emplace_back(reinterpret_cast<const unsigned char*>(e->symfile_addr),
                                 static_cast<std::size_t>(e->symfile_size), 0);
    }
    ~Symbols()
    {
        if (executable_.data != nullptr)
            ::munmap(const_cast<unsigned char*>(executable_.data), executable_.size);
    }
    Symbols(const Symbols&) = delete;
    Symbols& operator=(const Symbols&) = delete;

    /// @brief Looks up an address.
    /// @param call The call.
    /// @return What is known about it.
    [[nodiscard]] TraceFrame describe(const CallPlace& call) const
    {
        const std::uintptr_t pc = call.code;
        TraceFrame frame;
        frame.address = pc;
        for (const Image& image : images_) {
            if (auto name = image.function_at(pc)) {
                frame.name = std::move(*name);
                image.line_at(pc, frame);
                break;
            }
        }
        if (frame.name.empty() && call.function != nullptr)
            frame.name = call.function;
        if (call.line != 0 && !frame.file.empty())
            frame.line = call.line;
        return frame;
    }

private:
    Executable executable_;
    std::vector<Image> images_;
};

} // namespace
#endif

std::string format_place(const CallPlace& place)
{
#if defined(__linux__)
    return format_frame(Symbols().describe(place));
#else
    TraceFrame frame;
    frame.address = place.code;
    if (place.function != nullptr)
        frame.name = place.function;
    return format_frame(frame);
#endif
}

std::size_t capture_calls(std::span<CallPlace> room) noexcept
{
#if defined(__linux__)
    if (room.empty())
        return 0;
    Walk walk{.calls = room};
    _Unwind_Backtrace(record_frame, &walk);
    return walk.count;
#else
    (void)room;
    return 0;
#endif
}

std::string format_calls(std::span<const CallPlace> calls)
{
    std::string text;
#if defined(__linux__)
    const Symbols symbols;
    bool started = false;
    bool after_main = false;
    std::string unnamed;
    for (const CallPlace& call : calls) {
        TraceFrame frame = symbols.describe(call);
        if (!started) {
            // The trap's own frames, in the runtime, come first.
            if (frame.name.empty() || is_runtime(frame.name))
                continue;
            started = true;
        }
        // The program's entry, or a coroutine's, ends its calls. In an
        // executable the C entry `main` calls the program's, `__slang_main`.
        if (frame.name == "__slang_run" || is_runtime(frame.name) ||
            (frame.name == "main" && after_main))
            break;
        after_main = frame.name == "__slang_main";
        // What the compiler makes around a coroutine or a test, other than
        // the program's `main`, is not part of what the program wrote.
        if (frame.name.starts_with("__") && !after_main)
            continue;
        // Frames without a name, such as C code that the program called,
        // are shown only between frames of the program, not past its end.
        if (frame.name.empty()) {
            unnamed += format_frame(frame);
            continue;
        }
        text += unnamed;
        unnamed.clear();
        text += format_frame(frame);
    }
#else
    (void)calls;
#endif
    return text;
}

void print_trace(std::FILE* out)
{
    std::array<CallPlace, 128> calls;
    std::string text = format_calls(std::span(calls).first(capture_calls(calls)));
    if (text.empty())
        return;
    if (t_coroutine != nullptr)
        text += t_describe_coroutine(t_coroutine);
    std::fputs(text.c_str(), out);
}

} // namespace slang::rt
