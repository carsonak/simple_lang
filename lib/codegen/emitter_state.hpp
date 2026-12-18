/// @file
/// @brief What the lowering of a module to LLVM IR knows at a point.

#ifndef SLANG_LIB_CODEGEN_EMITTER_STATE_HPP
#define SLANG_LIB_CODEGEN_EMITTER_STATE_HPP

#include "scope_exits.hpp"
#include "slang/codegen/ir_emitter.hpp"

#include <llvm/IR/DIBuilder.h>
#include <llvm/IR/DebugInfoMetadata.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/GlobalVariable.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/Support/Alignment.h>

#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace slang::codegen {

using namespace slang::hir;

/// @brief The LLVM functions of a module, each declared when first asked for.
///
/// A module that holds the code of one language module needs only the
/// functions that this code calls, out of all those of the program.
class FunctionTable {
public:
    /// The functions declared so far.
    using Map = std::unordered_map<std::string, llvm::Function*>;

    /// @brief Sets what declares a function of the program that is asked for.
    /// @param declare Declares it, or does nothing for an unknown name.
    void set_declarer(std::function<void(const std::string&)> declare)
    {
        declare_ = std::move(declare);
    }

    /// @brief Finds a function, declaring it first if the program has it.
    /// @param name Its HIR name.
    /// @return Its entry, or end().
    Map::iterator find(const std::string& name)
    {
        if (!map_.contains(name) && declare_)
            declare_(name);
        return map_.find(name);
    }

    /// @brief Marks "not found" for find().
    /// @return The end of the declared functions.
    Map::iterator end() { return map_.end(); }

    /// @brief Tells whether the program has a function of this name.
    /// @param name Its HIR name.
    /// @return `true` when it exists, now declared.
    bool contains(const std::string& name) { return find(name) != end(); }

    /// @brief Returns a function that the program must have.
    /// @param name Its HIR name.
    /// @return The declared function.
    llvm::Function* at(const std::string& name) { return find(name)->second; }

    /// @brief Tells whether a function was declared, without declaring it.
    /// @param name Its HIR name.
    /// @return `true` when it was declared already.
    [[nodiscard]] bool declared(const std::string& name) const
    {
        return map_.contains(name);
    }

    /// @brief Records a function that was just declared.
    /// @param name Its HIR name.
    /// @return The place for it.
    llvm::Function*& operator[](const std::string& name) { return map_[name]; }

    /// @brief Forgets a function.
    /// @param name Its HIR name.
    void erase(const std::string& name) { map_.erase(name); }

private:
    Map map_;
    std::function<void(const std::string&)> declare_;
};

/// @brief What to do with each part of the values that emit_each_part() is given.
struct PartVisitor {
    /// A member, payload or element: its type, its address in each value, and how
    /// it is aligned.
    std::function<void(TypeId, const std::vector<llvm::Value*>&, llvm::MaybeAlign)>
        part;
    /// Which variant each enum is, or how many elements each slice has. Parts
    /// follow only where these are equal, or up to the smaller number.
    std::function<void(const std::vector<llvm::Value*>&)> count;
    bool is_count_last = false; ///< Elements come before their number.
};

/// @brief The module being emitted, the types and functions made for it so far,
///        and the place in the function being emitted.
struct EmitterState {
    /// @brief Starts with an empty module.
    /// @param ctx LLVM context that owns the types.
    /// @param mod Module that receives the IR.
    /// @param hir Checked module to lower.
    /// @param opts Emission options.
    EmitterState(llvm::LLVMContext& ctx, llvm::Module& mod, const HirModule& hir,
                 const EmitOptions& opts)
        : ctx_(ctx), mod_(mod), hir_(hir), opts_(opts), builder_(ctx)
    {
    }

