/// @file
/// @brief Directory-as-module discovery and acyclic import DAG resolution.

#ifndef SLANG_MODULE_MODULE_GRAPH_HPP
#define SLANG_MODULE_MODULE_GRAPH_HPP

#include <expected>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace slang::module {

/// @brief Single module node representing a directory of `.sl` files sharing one namespace.
struct ModuleNode {
    std::string name = {};                          ///< Dot-separated canonical module path (e.g. `"app.math"`).
    std::filesystem::path directory = {};           ///< Directory containing the module's `.sl` files.
    std::vector<std::filesystem::path> files = {};  ///< Sorted list of `.sl` source files in `directory`.
    std::vector<std::string> imports = {};          ///< Direct imported module names.
};

/// @brief Resolved acyclic dependency graph of modules in topological compile order.
struct ModuleGraph {
    std::map<std::string, ModuleNode> modules; ///< All discovered modules keyed by canonical name.
    std::vector<std::string> topo_order;       ///< Leaves-first topological compilation order.
};

/// @brief Lists all `.sl` source files directly inside @p dir in deterministic sorted order.
/// @param dir Module directory to scan.
/// @return Sorted file paths on success, or a filesystem error message.
[[nodiscard]] std::expected<std::vector<std::filesystem::path>, std::string>
discover_module_files(const std::filesystem::path& dir);

/// @brief Computes a leaves-first topological order for @p modules and rejects circular imports.
/// @param modules Map of canonical module name to ModuleNode (with `imports` populated).
/// @return Topological compile order on success, or an error describing the import cycle or missing module.
[[nodiscard]] std::expected<std::vector<std::string>, std::string>
resolve_module_order(const std::map<std::string, ModuleNode>& modules);

} // namespace slang::module

#endif // SLANG_MODULE_MODULE_GRAPH_HPP
