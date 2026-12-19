/// @file
/// @brief Implementation of optimised builds with ThinLTO.

#include "slang/codegen/thin_lto.hpp"

#include "target_machine.hpp"

#include <llvm/Analysis/ModuleSummaryAnalysis.h>
#include <llvm/Analysis/ProfileSummaryInfo.h>
#include <llvm/Bitcode/BitcodeWriter.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/ModuleSummaryIndex.h>
#include <llvm/LTO/LTO.h>
#include <llvm/Support/Caching.h>
#include <llvm/Support/Error.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/MemoryBuffer.h>
#include <llvm/Support/Threading.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/TargetParser/Host.h>

#include <memory>
#include <mutex>
#include <set>
#include <system_error>

#include "slang/support/format.hpp"

namespace slang::codegen {

namespace {

/// @brief Turns an LLVM error into text.
/// @param error The error.
/// @return Its message.
std::string message(llvm::Error error)
{
    return llvm::toString(std::move(error));
}

/// @brief Describes how ThinLTO makes machine code, as emit_object_file() does.
/// @param level Optimisation level.
/// @return The configuration.
llvm::lto::Config config(OptLevel level)
{
    llvm::lto::Config conf;
    const TargetCpu cpu = target_cpu();
    conf.CPU = cpu.name;
    if (!cpu.features.empty())
        conf.MAttrs.push_back(cpu.features);
    conf.RelocModel = llvm::Reloc::PIC_;
    conf.Options.FunctionSections = true;
    conf.Options.DataSections = true;
    conf.DefaultTriple = llvm::sys::getDefaultTargetTriple();
    switch (level) {
    case OptLevel::O0:
        conf.OptLevel = 0;
        conf.CGOptLevel = llvm::CodeGenOptLevel::None;
        break;
    case OptLevel::O1:
        conf.OptLevel = 1;
        conf.CGOptLevel = llvm::CodeGenOptLevel::Less;
        break;
    case OptLevel::O2:
        conf.OptLevel = 2;
        conf.CGOptLevel = llvm::CodeGenOptLevel::Default;
        break;
    case OptLevel::O3:
        conf.OptLevel = 3;
        conf.CGOptLevel = llvm::CodeGenOptLevel::Aggressive;
        break;
    }
    return conf;
}

} // namespace

std::expected<void, std::string>
write_thin_bitcode(llvm::Module& module, const std::filesystem::path& path)
{
    module.setTargetTriple(llvm::Triple(llvm::sys::getDefaultTargetTriple()));
    // Without profiles every count is unknown, but the summary still asks.
    llvm::ProfileSummaryInfo profile(module);
    const llvm::ModuleSummaryIndex index =
        llvm::buildModuleSummaryIndex(module, nullptr, &profile);
    std::error_code ec;
    llvm::raw_fd_ostream out(path.string(), ec, llvm::sys::fs::OF_None);
    if (ec)
        return std::unexpected(support::format("cannot write {}: {}",
                                               path.string(), ec.message()));
    // Without the hash of the module, ThinLTO caches nothing for it.
    llvm::WriteBitcodeToFile(module, out, false, &index, /*GenerateHash=*/true);
    return {};
}

std::expected<std::vector<std::filesystem::path>, std::string>
thin_link(std::span<const std::filesystem::path> bitcode,
          const std::filesystem::path& directory, OptLevel level,
          const std::filesystem::path& cache, support::Logger* logger)
{
    support::ScopedPhaseTimer timer(logger, support::LogCategory::Codegen,
                                    "thin_link");
    llvm::lto::LTO lto(config(level),
                       llvm::lto::createInProcessThinBackend(
                           llvm::heavyweight_hardware_concurrency()));
    std::vector<std::unique_ptr<llvm::MemoryBuffer>> buffers;
    // The first definition of a name is the one kept; instances made by
    // several modules are the same code.
    std::set<std::string, std::less<>> defined;
    for (const auto& path : bitcode) {
        auto buffer = llvm::MemoryBuffer::getFile(path.string());
        if (!buffer)
            return std::unexpected(support::format(
                "cannot read {}: {}", path.string(), buffer.getError().message()));
        auto input = llvm::lto::InputFile::create((*buffer)->getMemBufferRef());
        if (!input)
            return std::unexpected(message(input.takeError()));
        std::vector<llvm::lto::SymbolResolution> resolutions;
        for (const auto& symbol : (*input)->symbols()) {
            llvm::lto::SymbolResolution r;
            const bool defines = !symbol.isUndefined();
            r.Prevailing = defines && defined.insert(std::string(symbol.getName())).second;
            r.FinalDefinitionInLinkageUnit = defines;
            // Only the C entry is called from outside the program; the
            // runtime calls no function of the program by name.
            r.VisibleToRegularObj = symbol.getName() == "main";
            resolutions.push_back(r);
        }
        if (auto error = lto.add(std::move(*input), resolutions))
            return std::unexpected(message(std::move(error)));
        buffers.push_back(std::move(*buffer));
    }

    std::vector<std::filesystem::path> objects(lto.getMaxTasks());
    std::mutex made;
    const auto object_of = [&](unsigned task) {
        return directory / support::format("thin-{}.o", task);
    };
    const llvm::AddStreamFn add_stream =
        [&](unsigned task, const llvm::Twine&)
        -> llvm::Expected<std::unique_ptr<llvm::CachedFileStream>> {
        const auto path = object_of(task);
        std::error_code ec;
        auto out = std::make_unique<llvm::raw_fd_ostream>(path.string(), ec,
                                                         llvm::sys::fs::OF_None);
        if (ec)
            return llvm::createStringError(ec, "cannot write " + path.string());
        const std::lock_guard lock(made);
        objects[task] = path;
        return std::make_unique<llvm::CachedFileStream>(std::move(out),
                                                        path.string());
    };
    llvm::FileCache file_cache;
    if (!cache.empty()) {
        // A result from the cache is copied to where the stream would write.
        auto local = llvm::localCache(
            "ThinLTO", "slang-thin", cache.string(),
            [&](unsigned task, const llvm::Twine&,
                std::unique_ptr<llvm::MemoryBuffer> buffer) {
                const auto path = object_of(task);
                std::error_code ec;
                llvm::raw_fd_ostream out(path.string(), ec, llvm::sys::fs::OF_None);
                if (!ec)
                    out << buffer->getBuffer();
                const std::lock_guard lock(made);
                objects[task] = path;
            });
        if (!local)
            return std::unexpected(message(local.takeError()));
        file_cache = std::move(*local);
    }
    if (auto error = lto.run(add_stream, file_cache))
        return std::unexpected(message(std::move(error)));
    std::erase_if(objects, [](const auto& path) { return path.empty(); });
    return objects;
}

} // namespace slang::codegen
