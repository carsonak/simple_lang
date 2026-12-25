/// @file
/// @brief Puts a module together: its functions, the entry point, and debug information.

#include "c_signatures.hpp"
#include "cleanup.hpp"
#include "formatting.hpp"
#include "ir_emitter_impl.hpp"
#include "runtime_attributes.hpp"
#include "task_emitter.hpp"
#include "wide_vectors.hpp"

#include "slang/codegen/target_cpu.hpp"
#include "slang/hir/module.hpp"

#include <llvm/BinaryFormat/Dwarf.h>
#include <llvm/IR/Attributes.h>
#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DebugInfoMetadata.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/Module.h>
#include <llvm/Support/CodeGen.h>
#include <llvm/TargetParser/Triple.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace slang::codegen {

using namespace slang::hir;

namespace {

/// @brief Has LLVM describe the stack frame of every function, for traces, debuggers and profilers.
///
/// Nothing in a program unwinds, so LLVM would leave this out wherever it notices that. On systems
/// that keep the return address in a register, it would also not save that register before a call
/// that never returns, such as the one that reports a trap. A trace then ends at that function or
/// repeats it.
/// @param module The complete module.
void request_unwind_tables(llvm::Module& module) {
  constexpr auto kKind = llvm::UWTableKind::Default;
  // For the functions that LLVM adds.
  module.setUwtable(kKind);
  for (llvm::Function& function : module) {
    if (!function.isDeclaration())
      function.setUWTableKind(kKind);
  }
}

} // namespace

IrEmitter::IrEmitter(llvm::LLVMContext& ctx, llvm::Module& mod, const HirModule& hir,
                     const EmitOptions& opts)
    : EmitterState(ctx, mod, hir, opts) {
  ptr_ty_ = llvm::PointerType::getUnqual(ctx_);
  i1_ty_ = llvm::Type::getInt1Ty(ctx_);
  i8_ty_ = llvm::Type::getInt8Ty(ctx_);
  i32_ty_ = llvm::Type::getInt32Ty(ctx_);
  i64_ty_ = llvm::Type::getInt64Ty(ctx_);
  size_ty_ = mod_.getDataLayout().getIntPtrType(ctx_);
  f32_ty_ = llvm::Type::getFloatTy(ctx_);
  f64_ty_ = llvm::Type::getDoubleTy(ctx_);
  void_ty_ = llvm::Type::getVoidTy(ctx_);

  // Literal types, not named ones: LLVM makes all literal types of one shape the same type, so when
  // ThinLTO copies a function into another module its parameters keep the types of the calls, and
  // it can be inlined. A named type could be taken for another of the same shape.
  str_ty_ = llvm::StructType::get(ctx_, {ptr_ty_, size_ty_});
  fat_ptr_ty_ = llvm::StructType::get(ctx_, {ptr_ty_, ptr_ty_, i64_ty_});
  closure_ty_ = llvm::StructType::get(ctx_, {ptr_ty_, ptr_ty_});
  any_ty_ = llvm::StructType::get(ctx_, {ptr_ty_, ptr_ty_});
}