    /// Owns the types.
    llvm::LLVMContext& ctx_;
    /// Receives the IR.
    llvm::Module& mod_;
    /// What is lowered.
    const HirModule& hir_;
    /// How to lower it.
    const EmitOptions& opts_;
    /// Where code is emitted.
    llvm::IRBuilder<> builder_;
    /// Makes debug info; null without it.
    std::unique_ptr<llvm::DIBuilder> dib_;
    std::vector<llvm::DIFile*> di_files_; ///< Indexed by `SourceLocation::file`.
    source::SourceSpan cur_span_{}; ///< Innermost expression being emitted.
    /// Debug info of the module.
    llvm::DICompileUnit* di_cu_ = nullptr;
    /// Debug info of the function.
    llvm::DISubprogram* cur_di_sp_ = nullptr;
    /// `ptr`.
    llvm::PointerType* ptr_ty_ = nullptr;
    /// `i1`.
    llvm::IntegerType* i1_ty_ = nullptr;
    /// `i8`.
    llvm::IntegerType* i8_ty_ = nullptr;
    /// `i32`.
    llvm::IntegerType* i32_ty_ = nullptr;
    /// `i64`.
    llvm::IntegerType* i64_ty_ = nullptr;
    /// `float`.
    llvm::Type* f32_ty_ = nullptr;
    /// `double`.
    llvm::Type* f64_ty_ = nullptr;
    /// `void`.
    llvm::Type* void_ty_ = nullptr;
    /// Text or slice: address and length.
    llvm::StructType* str_ty_ = nullptr;
    /// Pointer into a region.
    llvm::StructType* fat_ptr_ty_ = nullptr;
    /// Function and what it captured.
    llvm::StructType* closure_ty_ = nullptr;
    /// Type and value of an `Any`.
    llvm::StructType* any_ty_ = nullptr;
    /// By number of the struct.
    std::vector<llvm::StructType*> struct_types_;
    /// By number of the enum.
    std::vector<llvm::StructType*> enum_types_;
    /// Structs whose body is set.
    std::vector<bool> struct_defined_;
    /// By number of the struct: where each declared field is stored, or empty
    /// when the fields are stored as declared.
    std::vector<std::vector<std::uint32_t>> field_slots_;
    /// Enums whose body is set.
    std::vector<bool> enum_defined_;
    /// First failure, or empty.
    std::string internal_error_;
    /// Those made so far.
    std::unordered_map<TypeId, llvm::StructType*> union_types_;
    /// Type descriptions made so far.
    std::unordered_map<std::string, llvm::Value*> type_desc_cache_;
    /// Constants by name.
    std::unordered_map<std::string, const HirConst*> const_map_;
    /// Globals made for constant arrays, on first use.
    std::unordered_map<std::string, llvm::GlobalVariable*> const_arrays_;
    /// Declared functions by name.
    FunctionTable fn_map_;
    /// What each was lowered from.
    std::unordered_map<std::string, const HirFunction*> fn_meta_;
    /// Function being emitted.
    const HirFunction* cur_hir_fn_ = nullptr;
    /// The same, or a helper.
    llvm::Function* cur_llvm_fn_ = nullptr;
    /// Address of each local.
    std::vector<llvm::AllocaInst*> local_slots_;
    std::vector<llvm::AllocaInst*> alias_slots_; ///< Address of borrowed locals.
    std::vector<llvm::AllocaInst*> local_flags_; ///< Ownership flag per local.
    std::vector<Cleanup> cleanups_;              ///< Pending scope-exit work.
    const HirExpr* block_lived_ = nullptr; ///< Temporary extended to its block.
    /// Functions that destroy a type.
    std::unordered_map<TypeId, llvm::Function*> drop_glue_;
    /// Functions that compare or hash values of a type, by their names.
    std::unordered_map<std::string, llvm::Function*> compare_glue_;
    /// Functions that move a type out of a region.
    std::unordered_map<TypeId, llvm::Function*> relocate_glue_;
    /// Region blocks around each local's declaration.
    std::vector<std::size_t> local_region_depth_;
    /// Type of each local.
    std::vector<llvm::Type*> local_types_;
    /// Holds the region in use.
    llvm::AllocaInst* active_region_slot_ = nullptr;
    /// Targets of `break` and the like.
    std::vector<ControlTarget> control_stack_;
    std::size_t thunk_counter_ = 0; ///< Number of the next coroutine thunk.
};

} // namespace slang::codegen

#endif // SLANG_LIB_CODEGEN_EMITTER_STATE_HPP
