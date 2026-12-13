#define _POSIX_C_SOURCE 200809L

#include "legacy_c_bridge.h"

#include <string.h>

#include "Bigint.h"
#include "bigint_types.h"
#include "lexer.h"
#include "macros.h"
#include "reader.h"
#include "tokens_Deque.h"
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

struct LegacyReader
{
    reader inner;
    FILE* stream;
    char* backing;
};

LegacyReader* legacy_reader_from_memory(const char* text, size_t len)
{
    LegacyReader* lr = xcalloc(1, sizeof(*lr));
    if (!lr)
        return NULL;

    /* fmemopen handles empty length cleanly via fallback buffer */
    if (len == 0)
    {
        lr->stream = tmpfile();
    }
    else
    {
        lr->backing = xmalloc(len);
        if (!lr->backing)
        {
            xfree(lr);
            return NULL;
        }
        memcpy(lr->backing, text, len);
        lr->stream = fmemopen(lr->backing, len, "r");
    }

    if (!lr->stream)
    {
        xfree(lr->backing);
        xfree(lr);
        return NULL;
    }

    lr->inner = (reader){
        .stream = lr->stream, .line = 1, .column = 0, .prompt = PROMPT_NORMAL
    };
    return lr;
}

void legacy_reader_close(LegacyReader* r)
{
    if (!r)
        return;
    if (r->stream)
        fclose(r->stream);
    xfree(r->backing);
    xfree(r);
}

int legacy_reader_peekc(LegacyReader* r)
{
    if (!r)
        return EOF;
    return (int)reader_peekc(&r->inner);
}

int legacy_reader_getc(LegacyReader* r)
{
    if (!r)
        return EOF;
    return (int)reader_getc(&r->inner);
}

char* legacy_reader_getline(LegacyReader* r)
{
    if (!r)
        return NULL;

    String* s = reader_getline(&r->inner);
    if (!s)
        return NULL;

    char* copy = xmalloc((size_t)s->len + 1);
    if (copy)
    {
        if (s->len > 0)
            memcpy(copy, s->s, (size_t)s->len);
        copy[s->len] = '\0';
    }
    string_delete(s);
    return copy;
}

size_t legacy_reader_line(const LegacyReader* r)
{
    return r ? (size_t)r->inner.line : 0;
}

size_t legacy_reader_column(const LegacyReader* r)
{
    return r ? (size_t)r->inner.column : 0;
}

const char* legacy_reader_prompt(const LegacyReader* r)
{
    return r ? r->inner.prompt : NULL;
}

static void free_tok_entry(lexer_token tok)
{
    string_delete(tok.str);
}

bool legacy_lex_line(LegacyReader* r, LegacyTokenData** out_tokens,
                     size_t* out_count)
{
    if (!r || !out_tokens || !out_count)
        return false;

    *out_tokens = NULL;
    *out_count = 0;

    Deque_tok dq = {0};
    if (!lex_line(&dq, &r->inner))
    {
        dq_tok_clear(&dq, free_tok_entry);
        return false;
    }

    const size_t n = dq.len > 0 ? (size_t)dq.len : 0;
    if (n == 0)
        return true;

    LegacyTokenData* arr = xcalloc(n, sizeof(*arr));
    if (!arr)
    {
        dq_tok_clear(&dq, free_tok_entry);
        return false;
    }

    for (size_t i = 0; i < n; ++i)
    {
        lexer_token tok = dq_tok_pop_head(&dq);
        arr[i].id = (int)tok.id;
        arr[i].line = (size_t)tok.line;
        arr[i].column = (size_t)tok.column;
        if (tok.str)
        {
            arr[i].lexeme = xmalloc((size_t)tok.str->len + 1);
            if (arr[i].lexeme)
            {
                if (tok.str->len > 0)
                    memcpy(arr[i].lexeme, tok.str->s, (size_t)tok.str->len);
                arr[i].lexeme[tok.str->len] = '\0';
            }
            string_delete(tok.str);
        }
    }

    *out_tokens = arr;
    *out_count = n;
    return true;
}

void legacy_free_tokens(LegacyTokenData* tokens, size_t count)
{
    if (!tokens)
        return;
    for (size_t i = 0; i < count; ++i)
        xfree(tokens[i].lexeme);
    xfree(tokens);
}
