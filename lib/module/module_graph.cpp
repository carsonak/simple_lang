/// @file
/// @brief Implementation of directory-as-module discovery and acyclic DAG sort.

#include "slang/module/module_graph.hpp"

#include "slang/support/format.hpp"

#include <algorithm>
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
/// @return Empty expected on success, or the import that closes a cycle or is missing.
std::expected<void, ImportError>
dfs_visit(const std::string& name,
          const std::map<std::string, ModuleNode>& modules,
          std::map<std::string, VisitState>& state,
          std::vector<std::string>& stack, std::vector<std::string>& out)
{
    const auto mod_it = modules.find(name);
    if (mod_it == modules.end())
        return std::unexpected(ImportError{
            .message = support::format("unknown imported module '{}'", name),
            .from = stack.empty() ? std::string{} : stack.back(),
            .to = name,
        });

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
            return std::unexpected(ImportError{
                .message =
                    support::format("modules import each other: {}", cycle),
                .from = name,
                .to = dep,
            });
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

/// @brief Lists the directories that hold a project's own modules.
/// @param cfg Project root and manifest.
/// @return Roots in the order in which they are searched.
std::vector<std::filesystem::path> local_roots(const ModuleSearchConfig& cfg)
{
    std::vector<std::filesystem::path> roots;
    if (!cfg.project_root.empty())
        roots.push_back(cfg.project_root);
    for (const auto& path : cfg.manifest.search_paths) {
        std::filesystem::path root = path;
        if (root.is_relative() && !cfg.project_root.empty())
            root = cfg.project_root / root;
        roots.push_back(std::move(root));
    }
    if (!cfg.manifest.entry.empty() && !cfg.project_root.empty())
        roots.push_back(cfg.project_root / cfg.manifest.entry);
    return roots;
}

} // namespace

std::expected<std::vector<std::filesystem::path>, std::string>
discover_module_files(const std::filesystem::path& dir, bool with_tests)
{
    std::error_code ec;
    if (!std::filesystem::exists(dir, ec) ||
        !std::filesystem::is_directory(dir, ec)) {
        return std::unexpected(
            support::format("module directory '{}' does not exist", dir.string()));
    }

    std::vector<std::filesystem::path> files;
    for (std::filesystem::directory_iterator it(dir, ec);
         !ec && it != std::filesystem::directory_iterator{}; it.increment(ec)) {
        if (it->is_regular_file(ec) && it->path().extension() == ".sl" &&
            (with_tests || !is_test_file(it->path())))
            files.push_back(it->path());
    }
    if (ec) {
        return std::unexpected(support::format(
            "failed scanning module directory '{}': {}", dir.string(),
            ec.message()));
    }

    std::sort(files.begin(), files.end());
    return files;
}

std::expected<std::vector<std::string>, ImportError>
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

bool is_test_file(const std::filesystem::path& file)
{
    return file.filename().string().ends_with("_test.sl");
}

std::string module_name_of(const std::filesystem::path& dir,
                           const ModuleSearchConfig& cfg)
{
    std::error_code ec;
    const auto path = std::filesystem::canonical(dir, ec);
    // Path below a root, or empty when the directory is not below it.
    const auto below = [&](const std::filesystem::path& root) {
        const auto base = std::filesystem::weakly_canonical(root, ec);
        const auto rel = path.lexically_relative(base);
        return rel.empty() || rel == "." || *rel.begin() == ".."
                   ? std::filesystem::path{}
                   : rel;
    };
    const auto dotted = [](const std::filesystem::path& rel) {
        std::string name;
        for (const auto& part : rel) {
            if (!name.empty())
                name += '.';
            name += part.string();
        }
        return name;
    };
    if (!cfg.std_root.empty()) {
        if (const auto rel = below(cfg.std_root); !rel.empty())
            return "std." + dotted(rel);
    }
    // The innermost root gives the shortest name.
    std::filesystem::path shortest;
    for (const auto& root : local_roots(cfg)) {
        const auto rel = below(root);
        if (!rel.empty() &&
            (shortest.empty() || std::ranges::distance(rel) <
                                     std::ranges::distance(shortest)))
            shortest = rel;
    }
    return shortest.empty() ? path.filename().string() : dotted(shortest);
}

std::expected<std::filesystem::path, std::string>
resolve_import_directory(std::string_view import_path,
                         const ModuleSearchConfig& cfg)
{
    if (import_path.empty())
        return std::unexpected(std::string("empty module import path"));

    std::vector<std::string_view> segs;
    std::size_t pos = 0;
    while (pos <= import_path.size()) {
        const std::size_t dot = import_path.find('.', pos);
        if (dot == std::string_view::npos) {
            segs.push_back(import_path.substr(pos));
            break;
        }
        segs.push_back(import_path.substr(pos, dot - pos));
        pos = dot + 1;
    }

    auto has_sl_files = [](const std::filesystem::path& dir) -> bool {
        std::error_code ec;
        if (!std::filesystem::exists(dir, ec) ||
            !std::filesystem::is_directory(dir, ec)) {
            return false;
        }
        for (std::filesystem::directory_iterator it(dir, ec);
             !ec && it != std::filesystem::directory_iterator{};
             it.increment(ec)) {
            if (it->is_regular_file(ec) && it->path().extension() == ".sl" &&
                !is_test_file(it->path()))
                return true;
        }
        return false;
    };

    // 1. `std.*` -> `<std_root>/<subpath>`
    if (segs.front() == "std") {
        if (cfg.std_root.empty()) {
            return std::unexpected(support::format(
                "cannot resolve '{}': std library root not configured",
                import_path));
        }
        std::filesystem::path p = cfg.std_root;
        for (std::size_t i = 1; i < segs.size(); ++i)
            p /= segs[i];
        if (has_sl_files(p))
            return p;
        return std::unexpected(support::format(
            "std module '{}' not found at '{}'", import_path, p.string()));
    }

    // 2. Project-local modules (relative to project_root and manifest search_paths)
    std::filesystem::path rel;
    for (std::string_view s : segs)
        rel /= s;

    for (const auto& root : local_roots(cfg)) {
        const auto cand = root / rel;
        if (has_sl_files(cand))
            return cand;
    }

    // 3. Third-party packages in `slang.lock`
    const std::string pkg_name(segs.front());
    for (const auto& pkg : cfg.lockfile.packages) {
        if (pkg.name == pkg_name) {
            if (!cfg.manifest.deps.empty() &&
                !cfg.manifest.deps.contains(pkg_name)) {
                return std::unexpected(support::format(
                    "package '{}' in slang.lock is not declared in slang.toml [dependencies]",
                    pkg_name));
            }
            std::filesystem::path p = pkg.root;
            if (p.is_relative() && !cfg.project_root.empty())
                p = cfg.project_root / p;
            for (std::size_t i = 1; i < segs.size(); ++i)
                p /= segs[i];
            if (has_sl_files(p))
                return p;
            return std::unexpected(support::format(
                "module '{}' in package '{}' not found at '{}'", import_path,
                pkg_name, p.string()));
        }
    }

    return std::unexpected(
        support::format("unresolved module import '{}'", import_path));
}

} // namespace slang::module
