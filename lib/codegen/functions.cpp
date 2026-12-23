/// @file
/// @brief Declares functions, and emits their bodies.

#include "c_integers.hpp"
#include "c_signatures.hpp"
#include "cleanup.hpp"
#include "coro_loop_costs.hpp"
#include "formatting.hpp"
#include "ir_emitter_impl.hpp"
#include "param_attributes.hpp"
#include "runtime_attributes.hpp"
#include "runtime_functions.hpp"
#include "task_emitter.hpp"

#include "slang/codegen/target_cpu.hpp"
#include "slang/support/target_features.hpp"

#include <llvm/BinaryFormat/Dwarf.h>
#include <llvm/IR/Attributes.h>
#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/Instructions.h>

#include <cstddef>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace slang::codegen {

using namespace slang::hir;

std::string IrEmitter::symbol_name(const HirFunction& fn) {
  if (fn.is_extern || fn.name == "main" || fn.name.contains('.'))
    return fn.name;
  return "_." + fn.name;
}

void IrEmitter::declare_function(const HirFunction& fn) {
  fn_meta_[fn.name] = &fn;
  if (!fn.intrinsic_name.empty())
    return;
  std::vector<llvm::Type*> param_tys;
  param_tys.reserve(fn.params.size());
  for (LocalId pid : fn.params)
    param_tys.push_back(storage_type(fn.locals[pid].type));
  // Functions with `allocates = true` accept an implicit active `Region*` unless this is the `main`
  // entry point.
  const bool hidden_region = fn.allocates && fn.name != "main" && !fn.is_extern;
  if (hidden_region)
    param_tys.push_back(ptr_ty_);

  llvm::Type* ret_ty = lower_type(fn.ret_type);
  auto* ft = llvm::FunctionType::get(ret_ty, param_tys, false);

  if (fn.is_extern) {
    if (std::string mismatch = describe_mismatch(symbol_name(fn), ft); !mismatch.empty())
      report_internal_error(std::move(mismatch));
  }

  // A C function may be declared already, by a call the compiler made itself (`rt_fn`) before the
  // program named it.
  llvm::Function* lfn = mod_.getFunction(symbol_name(fn));
  // A use may have declared it already, for example a value printed with its own `fmt`: the
  // definition takes over that declaration.
  if (lfn == nullptr || lfn->getFunctionType() != ft || (!fn.is_extern && !lfn->isDeclaration()))
    lfn = llvm::Function::Create(ft, llvm::Function::ExternalLinkage, symbol_name(fn), mod_);
  if (fn.is_extern) {
    mark_as_c_function(*lfn);
    apply_runtime_attributes(*lfn);
    // The runtime's own headers know better which of its integers have a sign.
    if (find_runtime_function(symbol_name(fn)) == nullptr) {
      add_c_extensions(*lfn, fn, [this](TypeId type) {
        return !is_unsigned_type(type) && type != hir_.types.bool_ty();
      });
    }
  } else {
    add_param_attributes(*lfn, fn, hir_, [this](TypeId t) { return lower_type(t); });
  }
  if (fn.is_inline) {
    if (fn.target_features.empty())
      lfn->addFnAttr(llvm::Attribute::AlwaysInline);
    else
      lfn->addFnAttr(llvm::Attribute::InlineHint);
  }
  if (fn.is_noinline)
    lfn->addFnAttr(llvm::Attribute::NoInline);
  add_target_features(*lfn, fn);
  if (!fn.is_extern)
    set_work_bound(*lfn, fn.work_bound);
  if (opts_.frame_pointers || opts_.emit_debug_info)
    lfn->addFnAttr("frame-pointer", "all");
  fn_map_[fn.name] = lfn;
  fn_meta_[fn.name] = &fn;
  if (has_coro_copy(fn))
    declare_coro_function(fn);
}

void IrEmitter::add_target_features(llvm::Function& lfn, const HirFunction& fn) {
  if (fn.target_features.empty())
    return;
  const TargetCpu cpu = target_cpu();
  if (!cpu.name.empty())
    lfn.addFnAttr("target-cpu", cpu.name);
  std::string features = cpu.features;
  for (const std::string& f : fn.target_features) {
    if (const auto llvm_feat = support::llvm_feature_for(target_info_.arch, f)) {
      if (!features.empty())
        features += ',';
      features += '+';
      features += *llvm_feat;
    }
  }
  if (!features.empty())
    lfn.addFnAttr("target-features", features);
}

bool IrEmitter::has_coro_copy(const HirFunction& fn) const {
  return program_uses_coro_ && (fn.is_suspending || fn.has_loop) && !fn.is_extern &&
         fn.intrinsic_name.empty();
}

