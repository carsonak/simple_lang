/// @file
/// @brief Implementation of the layout report.

#include "slang/codegen/layout_report.hpp"

#include <charconv>

#include <llvm/IR/Constants.h>
#include <llvm/IR/DataLayout.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Metadata.h>
#include <llvm/IR/Module.h>

#include "slang/support/format.hpp"
#include "slang/hir/module.hpp"

namespace slang::codegen {

namespace {

/// @brief Names a struct or enum as the source writes it.
/// @param types Type table of the program.
/// @param name Canonical name, perhaps of an instance (`a.Box__i64`).
/// @param args Type arguments of an instance.
/// @return Such as `a.Box![i64]`.
std::string written(const hir::TypeTable& types, const std::string& name,
                    const std::vector<hir::TypeId>& args)
{
    if (args.empty())
        return name;
    const auto dot = name.rfind('.');
    const auto mark = name.find("__", dot == std::string::npos ? 0 : dot);
    return types.nominal_name(name, hir::Origin{.base = name.substr(0, mark),
                                                .args = args});
}

/// @brief Finds the LLVM type that the emitter made for a declaration.
/// @param module The IR.
/// @param name Canonical name of the struct or enum.
/// @return The type, or null when the program never needed its layout.
const llvm::StructType* find_type(const llvm::Module& module,
                                  const std::string& name)
{
    const auto* type = llvm::StructType::getTypeByName(module.getContext(), name);
    return type != nullptr && !type->isOpaque() ? type : nullptr;
}

/// @brief Which declared field each stored field of a struct is.
/// @param module The IR, with the order the emitter recorded.
/// @param hs The struct.
/// @return For each stored position, the declared field's number.
std::vector<std::size_t> stored_order(const llvm::Module& module,
                                      const hir::HirStruct& hs)
{
    std::vector<std::size_t> order(hs.fields.size());
    for (std::size_t i = 0; i < order.size(); ++i)
        order[i] = i;
    const auto* md = module.getNamedMetadata("slang.fields." + hs.name);
    if (md == nullptr || md->getNumOperands() == 0)
        return order;
    const llvm::MDNode* node = md->getOperand(0);
    for (unsigned i = 0; i < node->getNumOperands() && i < order.size(); ++i)
        if (const auto* c = llvm::mdconst::dyn_extract<llvm::ConstantInt>(
                node->getOperand(i)))
            order[i] = c->getZExtValue();
    return order;
}

} // namespace

std::map<std::string, std::uint64_t> read_stack_usage(std::string_view text)
{
    std::map<std::string, std::uint64_t> frames;
    while (!text.empty()) {
        const auto end = std::min(text.find('\n'), text.size());
        const std::string_view line = text.substr(0, end);
        text.remove_prefix(std::min(text.size(), end + 1));
        // The symbol follows the last ':' before the first tab.
        const auto tab = line.find('\t');
        if (tab == std::string_view::npos)
            continue;
        const auto colon = line.rfind(':', tab);
        const std::string_view symbol =
            line.substr(colon == std::string_view::npos ? 0 : colon + 1,
                        tab - (colon == std::string_view::npos ? 0 : colon + 1));
        const std::string_view rest = line.substr(tab + 1);
        std::uint64_t bytes = 0;
        if (std::from_chars(rest.data(), rest.data() + rest.size(), bytes).ec ==
            std::errc{})
            frames[std::string(symbol)] = bytes;
    }
    return frames;
}

void print_layout(const hir::HirModule& hir, const llvm::Module& module,
                  const std::map<std::string, std::uint64_t>& frames,
                  const std::function<bool(std::string_view name)>& shown,
                  std::ostream& out)
{
    const llvm::DataLayout& dl = module.getDataLayout();
    for (const hir::HirStruct& hs : hir.structs) {
        const auto* type = find_type(module, hs.name);
        if (type == nullptr || !shown(hs.name))
            continue;
        const llvm::StructLayout* sl = dl.getStructLayout(
            const_cast<llvm::StructType*>(type));
        const std::uint64_t size = sl->getSizeInBytes();
        out << support::format("struct {}: size {}, align {}",
                               written(hir.types, hs.name, hs.type_args), size,
                               sl->getAlignment().value());
        if (hs.is_packed || hs.fields.empty()) {
            out << (hs.is_packed ? ", packed\n" : "\n");
            continue;
        }
        // Unused bytes lie between the end of a field and the next offset.
        // Fields are listed where they are stored, which the emitter records
        // when it stored them in another order than declared.
        const auto declared = stored_order(module, hs);
        std::uint64_t unused = 0;
        std::string lines;
        for (std::size_t i = 0; i < hs.fields.size(); ++i) {
            const hir::HirStructField& field = hs.fields[declared[i]];
            const std::uint64_t at = sl->getElementOffset(static_cast<unsigned>(i));
            const std::uint64_t field_size =
                dl.getTypeAllocSize(type->getElementType(static_cast<unsigned>(i)));
            const std::uint64_t next =
                i + 1 < hs.fields.size()
                    ? sl->getElementOffset(static_cast<unsigned>(i + 1))
                    : size;
            lines += support::format("  {:>4}  {}: {} ({} bytes)\n", at,
                                     field.name, hir.types.to_string(field.type),
                                     field_size);
            if (next > at + field_size) {
                lines += support::format("  {:>4}  {} unused\n", at + field_size,
                                         next - at - field_size);
                unused += next - at - field_size;
            }
        }
        if (unused > 0)
            out << support::format(", {} unused", unused);
        out << '\n' << lines;
    }
    for (const hir::HirEnum& he : hir.enums) {
        const auto* type = find_type(module, he.name);
        if (type == nullptr || !shown(he.name))
            continue;
        out << support::format(
            "enum {}: size {}, align {}\n", written(hir.types, he.name, he.type_args),
            dl.getTypeAllocSize(const_cast<llvm::StructType*>(type)).getFixedValue(),
            dl.getABITypeAlign(const_cast<llvm::StructType*>(type)).value());
    }
    for (const hir::HirFunction& fn : hir.functions) {
        const auto frame = frames.find(fn.name);
        if (frame == frames.end() || !shown(fn.name))
            continue;
        out << support::format("fun {}: frame {} bytes\n",
                               hir::written_name(fn, hir.types), frame->second);
    }
}

} // namespace slang::codegen