std::expected<void, std::string> IrEmitter::emit() {
  // `--trace=lines` needs only the line tables; `-g` adds the rest.
  if (opts_.emit_debug_info || opts_.emit_line_tables) {
    mod_.addModuleFlag(llvm::Module::Warning, "Dwarf Version", 5);
    mod_.addModuleFlag(llvm::Module::Warning, "Debug Info Version", llvm::DEBUG_METADATA_VERSION);
    dib_ = std::make_unique<llvm::DIBuilder>(mod_);
    for (const auto* file : opts_.sources)
      di_files_.push_back(create_di_file(file->name()));
    if (di_files_.empty())
      di_files_.push_back(create_di_file(hir_.name));
    di_cu_ = dib_->createCompileUnit(llvm::dwarf::DW_LANG_C, di_files_.front(), "slangc", false, "",
                                     0, "",
                                     opts_.emit_debug_info ? llvm::DICompileUnit::FullDebug
                                                           : llvm::DICompileUnit::LineTablesOnly);
  }

  // Step 1: Pre-declare nominal struct and enum LLVM types.
  struct_types_.resize(hir_.structs.size(), nullptr);
  for (std::size_t i = 0; i < hir_.structs.size(); ++i) {
    struct_types_[i] = llvm::StructType::create(ctx_, hir_.structs[i].name);
  }

  enum_types_.resize(hir_.enums.size(), nullptr);
  for (std::size_t i = 0; i < hir_.enums.size(); ++i) {
    enum_types_[i] = llvm::StructType::create(ctx_, hir_.enums[i].name);
  }

  struct_defined_.assign(hir_.structs.size(), false);
  enum_defined_.assign(hir_.enums.size(), false);
  for (std::size_t i = 0; i < hir_.structs.size(); ++i)
    define_struct(i);
  for (std::size_t i = 0; i < hir_.enums.size(); ++i)
    define_enum(i);

  // Index module-level folded constants.
  for (const auto& c : hir_.consts)
    const_map_[c.name] = &c;

  program_uses_coro_ = uses_coroutines(hir_);

  // Step 2: Declare the functions. A unit declares only what its code calls, when it first calls
  // it.
  for (const auto& fn : hir_.functions)
    fn_meta_[fn.name] = &fn;
  if (opts_.unit) {
    fn_map_.set_declarer([this](const std::string& name) {
      if (const auto fn = fn_meta_.find(name); fn != fn_meta_.end())
        declare_function(*fn->second);
    });
    coro_fn_map_.set_declarer([this](const std::string& name) {
      if (const auto fn = fn_meta_.find(name); fn != fn_meta_.end())
        declare_function(*fn->second);
    });
  } else {
    for (const auto& fn : hir_.functions)
      declare_function(fn);
  }

  // Step 3: Emit function bodies. A program needs only those that its entry leads to; without an
  // entry, anything of its own may be called from outside.
  llvm::Function* run_entry = nullptr;
  if (opts_.emit_entry_shim || opts_.emit_run_entry)
    run_entry = emit_run_entry();
  emit_function_bodies(run_entry == nullptr);

  // Step 4: Optional C-ABI `int main(int argc, char** argv)` entry shim for AOT binaries.
  if (opts_.emit_entry_shim && run_entry != nullptr) {
    if (const auto user_main = fn_map_.find("main"); user_main != fn_map_.end()) {
      user_main->second->setName("__slang_main");
      user_main->second->setLinkage(llvm::Function::InternalLinkage);
    }

    auto* entry_ft = llvm::FunctionType::get(i32_ty_, {i32_ty_, ptr_ty_}, false);
    auto* entry_fn =
        llvm::Function::Create(entry_ft, llvm::Function::ExternalLinkage, "main", mod_);
    if (opts_.frame_pointers || opts_.emit_debug_info)
      entry_fn->addFnAttr("frame-pointer", "all");
    auto* bb = llvm::BasicBlock::Create(ctx_, "entry", entry_fn);
    builder_.SetInsertPoint(bb);

    builder_.CreateCall(rt_fn("slang_rt_set_args"), {entry_fn->getArg(0), entry_fn->getArg(1)});

    const uint32_t pflags = (opts_.profile_alloc ? 1U : 0U) | (opts_.profile_region ? 2U : 0U) |
                            (opts_.profile_coro ? 4U : 0U);
    if (pflags != 0U) {
      builder_.CreateCall(rt_fn("slang_rt_profile_enable"),
                          {llvm::ConstantInt::get(i32_ty_, pflags)});
    }

    llvm::Value* status = builder_.CreateCall(run_entry, {});
    llvm::Value* have_ended = builder_.CreateCall(rt_fn("slang_rt_tasks_finish"), {});

    if (pflags != 0U) {
      builder_.CreateCall(rt_fn("slang_rt_profile_flush"), {});
    }
    if (opts_.instrument_functions) {
      builder_.CreateCall(rt_fn("slang_rt_trace_flush"), {});
    }

    llvm::Value* exit_status = builder_.CreateTrunc(status, i32_ty_);
    // Returning destroys what coroutines that did not stop may still use.
    auto* leave_bb = llvm::BasicBlock::Create(ctx_, "leave", entry_fn);
    auto* return_bb = llvm::BasicBlock::Create(ctx_, "return", entry_fn);
    builder_.CreateCondBr(builder_.CreateIsNotNull(have_ended), return_bb, leave_bb);
    builder_.SetInsertPoint(leave_bb);
    builder_.CreateCall(rt_fn("slang_rt_process_exit"), {exit_status});
    builder_.CreateUnreachable();
    builder_.SetInsertPoint(return_bb);
    builder_.CreateRet(exit_status);
  }
  if (dib_ != nullptr)
    dib_->finalize();
  if (!internal_error_.empty())
    return std::unexpected(internal_error_);
  pass_wide_vectors_in_memory(mod_, baseline_vector_bits());
  if (opts_.unwind_tables)
    request_unwind_tables(mod_);
  return pass_structs_as_c(mod_, llvm::Triple(target_triple()));
}