void IrEmitter::declare_coro_function(const HirFunction& fn) {
  std::vector<llvm::Type*> param_tys{ptr_ty_};
  for (LocalId pid : fn.params)
    param_tys.push_back(storage_type(fn.locals[pid].type));
  const bool hidden_region = fn.allocates && fn.name != "main" && !fn.is_extern;
  if (hidden_region)
    param_tys.push_back(ptr_ty_);

  auto* ft = llvm::FunctionType::get(ptr_ty_, param_tys, false);
  const std::string cname = symbol_name(fn) + "$coro";
  const auto linkage = (fn.is_instance || fn.is_closure_lifted) ? llvm::Function::LinkOnceODRLinkage
                                                                : llvm::Function::ExternalLinkage;
  llvm::Function* lfn = mod_.getFunction(cname);
  if (lfn == nullptr || lfn->getFunctionType() != ft || !lfn->isDeclaration())
    lfn = llvm::Function::Create(ft, linkage, cname, mod_);
  if (opts_.frame_pointers || opts_.emit_debug_info)
    lfn->addFnAttr("frame-pointer", "all");
  add_target_features(*lfn, fn);
  coro_fn_map_[fn.name] = lfn;
}

void IrEmitter::emit_function_body(const HirFunction& fn) {
  llvm::Function* lfn = fn_map_.at(fn.name);
  cur_hir_fn_ = &fn;
  cur_llvm_fn_ = lfn;
  local_slots_.assign(fn.locals.size(), nullptr);
  local_types_.assign(fn.locals.size(), nullptr);
  alias_slots_.assign(fn.locals.size(), nullptr);
  local_flags_.assign(fn.locals.size(), nullptr);
  local_region_depth_.assign(fn.locals.size(), 0);
  control_stack_.clear();
  cleanups_.clear();

  auto* entry = llvm::BasicBlock::Create(ctx_, "entry", lfn);
  builder_.SetInsertPoint(entry);

  begin_debug_info(fn, *lfn);

  // Allocate entry-block slots for all locals so LLVM `mem2reg` promotes them to SSA.
  for (const auto& loc : fn.locals) {
    llvm::Type* lty = lower_type(loc.type);
    if (lty->isVoidTy())
      lty = i8_ty_;
    local_types_[loc.id] = lty;
    local_slots_[loc.id] = create_entry_alloca(lty, loc.name);
  }

  // Active Region* register slot (initialized from hidden param or null).
  active_region_slot_ = create_entry_alloca(ptr_ty_, "__active_region");
  const bool hidden_region = fn.allocates && fn.name != "main";
  if (hidden_region) {
    builder_.CreateStore(lfn->getArg(static_cast<unsigned>(fn.params.size())), active_region_slot_);
  } else {
    builder_.CreateStore(llvm::ConstantPointerNull::get(ptr_ty_), active_region_slot_);
  }

  // Store incoming parameters; the callee owns by-value arguments.
  for (std::size_t i = 0; i < fn.params.size(); ++i) {
    const LocalId pid = fn.params[i];
    builder_.CreateStore(lfn->getArg(static_cast<unsigned>(i)), local_slots_[pid]);
    CleanupEmitter(*this).own_local(pid);
  }
  if (fn.is_closure_lifted && !fn.capture_unpack_locals.empty())
    emit_capture_unpack(fn);

  if (opts_.instrument_functions && !fn.is_no_profile && !fn.is_extern) {
    builder_.CreateCall(rt_fn("slang_rt_trace_enter"), {make_global_cstr(fn.name)});
  }

  if (fn.body != nullptr)
    emit_block(*fn.body);

  // Ensure every function exits with a valid LLVM terminator.
  CleanupEmitter(*this).pop_cleanups(0);
  if (!is_terminated()) {
    if (lfn->getReturnType()->isVoidTy())
      builder_.CreateRetVoid();
    else
      builder_.CreateRet(llvm::Constant::getNullValue(lfn->getReturnType()));
  }

  if (opts_.instrument_functions && !fn.is_no_profile && !fn.is_extern) {
    llvm::Value* fn_cstr = make_global_cstr(fn.name);
    auto exit_fn = rt_fn("slang_rt_trace_exit");
    for (auto& bb : *lfn) {
      if (auto* ret = llvm::dyn_cast<llvm::ReturnInst>(bb.getTerminator())) {
        auto* ci = llvm::CallInst::Create(exit_fn, {fn_cstr}, "", ret->getIterator());
        ci->setDebugLoc(ret->getDebugLoc());
      }
    }
  }
  cur_di_sp_ = nullptr;
  builder_.SetCurrentDebugLocation(llvm::DebugLoc());
}

} // namespace slang::codegen
