#ifndef TESTS_LEGACY_C_BRIDGE_H
#define TESTS_LEGACY_C_BRIDGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct Bigint LegacyBigint;

typedef struct LegacyDivModResult
{
    LegacyBigint* quotient;
    LegacyBigint* remainder;
} LegacyDivModResult;

LegacyBigint* legacy_bi_new(const char* number, unsigned int base,
                            ptrdiff_t* processed);
LegacyBigint* legacy_bi_from_int(int64_t n);
void legacy_bi_set_int(LegacyBigint* dest, int64_t n);
LegacyBigint* legacy_bi_dup(LegacyBigint* n);
void legacy_bi_delete(LegacyBigint* ptr);
char* legacy_bi_tostr(const LegacyBigint* n);
void legacy_free_str(char* s);

bool legacy_bi_iszero(const LegacyBigint* n);
bool legacy_bi_is_negative(const LegacyBigint* n);
int64_t legacy_bi_compare(LegacyBigint* a, LegacyBigint* b);
int64_t legacy_bi_compare_int(LegacyBigint* a, int64_t b);

LegacyBigint* legacy_bi_shift_l(LegacyBigint* n, int64_t c);
LegacyBigint* legacy_bi_shift_r(LegacyBigint* n, int64_t c);
LegacyBigint* legacy_bi_ishift_l(LegacyBigint* n, int64_t c);
LegacyBigint* legacy_bi_ishift_r(LegacyBigint* n, int64_t c);

LegacyBigint* legacy_bi_add(LegacyBigint* a, LegacyBigint* b);
LegacyBigint* legacy_bi_add_int(LegacyBigint* a, int64_t b);
LegacyBigint* legacy_bi_iadd(LegacyBigint* a, LegacyBigint* b);
LegacyBigint* legacy_bi_sub(LegacyBigint* a, LegacyBigint* b);
LegacyBigint* legacy_bi_sub_int(LegacyBigint* a, int64_t b);
LegacyBigint* legacy_bi_isub(LegacyBigint* a, LegacyBigint* b);
LegacyBigint* legacy_bi_mul(LegacyBigint* a, LegacyBigint* b);
LegacyBigint* legacy_bi_mul_int(LegacyBigint* a, int64_t b);
LegacyDivModResult legacy_bi_divmod(LegacyBigint* a, LegacyBigint* b);
LegacyBigint* legacy_bi_div(LegacyBigint* a, LegacyBigint* b);
LegacyBigint* legacy_bi_mod(LegacyBigint* a, LegacyBigint* b);
LegacyBigint* legacy_bi_pow(LegacyBigint* base, int64_t exp);

#ifdef __cplusplus
}
#endif

#endif // TESTS_LEGACY_C_BRIDGE_H
