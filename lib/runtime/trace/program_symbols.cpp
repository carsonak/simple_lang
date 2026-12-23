/// @file
/// @brief Where the names and lines come from: the executable, or the code of `slangc run`.

#include "program_symbols.hpp"

#if defined(__linux__)

#include "line_table.hpp"

#include <fcntl.h>
#include <link.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

// NOLINTBEGIN(readability-identifier-naming, bugprone-reserved-identifier): the debugger's names
extern "C" {
/// @brief Code made while a program runs, as GDB's JIT interface describes it.
struct jit_code_entry {
  jit_code_entry* next_entry; ///< The next one, or null.
  jit_code_entry* prev_entry; ///< The one before, or null.
  const char* symfile_addr;   ///< An object file in memory, with the debug information.
  std::uint64_t symfile_size; ///< Its size in bytes.
};

/// @brief Head of the list of all such code.
struct jit_descriptor {
  std::uint32_t version;          ///< Version of the interface, 1.
  std::uint32_t action_flag;      ///< What happened last; only for debuggers.
  jit_code_entry* relevant_entry; ///< What it happened to.
  jit_code_entry* first_entry;    ///< Start of the list.
};

/// @brief Where a debugger looks. `slangc run` registers its code here; in an executable nothing
///        defines it.
extern jit_descriptor __jit_debug_descriptor __attribute__((weak));
}

// NOLINTEND(readability-identifier-naming, bugprone-reserved-identifier)

namespace slang::rt {

ProgramSymbols::ProgramSymbols() {
  // Inside `slangc run`, the executable is the compiler, whose own frames are not the program's;
  // the program's code is registered as for a debugger, unless `--trace=none` left it out.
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

ProgramSymbols::~ProgramSymbols() {
  if (executable_.data != nullptr)
    ::munmap(const_cast<unsigned char*>(executable_.data), executable_.size);
}

TraceFrame ProgramSymbols::describe(const CallPlace& call) const {
  const std::uintptr_t pc = call.code;
  TraceFrame frame;
  frame.address = pc;
  for (const ElfImage& image : images_) {
    if (auto name = image.function_at(pc)) {
      frame.name = std::move(*name);
      LineTable(image).find(pc, frame);
      break;
    }
  }
  if (frame.name.empty() && call.function != nullptr)
    frame.name = call.function;
  if (call.line != 0 && !frame.file.empty())
    frame.line = call.line;
  return frame;
}

ProgramSymbols::Executable ProgramSymbols::map_executable() {
  Executable exe;
  const int fd = ::open("/proc/self/exe", O_RDONLY | O_CLOEXEC);
  if (fd < 0)
    return exe;
  struct stat st{};
  if (::fstat(fd, &st) == 0 && st.st_size > 0) {
    void* p = ::mmap(nullptr, static_cast<std::size_t>(st.st_size), PROT_READ, MAP_PRIVATE, fd, 0);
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

} // namespace slang::rt

#endif // __linux__