void IrEmitter::emit_function_bodies(bool all) {
  // In a unit, a function that any module may need is made where it is used; the rest belongs to
  // the module whose source holds it.
  const auto on_demand = [](const HirFunction& fn) {
    return fn.is_instance || fn.is_closure_lifted;
  };
  std::vector<const HirFunction*> waiting;
  std::vector<const HirFunction*> hidden;
  for (const auto& fn : hir_.functions) {
    if (fn.is_extern || !fn.intrinsic_name.empty() || fn.body == nullptr)
      continue;
    if (opts_.unit && !on_demand(fn) && fn.module != *opts_.unit) {
      // Its module exports no copy that can stop, but instances of the module's generic functions,
      // which are made here, may start or call it.
      if (!fn.is_pub && has_coro_copy(fn))
        hidden.push_back(&fn);
      continue;
    }
    waiting.push_back(&fn);
  }
  // Sort by canonical name so on-demand generic emission order does not depend on monomorphization
  // order across unrelated modules.
  std::ranges::sort(waiting, {}, &HirFunction::name);
  std::ranges::sort(hidden, {}, &HirFunction::name);
  std::vector<const HirFunction*> copies;
  // Each body can be the first to use other functions.
  for (bool found = true; found;) {
    found = false;
    std::vector<const HirFunction*> unused;
    for (const HirFunction* fn : waiting) {
      const bool optional = opts_.unit ? on_demand(*fn) : !all || is_std_declaration(fn->name);
      const bool used_plain = fn_map_.declared(fn->name) && !fn_map_.at(fn->name)->use_empty();
      const bool used_coro =
          coro_fn_map_.declared(fn->name) && !coro_fn_map_.at(fn->name)->use_empty();
      if (optional && !used_plain && !used_coro) {
        unused.push_back(fn);
        continue;
      }
      if (opts_.unit && on_demand(*fn)) {
        fn_map_.at(fn->name)->setLinkage(llvm::Function::LinkOnceODRLinkage);
        if (has_coro_copy(*fn)) {
          coro_fn_map_.at(fn->name)->setLinkage(llvm::Function::LinkOnceODRLinkage);
        }
      } else if (has_coro_copy(*fn) && !fn->is_pub && !fn->is_test && fn->name != "main" &&
                 !on_demand(*fn)) {
        coro_fn_map_.at(fn->name)->setLinkage(llvm::Function::InternalLinkage);
      }
      emit_function_body(*fn);
      // Other modules may start what a library exports.
      const bool exports_copy = opts_.unit && !opts_.unit->empty() && fn->is_pub && !on_demand(*fn);
      if (has_coro_copy(*fn) && (fn->is_suspending || exports_copy))
        TaskEmitter(*this).emit_coroutine_copy(*fn);
      else if (has_coro_copy(*fn))
        copies.push_back(fn);
      found = true;
    }
    waiting = std::move(unused);
    found = emit_started_copies(copies) || found;
    std::erase_if(hidden, [&](const HirFunction* fn) {
      if (!coro_fn_map_.declared(fn->name) || coro_fn_map_.at(fn->name)->use_empty())
        return false;
      coro_fn_map_.at(fn->name)->setLinkage(llvm::Function::LinkOnceODRLinkage);
      TaskEmitter(*this).emit_coroutine_copy(*fn);
      return found = true;
    });
  }
  waiting.insert(waiting.end(), copies.begin(), copies.end());
  for (const HirFunction* fn : waiting) {
    if (fn_map_.declared(fn->name) && fn_map_.at(fn->name)->isDeclaration()) {
      fn_map_.at(fn->name)->eraseFromParent();
      fn_map_.erase(fn->name);
    }
    if (coro_fn_map_.declared(fn->name)) {
      coro_fn_map_.at(fn->name)->eraseFromParent();
      coro_fn_map_.erase(fn->name);
    }
  }
}

bool IrEmitter::emit_started_copies(std::vector<const HirFunction*>& waiting) {
  const std::size_t before = waiting.size();
  std::vector<const HirFunction*> unused;
  for (const HirFunction* fn : waiting) {
    if (coro_fn_map_.at(fn->name)->use_empty())
      unused.push_back(fn);
    else
      TaskEmitter(*this).emit_coroutine_copy(*fn);
  }
  waiting = std::move(unused);
  return waiting.size() != before;
}

void IrEmitter::begin_debug_info(const HirFunction& fn, llvm::Function& lfn) {
  cur_di_sp_ = nullptr;
  if (dib_ == nullptr || fn.is_extern)
    return;
  auto* type = dib_->createSubroutineType(dib_->getOrCreateTypeArray({}));
  const auto line = static_cast<unsigned>(std::max<std::size_t>(fn.span.start.line, 1));
  const auto column = static_cast<unsigned>(std::max<std::size_t>(fn.span.start.column, 1));
  llvm::DIFile* file = di_files_.at(fn.span.start.file);
  cur_di_sp_ =
      dib_->createFunction(file, fn.name, lfn.getName(), file, line, type, line,
                           llvm::DINode::FlagPrototyped, llvm::DISubprogram::SPFlagDefinition);
  lfn.setSubprogram(cur_di_sp_);
  builder_.SetCurrentDebugLocation(llvm::DILocation::get(ctx_, line, column, cur_di_sp_));
}

bool IrEmitter::traces_function(const HirFunction* fn) const {
  return opts_.instrument_functions && fn != nullptr && !fn->is_no_profile && !fn->is_extern;
}

llvm::DIFile* IrEmitter::create_di_file(const std::filesystem::path& path) {
  return dib_->createFile(path.has_filename() ? path.filename().string() : "module.sl",
                          path.has_parent_path() ? path.parent_path().string() : ".");
}

void IrEmitter::report_internal_error(std::string msg) {
  if (internal_error_.empty())
    internal_error_ = std::move(msg);
}

bool IrEmitter::is_terminated() const {
  return builder_.GetInsertBlock()->getTerminator() != nullptr;
}

} // namespace slang::codegen
