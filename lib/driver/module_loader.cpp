/// @file
/// @brief Finds, reads, and orders the modules that a program imports.

#include "module_loader.hpp"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <system_error>
#include <unistd.h>
#include <utility>

#include "slang/diag/diagnostic.hpp"
#include "slang/module/lockfile.hpp"
#include "slang/module/manifest.hpp"
#include "slang/support/format.hpp"

namespace slang::driver {

std::expected<std::string, std::string> read_file_contents(const std::string& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return std::unexpected(support::format("failed to open '{}'", path));

    std::string content((std::istreambuf_iterator<char>(file)),
                        std::istreambuf_iterator<char>());
    if (file.bad())
        return std::unexpected(support::format("failed to read '{}'", path));
    return content;
}

std::filesystem::path get_self_exe_dir()
{
    char buf[4096];
    const ssize_t n = ::readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n <= 0)
        return {};
    buf[n] = '\0';
    return std::filesystem::path(buf).parent_path();
}

module::ModuleSearchConfig
build_search_config(const std::filesystem::path& entry_dir,
                    std::string_view std_override)
{
    module::ModuleSearchConfig cfg;
    std::error_code ec;
    std::filesystem::path cur =
        entry_dir.empty() ? std::filesystem::current_path(ec)
                          : std::filesystem::absolute(entry_dir, ec);
    while (!cur.empty()) {
        if (std::filesystem::exists(cur / "slang.toml", ec)) {
            cfg.project_root = cur;
            if (auto m = module::load_manifest_file(cur / "slang.toml"))
                cfg.manifest = std::move(*m);
            if (std::filesystem::exists(cur / "slang.lock", ec)) {
                if (auto l = module::load_lockfile_file(cur / "slang.lock"))
                    cfg.lockfile = std::move(*l);
            }
            break;
        }
        if (cur == cur.parent_path())
            break;
        cur = cur.parent_path();
    }
    if (cfg.project_root.empty()) {
        // `slangc main.sl` names no directory: look in the current one.
        cfg.project_root = entry_dir.empty() ? "." : entry_dir;
    }

    if (!std_override.empty()) {
        cfg.std_root = std::filesystem::path(std_override);
    } else if (const char* env_std = std::getenv("SLANG_STD_PATH")) {
        cfg.std_root = std::filesystem::path(env_std);
    } else {
        const auto exe_dir = get_self_exe_dir();
        if (!exe_dir.empty() &&
            std::filesystem::exists(exe_dir / "../../std", ec)) {
            cfg.std_root = std::filesystem::weakly_canonical(
                exe_dir / "../../std", ec);
        } else if (!cfg.project_root.empty() &&
                   std::filesystem::exists(cfg.project_root / "std", ec)) {
            cfg.std_root = cfg.project_root / "std";
        } else if (std::filesystem::exists(SLANG_SOURCE_STD_DIR, ec)) {
            // Running from a build directory, wherever it is.
            cfg.std_root = SLANG_SOURCE_STD_DIR;
        }
    }
    return cfg;
}

bool load_imported_modules(const ast::Program& entry_prog,
                           const std::filesystem::path& entry_dir,
                           std::string_view std_override,
                           support::Logger* logger, std::ostream& err,
                           LoadedModules& out)
{
    if (entry_prog.imports.empty())
        return true;

    const auto cfg = build_search_config(entry_dir, std_override);
    std::map<std::string, module::ModuleNode> graph;
    std::map<std::string, std::string> alias_for_mod;
    std::map<std::string, std::vector<const ast::Program*>> mod_progs;

    auto join_path = [](std::span<const std::string_view> segs) {
        std::string s;
        for (std::size_t i = 0; i < segs.size(); ++i) {
            if (i > 0) s.push_back('.');
            s += segs[i];
        }
        return s;
    };

    std::vector<std::string> queue;
    module::ModuleNode root_node;
    root_node.name = "__entry__";
    for (const auto& imp : entry_prog.imports) {
        const std::string cname = join_path(imp.path);
        root_node.imports.push_back(cname);
        const std::string alias = imp.alias.empty()
                                      ? std::string(imp.path.back())
                                      : std::string(imp.alias);
        alias_for_mod[cname] = alias;
        queue.push_back(cname);
    }
    graph["__entry__"] = std::move(root_node);

    std::set<std::string> visited;
    std::size_t qi = 0;
    while (qi < queue.size()) {
        const std::string mod_name = queue[qi++];
        if (!visited.insert(mod_name).second)
            continue;
        auto dir_res = module::resolve_import_directory(mod_name, cfg);
        if (!dir_res) {
            err << "error[module]: " << dir_res.error() << '\n';
            return false;
        }
        auto files_res = module::discover_module_files(*dir_res);
        if (!files_res) {
            err << "error[module]: " << files_res.error() << '\n';
            return false;
        }
        module::ModuleNode node;
        node.name = mod_name;
        node.directory = *dir_res;
        node.files = *files_res;

        for (const auto& fpath : node.files) {
            auto txt = read_file_contents(fpath.string());
            if (!txt) {
                err << "error[module]: " << txt.error() << '\n';
                return false;
            }
            out.buffers.push_back(std::make_unique<source::SourceBuffer>(
                fpath.string(), std::move(*txt),
                static_cast<std::uint32_t>(out.buffers.size() + 1)));
            diag::DiagnosticEngine fdiag;
            parser::Parser fp(*out.buffers.back(), fdiag, logger);
            out.parsed.push_back(
                std::make_unique<parser::ParseResult>(fp.parse_program()));
            if (fdiag.has_errors()) {
                for (const auto& d : fdiag.diagnostics())
                    diag::render_diagnostic(d, *out.buffers.back(), err, 1);
                return false;
            }
            const auto& prog = out.parsed.back()->program;
            mod_progs[mod_name].push_back(&prog);
            for (const auto& sub_imp : prog.imports) {
                const std::string sub_name = join_path(sub_imp.path);
                node.imports.push_back(sub_name);
                if (!alias_for_mod.contains(sub_name)) {
                    alias_for_mod[sub_name] = sub_imp.alias.empty()
                                                  ? std::string(sub_imp.path.back())
                                                  : std::string(sub_imp.alias);
                }
                queue.push_back(sub_name);
            }
        }
        graph[mod_name] = std::move(node);
    }

    auto order_res = module::resolve_module_order(graph);
    if (!order_res) {
        err << "error[module]: " << order_res.error() << '\n';
        return false;
    }

    for (const std::string& mname : *order_res) {
        if (mname == "__entry__")
            continue;
        out.imports.push_back(sema::ImportedModule{
            .canonical_name = mname,
            .alias = alias_for_mod.contains(mname) ? alias_for_mod.at(mname)
                                                   : mname,
            .programs = std::move(mod_progs[mname]),
        });
    }
    return true;
}

} // namespace slang::driver
