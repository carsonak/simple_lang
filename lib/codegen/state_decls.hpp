/// @file
/// @brief Declared functions, constants, and generated glue caches.

#ifndef SLANG_LIB_CODEGEN_STATE_DECLS_HPP
#define SLANG_LIB_CODEGEN_STATE_DECLS_HPP

#include "slang/hir/fwd.hpp"
#include "slang/hir/types.hpp"

#include <llvm/IR/Function.h>
#include <llvm/IR/GlobalVariable.h>

#include <functional>
#include <string>
#include <unordered_map>

namespace slang::codegen {

using namespace slang::hir;

/// @brief The LLVM functions of a module, each declared when first asked for.
///
/// A module that holds the code of one language module needs only the functions that this code
/// calls, out of all those of the program.
class FunctionTable {
public:
  /// The functions declared so far.
  using Map = std::unordered_map<std::string, llvm::Function*>;

  /// @brief Sets what declares a function of the program that is asked for.
  /// @param declare Declares it, or does nothing for an unknown name.
  void set_declarer(std::function<void(const std::string&)> declare) {
    declare_ = std::move(declare);
  }

  /// @brief Finds a function, declaring it first if the program has it.
  /// @param name Its HIR name.
  /// @return Its entry, or end().
  Map::iterator find(const std::string& name) {
    if (!map_.contains(name) && declare_)
      declare_(name);
    return map_.find(name);
  }

  /// @brief Marks "not found" for find().
  /// @return The end of the declared functions.
  Map::iterator end() {
    return map_.end();
  }

  /// @brief Tells whether the program has a function of this name.
  /// @param name Its HIR name.
  /// @return `true` when it exists, now declared.
  bool contains(const std::string& name) {
    return find(name) != end();
  }

  /// @brief Returns a function that the program must have.
  /// @param name Its HIR name.
  /// @return The declared function.
  llvm::Function* at(const std::string& name) {
    return find(name)->second;
  }

  /// @brief Tells whether a function was declared, without declaring it.
  /// @param name Its HIR name.
  /// @return `true` when it was declared already.
  [[nodiscard]] bool declared(const std::string& name) const {
    return map_.contains(name);
  }

  /// @brief Records a function that was just declared.
  /// @param name Its HIR name.
  /// @return The place for it.
  llvm::Function*& operator[](const std::string& name) {
    return map_[name];
  }

  /// @brief Forgets a function.
  /// @param name Its HIR name.
  void erase(const std::string& name) {
    map_.erase(name);
  }

private:
  Map map_;
  std::function<void(const std::string&)> declare_;
};

/// @brief Declared functions, module constants, and generated type-glue caches.
struct DeclState {
  /// Constants by name.
  std::unordered_map<std::string, const HirConst*> const_map_;
  /// Globals made for constant arrays, on first use.
  std::unordered_map<std::string, llvm::GlobalVariable*> const_arrays_;
  /// Declared functions by name.
  FunctionTable fn_map_;
  /// Declared `$coro` entries by name.
  FunctionTable coro_fn_map_;
  /// Constant `{plain, coro}` function descriptors for function values & interfaces.
  std::unordered_map<std::string, llvm::GlobalVariable*> fn_descs_;
  /// What each was lowered from.
  std::unordered_map<std::string, const HirFunction*> fn_meta_;
  /// Functions that destroy a type.
  std::unordered_map<TypeId, llvm::Function*> drop_glue_;
  /// Functions that compare or hash values of a type, by their names.
  std::unordered_map<std::string, llvm::Function*> compare_glue_;
  /// Functions that move a type out of a region.
  std::unordered_map<TypeId, llvm::Function*> relocate_glue_;
  /// Functions that move to the heap what a value lends as `*mut`.
  std::unordered_map<TypeId, llvm::Function*> relocate_lent_glue_;
  /// While the closure of `cor fun[...]() { ... }()` is made: its captures go to another task.
  bool closure_starts_task_ = false;
  /// True if any function in the HIR module uses `cor`, `wait`, `yield;`, or `select`.
  bool program_uses_coro_ = false;
  std::size_t thunk_counter_ = 0; ///< Number of the next function around a started call.
};

} // namespace slang::codegen

#endif // SLANG_LIB_CODEGEN_STATE_DECLS_HPP
