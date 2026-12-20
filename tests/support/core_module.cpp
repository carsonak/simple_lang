/// @file
/// @brief Implementation of the analysis with `std.core`.

#include "core_module.hpp"

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include "slang/parser/parser.hpp"
#include "slang/sema/sema.hpp"
#include "slang/source/source_buffer.hpp"
#include "slang/ast/declarations.hpp"
#include "slang/hir/module.hpp"

using namespace slang;

namespace {

/// @brief One parsed file of `std.core`.
struct CoreFile {
    explicit CoreFile(const std::filesystem::path& path)
        : buffer(path.string(), read(path), 1),
          tree(parser::Parser(buffer, diag).parse_program())
    {
    }

    static std::string read(const std::filesystem::path& path)
    {
        std::ifstream file(path, std::ios::binary);
        return {std::istreambuf_iterator<char>(file), {}};
    }

    source::SourceBuffer buffer;
    diag::DiagnosticEngine diag;
    parser::ParseResult tree;
};

/// @brief The parsed files of `std.core`, without its tests, in name order.
struct Core {
    Core()
    {
        std::vector<std::filesystem::path> paths;
        for (const auto& entry :
             std::filesystem::directory_iterator(SLANG_SOURCE_STD_DIR "/core")) {
            const auto name = entry.path().filename().string();
            if (name.ends_with(".sl") && !name.ends_with("_test.sl"))
                paths.push_back(entry.path());
        }
        std::ranges::sort(paths);
        for (const auto& path : paths) {
            files.push_back(std::make_unique<CoreFile>(path));
            programs.push_back(&files.back()->tree.program);
        }
    }

    std::vector<std::unique_ptr<CoreFile>> files;
    std::vector<const ast::Program*> programs;
};

} // namespace

hir::HirModule analyze_with_core(std::string_view name,
                                 const ast::Program& program,
                                 diag::DiagnosticEngine& diag)
{
    static const Core core;
    const std::array programs{&program};
    const std::array imports{sema::ImportedModule{
        .canonical_name = "std.core", .programs = core.programs, .test_names = {}}};
    return sema::SemanticAnalyzer(diag).analyze_with_imports(name, programs,
                                                             imports);
}
