/// @file
/// @brief What the compiler tells LLVM about the functions of the runtime.

#include "runtime_attributes.hpp"

#include <llvm/IR/Attributes.h>
#include <llvm/IR/Function.h>

#include <string_view>

namespace slang::codegen {

void apply_runtime_attributes(llvm::Function& fn)
{
    const llvm::StringRef name = fn.getName();
    if (!name.starts_with("slang_rt_"))
        return;
    fn.addFnAttr(llvm::Attribute::NoUnwind);
    if (name == "slang_rt_panic" || name == "slang_rt_fmt_panic" ||
        name == "slang_rt_trap_stale_ref") {
        fn.addFnAttr(llvm::Attribute::NoReturn);
        fn.addFnAttr(llvm::Attribute::Cold);
    }
}

} // namespace slang::codegen
