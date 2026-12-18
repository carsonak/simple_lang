/// @file
/// @brief Implementation of the analysis with `std.core`.

#include "core_module.hpp"

#include <array>
#include <fstream>
#include <iterator>
#include <string>

#include "slang/parser/parser.hpp"
#include "slang/sema/sema.hpp"
#include "slang/source/source_buffer.hpp"

using namespace slang;

namespace {

/// @brief The parsed source of `std.core`.
struct Core {
    Core()
        : buffer(kPath, read(), 1),
          tree(parser::Parser(buffer, diag).parse_program())
    {
    }

    static std::string read()
    {
        std::ifstream file(kPath, std::ios::binary);
        return {std::istreambuf_iterator<char>(file), {}};
    }

    static constexpr const char* kPath = SLANG_SOURCE_STD_DIR "/core/core.sl";
    source::SourceBuffer buffer;
    diag::DiagnosticEngine diag;
    parser::ParseResult tree;
};

} // namespace

hir::HirModule analyze_with_core(std::string_view name,
                                 const ast::Program& program,
                                 diag::DiagnosticEngine& diag)
{
    static const Core core;
    const std::array programs{&program};
    const std::array imports{sema::ImportedModule{
        .canonical_name = "std.core", .programs = {&core.tree.program}, .test_names = {}}};
    return sema::SemanticAnalyzer(diag).analyze_with_imports(name, programs,
                                                             imports);
}
