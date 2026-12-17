/// @file
/// @brief Implementation of the helpers that run programs in the JIT.

#include "jit_support.hpp"

#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>

#include <utility>

#include "core_module.hpp"
#include "slang/codegen/ir_emitter.hpp"
#include "slang/codegen/jit_engine.hpp"
#include "slang/codegen/llvm_context.hpp"
#include "slang/diag/diagnostic.hpp"
#include "slang/parser/parser.hpp"
#include "slang/source/source_buffer.hpp"

using namespace slang::codegen;
using namespace slang::diag;
using namespace slang::parser;
using namespace slang::source;

std::expected<std::int64_t, std::string>
jit_run_i64(std::string src, OptLevel opt)
{
    SourceBuffer buf("e2e.sl", std::move(src));
    DiagnosticEngine diag;
    Parser p(buf, diag);
    auto parsed = p.parse_program();
    if (diag.has_errors())
        return std::unexpected(std::string("parse error"));

    auto hir_mod = analyze_with_core("e2e", parsed.program, diag);
    if (diag.has_errors())
        return std::unexpected(std::string("sema error"));

    LlvmBackendContext backend;
    auto llvm_mod = emit_llvm_ir(backend, hir_mod);
    if (!llvm_mod)
        return std::unexpected(llvm_mod.error());
    if (auto pr = run_optimization_pipeline(**llvm_mod, opt); !pr)
        return std::unexpected(pr.error());

    auto jit = JitEngine::create();
    if (!jit)
        return std::unexpected(jit.error());
    if (auto ar = (*jit)->add_module(std::move(*llvm_mod), backend.take_context());
        !ar) {
        return std::unexpected(ar.error());
    }
    return (*jit)->run_i64("main");
}

std::expected<std::string, std::string> jit_run_str(std::string src)
{
    // A function that only passes `main` on has no hidden parameters.
    src += "\nfun show_main(out: *mut String) { out.push_str(main() as str); }\n";
    SourceBuffer buf("e2e_str.sl", std::move(src));
    DiagnosticEngine diag;
    Parser p(buf, diag);
    auto parsed = p.parse_program();
    if (diag.has_errors())
        return std::unexpected(std::string("parse error"));

    auto hir_mod = analyze_with_core("e2e_str", parsed.program, diag);
    if (diag.has_errors())
        return std::unexpected(std::string("sema error"));

    LlvmBackendContext backend;
    auto llvm_mod = emit_llvm_ir(backend, hir_mod);
    if (!llvm_mod)
        return std::unexpected(llvm_mod.error());
    if (auto pr = run_optimization_pipeline(**llvm_mod, OptLevel::O1); !pr)
        return std::unexpected(pr.error());

    auto jit = JitEngine::create();
    if (!jit)
        return std::unexpected(jit.error());
    if (auto ar = (*jit)->add_module(std::move(*llvm_mod), backend.take_context());
        !ar) {
        return std::unexpected(ar.error());
    }
    return (*jit)->run_str("_.show_main");
}
