/// @file
/// @brief Implementation of directory-as-module discovery and acyclic DAG sort.

#include "slang/module/module_graph.hpp"

#include <algorithm>
#include <format>
#include <map>
#include <system_error>

namespace slang::module {

namespace {

/// @brief 3-color DFS state for topological sorting and cycle reporting.
enum class VisitState : std::uint8_t { Unvisited, Visiting, Visited };

/// @brief Recursive DFS helper detecting circular module imports.
/// @param name Current module name.
/// @param modules Complete module table.
/// @param state Per-module visit color table.
/// @param stack Active DFS path for formatting cycle diagnostics.
/// @param out Output topological order (leaves first).
/// @return Empty expected on success, or error message naming the cycle or missing import.
std::expected<void, std::string>
dfs_visit(const std::string& name,
          const std::map<std::string, ModuleNode>& modules,
          std::map<std::string, VisitState>& state,
          std::vector<std::string>& stack, std::vector<std::string>& out)
{
    const auto mod_it = modules.find(name);
    if (mod_it == modules.end())
        return std::unexpected(std::format("unknown imported module '{}'", name));

    state[name] = VisitState::Visiting;
    stack.push_back(name);

    for (const std::string& dep : mod_it->second.imports) {
        const auto dep_state =
            state.contains(dep) ? state[dep] : VisitState::Unvisited;
        if (dep_state == VisitState::Visiting) {
            std::string cycle;
            const auto start_it = std::find(stack.begin(), stack.end(), dep);
            for (auto it = start_it; it != stack.end(); ++it) {
                cycle += *it;
                cycle += " -> ";
            }
            cycle += dep;
            return std::unexpected(
                std::format("circular module import detected: {}", cycle));
        }
        if (dep_state == VisitState::Unvisited) {
            auto res = dfs_visit(dep, modules, state, stack, out);
            if (!res)
                return res;
        }
    }

    stack.pop_back();
    state[name] = VisitState::Visited;
    out.push_back(name);
    return {};
}

} // namespace

std::expected<std::vector<std::filesystem::path>, std::string>
discover_module_files(const std::filesystem::path& dir)
{
    std::error_code ec;
    if (!std::filesystem::exists(dir, ec) ||
        !std::filesystem::is_directory(dir, ec)) {
        return std::unexpected(
            std::format("module directory '{}' does not exist", dir.string()));
    }

    std::vector<std::filesystem::path> files;
    for (std::filesystem::directory_iterator it(dir, ec);
         !ec && it != std::filesystem::directory_iterator{}; it.increment(ec)) {
        if (it->is_regular_file(ec) && it->path().extension() == ".sl")
            files.push_back(it->path());
    }
    if (ec) {
        return std::unexpected(std::format(
            "failed scanning module directory '{}': {}", dir.string(),
            ec.message()));
    }

    std::sort(files.begin(), files.end());
    return files;
}

std::expected<std::vector<std::string>, std::string>
resolve_module_order(const std::map<std::string, ModuleNode>& modules)
{
    std::map<std::string, VisitState> state;
    std::vector<std::string> stack;
    std::vector<std::string> order;
    order.reserve(modules.size());

    for (const auto& [name, _] : modules) {
        if (!state.contains(name) || state[name] == VisitState::Unvisited) {
            auto res = dfs_visit(name, modules, state, stack, order);
            if (!res)
                return std::unexpected(res.error());
        }
    }
    return order;
}

} // namespace slang::module
