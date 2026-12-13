#include "legacy_c_bridge.h"

#include "Bigint.h"
#include "bigint_types.h"
#include "xalloc.h"

#include "../src/Bigint/internals/_bi_internals.h"

LegacyBigint* legacy_bi_new(const char* number, unsigned int base,
                            ptrdiff_t* processed)
{
    len_ty p = 0;
    Bigint* res = bi_new(number, (radix_ty)base, processed ? &p : NULL);

    if (processed)
        *processed = p;

    return res;
}

LegacyBigint* legacy_bi_from_int(int64_t n) { return int_to_new_bi(n); }

void legacy_bi_set_int(LegacyBigint* dest, int64_t n) { int_to_bi(dest, n); }

LegacyBigint* legacy_bi_dup(LegacyBigint* n) { return bi_dup(n); }

void legacy_bi_delete(LegacyBigint* ptr) { bi_delete(ptr); }

char* legacy_bi_tostr(const LegacyBigint* n) { return bi_tostr(n); }

void legacy_free_str(char* s) { xfree(s); }

bool legacy_bi_iszero(const LegacyBigint* n) { return bi_iszero(n); }

bool legacy_bi_is_negative(const LegacyBigint* n)
{
    return n ? n->is_negative : false;
}

int64_t legacy_bi_compare(LegacyBigint* a, LegacyBigint* b)
{
    return (int64_t)bi_compare(a, b);
}

int64_t legacy_bi_compare_int(LegacyBigint* a, int64_t b)
{
    return (int64_t)bi_compare_int(a, b);
}

LegacyBigint* legacy_bi_shift_l(LegacyBigint* n, int64_t c)
{
    return bi_shift_l(n, c);
}

LegacyBigint* legacy_bi_shift_r(LegacyBigint* n, int64_t c)
{
    return bi_shift_r(n, c);
}

LegacyBigint* legacy_bi_ishift_l(LegacyBigint* n, int64_t c)
{
    return bi_ishift_l(n, c);
}

LegacyBigint* legacy_bi_ishift_r(LegacyBigint* n, int64_t c)
{
    return bi_ishift_r(n, c);
}

LegacyBigint* legacy_bi_add(LegacyBigint* a, LegacyBigint* b)
{
    return bi_add(a, b);
}

LegacyBigint* legacy_bi_add_int(LegacyBigint* a, int64_t b)
{
    return bi_add_int(a, b);
}

LegacyBigint* legacy_bi_iadd(LegacyBigint* a, LegacyBigint* b)
{
    return bi_iadd(a, b);
}

LegacyBigint* legacy_bi_sub(LegacyBigint* a, LegacyBigint* b)
{
    return bi_subtract(a, b);
}

LegacyBigint* legacy_bi_sub_int(LegacyBigint* a, int64_t b)
{
    return bi_subtract_int(a, b);
}

LegacyBigint* legacy_bi_isub(LegacyBigint* a, LegacyBigint* b)
{
    return bi_isubtract(a, b);
}

LegacyBigint* legacy_bi_mul(LegacyBigint* a, LegacyBigint* b)
{
    return bi_multiply(a, b);
}

LegacyBigint* legacy_bi_mul_int(LegacyBigint* a, int64_t b)
{
    return bi_multiply_int(a, b);
}

LegacyDivModResult legacy_bi_divmod(LegacyBigint* a, LegacyBigint* b)
{
    bi_divmod_res r = bi_divmod(a, b);
    LegacyDivModResult out = {r.quotient, r.remainder};
    return out;
}

LegacyBigint* legacy_bi_div(LegacyBigint* a, LegacyBigint* b)
{
    return bi_divide(a, b);
}

LegacyBigint* legacy_bi_mod(LegacyBigint* a, LegacyBigint* b)
{
    return bi_modulo(a, b);
}

LegacyBigint* legacy_bi_pow(LegacyBigint* base, int64_t exp)
{
    return bi_power(base, exp);
}
