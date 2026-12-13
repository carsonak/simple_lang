#ifndef TESTS_LEGACY_C_BRIDGE_H
#define TESTS_LEGACY_C_BRIDGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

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

typedef struct LegacyReader LegacyReader;

LegacyReader* legacy_reader_from_memory(const char* text, size_t len);
void legacy_reader_close(LegacyReader* r);
int legacy_reader_peekc(LegacyReader* r);
int legacy_reader_getc(LegacyReader* r);
char* legacy_reader_getline(LegacyReader* r);
size_t legacy_reader_line(const LegacyReader* r);
size_t legacy_reader_column(const LegacyReader* r);
const char* legacy_reader_prompt(const LegacyReader* r);

typedef struct LegacyTokenData
{
    int id;
    size_t line;
    size_t column;
    char* lexeme;
} LegacyTokenData;

bool legacy_lex_line(LegacyReader* r, LegacyTokenData** out_tokens,
                     size_t* out_count);
void legacy_free_tokens(LegacyTokenData* tokens, size_t count);

#ifdef __cplusplus
}
#endif

#endif // TESTS_LEGACY_C_BRIDGE_H
