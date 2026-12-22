/// @file
/// @brief Implementation of slang::hir::TypeTable.

#include "slang/hir/types.hpp"
#include "slang/hir/items.hpp"

#include "slang/ast/prelude.hpp"

#include "slang/support/format.hpp"

#include <charconv>
#include "slang/ast/types.hpp"

namespace slang::hir {

namespace {

/// The struct of the standard library that format strings make.
constexpr std::string_view kStringName = "std.core.String";

/// Index of that struct until it is declared.
constexpr std::uint32_t kUndeclared = ~std::uint32_t{0};

} // namespace

TypeTable::TypeTable()
{
    error_id_ = push(ErrorType{});
    void_id_ = push(VoidType{});
    never_id_ = push(NeverType{});
    bool_id_ = push(BoolType{});
    char_id_ = push(CharType{});
    i64_id_ = push(SignedIntType{.bits = 64, .is_size = false});
    u64_id_ = push(UnsignedIntType{.bits = 64, .is_size = false});
    isize_id_ = push(SignedIntType{.bits = 64, .is_size = true});
    usize_id_ = push(UnsignedIntType{.bits = 64, .is_size = true});
    f32_id_ = push(FloatType{.bits = 32});
    f64_id_ = push(FloatType{.bits = 64});
    str_id_ = push(StrType{});
    bigint_id_ = push(BigIntType{});
    bigrat_id_ = push(BigRatType{});
    bigfloat_id_ = push(BigFloatType{});
    string_id_ = push(StructType{.struct_id = kUndeclared, .name = std::string(kStringName)});
    untyped_int_id_ = push(UntypedIntType{});
    untyped_float_id_ = push(UntypedFloatType{});
    region_id_ = push(RegionType{});
    any_id_ = push(AnyType{});
    raw_ptr_id_ = push(RawPtrType{});
}

TypeId TypeTable::push(Type::Kind kind)
{
    const auto id = static_cast<TypeId>(types_.size());
    types_.push_back(Type{.kind = std::move(kind)});
    return id;
}

TypeId TypeTable::intern_signed(std::uint32_t bits)
{
    if (bits == 64)
        return i64_id_;
    for (TypeId id = 0; id < types_.size(); ++id) {
        if (const auto* s = std::get_if<SignedIntType>(&types_[id].kind)) {
            if (!s->is_size && s->bits == bits)
                return id;
        }
    }
    return push(SignedIntType{.bits = bits, .is_size = false});
}

TypeId TypeTable::intern_unsigned(std::uint32_t bits)
{
    if (bits == 64)
        return u64_id_;
    for (TypeId id = 0; id < types_.size(); ++id) {
        if (const auto* u = std::get_if<UnsignedIntType>(&types_[id].kind)) {
            if (!u->is_size && u->bits == bits)
                return id;
        }
    }
    return push(UnsignedIntType{.bits = bits, .is_size = false});
}

std::optional<TypeId> TypeTable::resolve_builtin(std::string_view name)
{
    if (name == "bool") return bool_id_;
    if (name == "char") return char_id_;
    if (name == "isize") return isize_id_;
    if (name == "usize") return usize_id_;
    if (name == "f32") return f32_id_;
    if (name == "f64") return f64_id_;
    if (name == "str") return str_id_;
    if (name == "bigint") return bigint_id_;
    if (name == "bigrat") return bigrat_id_;
    if (name == "bigfloat") return bigfloat_id_;
    if (name == "Region") return region_id_;
    if (name == "Any") return any_id_;
    if (name == "RawPtr") return raw_ptr_id_;

    // Zig-style arbitrary bit-width integers: i1..i512 and u1..u512.
    if (name.size() >= 2 && (name[0] == 'i' || name[0] == 'u') &&
        name[1] != '0') {
        std::uint32_t bits = 0;
        const char* begin = name.data() + 1;
        const char* end = name.data() + name.size();
        const auto [ptr, ec] = std::from_chars(begin, end, bits);
        if (ec == std::errc{} && ptr == end && bits >= 1 && bits <= 512) {
            return name[0] == 'i' ? intern_signed(bits) : intern_unsigned(bits);
        }
    }
    return std::nullopt;
}

TypeId TypeTable::intern_pointer(TypeId pointee, bool is_mut,
                                 bool is_region_fat)
{
    for (TypeId id = 0; id < types_.size(); ++id) {
        if (const auto* p = std::get_if<PointerType>(&types_[id].kind)) {
            if (p->pointee == pointee && p->is_mut == is_mut &&
                p->is_region_fat == is_region_fat) {
                return id;
            }
        }
    }
    return push(PointerType{
        .pointee = pointee, .is_mut = is_mut, .is_region_fat = is_region_fat});
}

TypeId TypeTable::intern_slice(TypeId elem, bool is_mut)
{
    for (TypeId id = 0; id < types_.size(); ++id) {
        if (const auto* s = std::get_if<SliceType>(&types_[id].kind)) {
            if (s->elem == elem && s->is_mut == is_mut)
                return id;
        }
    }
    return push(SliceType{.elem = elem, .is_mut = is_mut});
}

TypeId TypeTable::intern_array(TypeId elem, std::uint64_t length,
                               TypeId length_param)
{
    for (TypeId id = 0; id < types_.size(); ++id) {
        if (const auto* a = std::get_if<ArrayType>(&types_[id].kind)) {
            if (a->elem == elem && a->length == length &&
                a->length_param == length_param)
                return id;
        }
    }
    return push(ArrayType{
        .elem = elem, .length = length, .length_param = length_param});
}

TypeId TypeTable::intern_simd(TypeId elem, std::uint32_t lanes,
                              TypeId lanes_param)
{
    for (TypeId id = 0; id < types_.size(); ++id) {
        if (const auto* s = std::get_if<SimdType>(&types_[id].kind)) {
            if (s->elem == elem && s->lanes == lanes &&
                s->lanes_param == lanes_param)
                return id;
        }
    }
    return push(SimdType{
        .elem = elem, .lanes = lanes, .lanes_param = lanes_param});
}

bool TypeTable::is_valid_simd_elem(TypeId id) const noexcept
{
    const auto& k = get(id).kind;
    if (const auto* s = std::get_if<SignedIntType>(&k))
        return !s->is_size &&
               (s->bits == 8 || s->bits == 16 || s->bits == 32 || s->bits == 64);
    if (const auto* u = std::get_if<UnsignedIntType>(&k))
        return !u->is_size &&
               (u->bits == 8 || u->bits == 16 || u->bits == 32 || u->bits == 64);
    if (const auto* f = std::get_if<FloatType>(&k))
        return f->bits == 32 || f->bits == 64;
    return false;
}

TypeId TypeTable::intern_length(std::uint64_t value)
{
    for (TypeId id = 0; id < types_.size(); ++id) {
        const auto* known = std::get_if<LengthType>(&types_[id].kind);
        if (known != nullptr && known->value == value)
            return id;
    }
    return push(LengthType{.value = value});
}

TypeId TypeTable::intern_tuple(std::vector<TypeId> elems)
{
    if (elems.empty())
        return void_id_;
    for (TypeId id = 0; id < types_.size(); ++id) {
        if (const auto* t = std::get_if<TupleType>(&types_[id].kind)) {
            if (t->elems == elems)
                return id;
        }
    }
    return push(TupleType{.elems = std::move(elems)});
}

TypeId TypeTable::intern_function(FunctionType fn)
{
    for (TypeId id = 0; id < types_.size(); ++id) {
        if (const auto* f = std::get_if<FunctionType>(&types_[id].kind)) {
            if (f->params == fn.params && f->ret == fn.ret &&
                f->allocates == fn.allocates &&
                f->is_suspending == fn.is_suspending) {
                return id;
            }
        }
    }
    return push(std::move(fn));
}

TypeId TypeTable::intern_struct(std::uint32_t struct_id, std::string name,
                                Origin origin)
{
    if (name == kStringName) {
        std::get<StructType>(types_[string_id_].kind).struct_id = struct_id;
        return string_id_;
    }
    for (TypeId id = 0; id < types_.size(); ++id) {
        if (const auto* s = std::get_if<StructType>(&types_[id].kind)) {
            if (s->struct_id == struct_id)
                return id;
        }
    }
    return push(StructType{.struct_id = struct_id,
                           .name = std::move(name),
                           .origin = std::move(origin)});
}

TypeId TypeTable::intern_enum(std::uint32_t enum_id, std::string name,
                              Origin origin)
{
    for (TypeId id = 0; id < types_.size(); ++id) {
        if (const auto* e = std::get_if<EnumType>(&types_[id].kind)) {
            if (e->enum_id == enum_id)
                return id;
        }
    }
    return push(EnumType{.enum_id = enum_id,
                         .name = std::move(name),
                         .origin = std::move(origin)});
}

TypeId TypeTable::intern_interface(std::uint32_t iface_id, std::string name,
                                   std::vector<TypeId> args, bool is_self)
{
    for (TypeId id = 0; id < types_.size(); ++id) {
        if (const auto* i = std::get_if<InterfaceType>(&types_[id].kind)) {
            if (i->iface_id == iface_id && i->args == args &&
                i->is_self == is_self)
                return id;
        }
    }
    return push(InterfaceType{.iface_id = iface_id,
                              .name = std::move(name),
                              .args = std::move(args),
                              .is_self = is_self});
}

TypeId TypeTable::intern_type_param(std::string name)
{
    for (TypeId id = 0; id < types_.size(); ++id) {
        if (const auto* tp = std::get_if<TypeParamType>(&types_[id].kind)) {
            if (tp->name == name)
                return id;
        }
    }
    return push(TypeParamType{.name = std::move(name)});
}

TypeId TypeTable::intern_task(TypeId result)
{
    for (TypeId id = 0; id < types_.size(); ++id) {
        if (const auto* t = std::get_if<TaskType>(&types_[id].kind)) {
            if (t->result == result)
                return id;
        }
    }
    return push(TaskType{.result = result});
}

TypeId TypeTable::intern_chan(TypeId elem)
{
    for (TypeId id = 0; id < types_.size(); ++id) {
        if (const auto* c = std::get_if<ChanType>(&types_[id].kind)) {
            if (c->elem == elem)
                return id;
        }
    }
    return push(ChanType{.elem = elem});
}

TypeId TypeTable::intern_union(std::vector<TypeId> members)
{
    std::vector<TypeId> dedup;
    dedup.reserve(members.size());
    for (TypeId m : members) {
        if (std::find(dedup.begin(), dedup.end(), m) == dedup.end())
            dedup.push_back(m);
    }
    for (TypeId id = 0; id < types_.size(); ++id) {
        if (const auto* u = std::get_if<UnionType>(&types_[id].kind)) {
            if (u->members == dedup)
                return id;
        }
    }
    return push(UnionType{.members = std::move(dedup)});
}

const Type& TypeTable::get(TypeId id) const noexcept
{
    if (id < types_.size())
        return types_[id];
    return types_[error_id_];
}

bool TypeTable::is_fixed_int(TypeId id) const noexcept
{
    const auto& k = get(id).kind;
    return std::holds_alternative<SignedIntType>(k) ||
           std::holds_alternative<UnsignedIntType>(k);
}

bool TypeTable::is_integer(TypeId id) const noexcept
{
    const auto& k = get(id).kind;
    return is_fixed_int(id) || std::holds_alternative<BigIntType>(k) ||
           std::holds_alternative<UntypedIntType>(k);
}

bool TypeTable::is_float(TypeId id) const noexcept
{
    const auto& k = get(id).kind;
    return std::holds_alternative<FloatType>(k) ||
           std::holds_alternative<BigFloatType>(k) ||
           std::holds_alternative<UntypedFloatType>(k);
}

bool TypeTable::is_numeric(TypeId id) const noexcept
{
    const auto& k = get(id).kind;
    return is_integer(id) || is_float(id) ||
           std::holds_alternative<BigRatType>(k);
}

std::string TypeTable::to_string(TypeId id) const
{
    // Known everywhere by this name, which nothing else can have.
    if (id == string_id_)
        return "String";
    return std::visit(
        [this](const auto& t) -> std::string {
            using T = std::decay_t<decltype(t)>;
            if constexpr (std::is_same_v<T, ErrorType>) return "<error>";
            else if constexpr (std::is_same_v<T, VoidType>) return "()";
            else if constexpr (std::is_same_v<T, NeverType>) return "never";
            else if constexpr (std::is_same_v<T, BoolType>) return "bool";
            else if constexpr (std::is_same_v<T, CharType>) return "char";
            else if constexpr (std::is_same_v<T, SignedIntType>)
                return t.is_size ? "isize" : support::format("i{}", t.bits);
            else if constexpr (std::is_same_v<T, UnsignedIntType>)
                return t.is_size ? "usize" : support::format("u{}", t.bits);
            else if constexpr (std::is_same_v<T, FloatType>)
                return support::format("f{}", t.bits);
            else if constexpr (std::is_same_v<T, StrType>) return "str";
            else if constexpr (std::is_same_v<T, BigIntType>) return "bigint";
            else if constexpr (std::is_same_v<T, BigRatType>) return "bigrat";
            else if constexpr (std::is_same_v<T, BigFloatType>) return "bigfloat";
            else if constexpr (std::is_same_v<T, UntypedIntType>) return "{int}";
            else if constexpr (std::is_same_v<T, UntypedFloatType>) return "{float}";
            else if constexpr (std::is_same_v<T, PointerType>) {
                std::string p = t.is_mut ? "*mut " : "*";
                if (t.is_region_fat) p += "region ";
                return p + to_string(t.pointee);
            } else if constexpr (std::is_same_v<T, RawPtrType>) {
                return "RawPtr";
            } else if constexpr (std::is_same_v<T, SliceType>) {
                return (t.is_mut ? "[]mut " : "[]") + to_string(t.elem);
            } else if constexpr (std::is_same_v<T, ArrayType>) {
                return support::format("[{}]{}",
                                       t.length_param != kInvalidTypeId
                                           ? to_string(t.length_param)
                                           : std::to_string(t.length),
                                       to_string(t.elem));
            } else if constexpr (std::is_same_v<T, SimdType>) {
                return support::format("Simd![{}, {}]", to_string(t.elem),
                                       t.lanes_param != kInvalidTypeId
                                           ? to_string(t.lanes_param)
                                           : std::to_string(t.lanes));
            } else if constexpr (std::is_same_v<T, LengthType>) {
                return std::to_string(t.value);
            } else if constexpr (std::is_same_v<T, TupleType>) {
                std::string out = "(";
                for (std::size_t i = 0; i < t.elems.size(); ++i) {
                    if (i > 0) out += ", ";
                    out += to_string(t.elems[i]);
                }
                out += ")";
                return out;
            } else if constexpr (std::is_same_v<T, FunctionType>) {
                std::string out = "fun(";
                for (std::size_t i = 0; i < t.params.size(); ++i) {
                    if (i > 0) out += ", ";
                    out += to_string(t.params[i]);
                }
                out += ")";
                if (t.ret != void_id_)
                    out += " -> " + to_string(t.ret);
                return out;
            } else if constexpr (std::is_same_v<T, StructType>)
                return nominal_name(t.name, t.origin);
            else if constexpr (std::is_same_v<T, EnumType>)
                return nominal_name(t.name, t.origin);
            else if constexpr (std::is_same_v<T, InterfaceType>)
                return t.args.empty() ? t.name
                                      : nominal_name(t.name, {t.name, t.args});
            else if constexpr (std::is_same_v<T, TypeParamType>) return t.name;
            else if constexpr (std::is_same_v<T, RegionType>) return "Region";
            else if constexpr (std::is_same_v<T, TaskType>)
                return support::format("Task![{}]", to_string(t.result));
            else if constexpr (std::is_same_v<T, ChanType>)
                return support::format("Chan![{}]", to_string(t.elem));
            else if constexpr (std::is_same_v<T, AnyType>)
                return "Any";
            else if constexpr (std::is_same_v<T, UnionType>) {
                std::string out = "Union![";
                for (std::size_t i = 0; i < t.members.size(); ++i) {
                    if (i > 0) out += ", ";
                    out += to_string(t.members[i]);
                }
                out += "]";
                return out;
            }
        },
        get(id).kind);
}

std::string TypeTable::nominal_name(const std::string& name,
                                    const Origin& origin) const
{
    if (origin.base.empty())
        return name;
    std::string out = origin.base + "![";
    for (std::size_t i = 0; i < origin.args.size(); ++i)
        out += (i == 0 ? "" : ", ") + to_string(origin.args[i]);
    return out + "]";
}

std::string TypeTable::to_code(TypeId id) const
{
    const auto in_path = [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
               (c >= '0' && c <= '9') || c == '_' || c == '.';
    };
    const std::string full = to_string(id);
    std::string out;
    for (std::size_t i = 0; i < full.size();) {
        std::size_t end = i;
        while (end < full.size() && in_path(full[end]))
            ++end;
        // A module is known by the last part of its path.
        std::string_view path = std::string_view(full).substr(i, end - i);
        if (const auto name = path.rfind('.');
            name != std::string_view::npos && name > 0) {
            if (const auto module = path.rfind('.', name - 1);
                module != std::string_view::npos)
                path.remove_prefix(module + 1);
        }
        if (path.starts_with("core.") && ast::is_prelude_name(path.substr(5)))
            path.remove_prefix(5);
        out += path;
        if (end < full.size())
            out += full[end];
        i = end + 1;
    }
    return out;
}

std::string written_name(const HirFunction& fn, const TypeTable& types)
{
    const std::string_view name = fn.name;
    const auto member = name.rfind('.');
    // A method of an instance: its owner is the type of `self`.
    if (member != std::string_view::npos &&
        name.substr(0, member).contains("__") && !fn.params.empty() &&
        fn.locals[fn.params[0]].name == "self") {
        TypeId owner = fn.locals[fn.params[0]].type;
        if (const auto* ptr = std::get_if<PointerType>(&types.get(owner).kind))
            owner = ptr->pointee;
        return types.to_string(owner) + std::string(name.substr(member));
    }
    // An instance of a generic function: the part after `__` names its
    // arguments, which the source does not write at the call.
    std::string out;
    for (std::size_t i = 0; i < name.size();) {
        const auto mark = name.find("__", i);
        if (mark == std::string_view::npos) {
            out += name.substr(i);
            break;
        }
        out += name.substr(i, mark - i);
        const auto next = name.find('.', mark);
        i = next == std::string_view::npos ? name.size() : next;
    }
    return out;
}

std::string TypeTable::mangle(std::string_view base,
                              const std::vector<TypeId>& args) const
{
    // Every other ASCII character becomes '_' and two hex digits, so a bare
    // "__" only separates arguments, and two lists of types never share a
    // name: `G![[](), []i64]` and `G![(), [][]i64]` would otherwise. Letters
    // beyond ASCII keep their UTF-8 bytes, which no escape starts with.
    static constexpr std::string_view kHex = "0123456789abcdef";
    std::string out(base);
    for (TypeId a : args) {
        out += "__";
        for (const char c : to_string(a)) {
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                (c >= '0' && c <= '9') || static_cast<unsigned char>(c) >= 0x80U) {
                out.push_back(c);
            } else {
                const auto byte = static_cast<unsigned char>(c);
                out.push_back('_');
                out.push_back(kHex[byte >> 4U]);
                out.push_back(kHex[byte & 0xFU]);
            }
        }
    }
    return out;
}

} // namespace slang::hir
