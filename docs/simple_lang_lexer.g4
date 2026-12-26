lexer grammar simple_lang_lexer;

// ============================================================================
// simple_lang ANTLR4 Lexer Specification
// Mirrors lib/lexer/ (keywords, literals, Unicode XID identifiers, and
// delimiter-balanced format-string interpolation).
// ============================================================================

@members {
    private final java.util.ArrayDeque<Integer> fstringDepths = new java.util.ArrayDeque<>();

    private void startFString() {
        fstringDepths.push(-1);
    }

    private void endFString() {
        if (!fstringDepths.isEmpty()) {
            fstringDepths.pop();
        }
    }

    private void enterFStringExpr() {
        if (!fstringDepths.isEmpty()) {
            fstringDepths.pop();
            fstringDepths.push(0);
        }
    }

    private void leaveFStringExpr() {
        if (!fstringDepths.isEmpty()) {
            fstringDepths.pop();
            fstringDepths.push(-1);
        }
    }

    private boolean atFStringExprTop() {
        return !fstringDepths.isEmpty() && fstringDepths.peek() == 0;
    }

    private void openDelim() {
        if (!fstringDepths.isEmpty() && fstringDepths.peek() >= 0) {
            fstringDepths.push(fstringDepths.pop() + 1);
        }
    }

    private void closeDelim() {
        if (!fstringDepths.isEmpty() && fstringDepths.peek() > 0) {
            fstringDepths.push(fstringDepths.pop() - 1);
        }
    }
}

// Reserved keywords (35, matching kKeywords in lib/lexer/lexer.cpp)
KW_SELF_TYPE : 'Self' ;
KW_AND       : 'and' ;
KW_AS        : 'as' ;
KW_BREAK     : 'break' ;
KW_CONST     : 'const' ;
KW_CONTINUE  : 'continue' ;
KW_COR       : 'cor' ;
KW_ELSE      : 'else' ;
KW_ENUM      : 'enum' ;
KW_FALSE     : 'false' ;
KW_FINALLY   : 'finally' ;
KW_FITS      : 'fits' ;
KW_FOR       : 'for' ;
KW_FUN       : 'fun' ;
KW_IF        : 'if' ;
KW_IMPORT    : 'import' ;
KW_INTERFACE : 'interface' ;
KW_MATCH     : 'match' ;
KW_MOVE      : 'move' ;
KW_MUT       : 'mut' ;
KW_NOT       : 'not' ;
KW_OP        : 'op' ;
KW_OR        : 'or' ;
KW_PACKED    : 'packed' ;
KW_PUB       : 'pub' ;
KW_REGION    : 'region' ;
KW_RETURN    : 'return' ;
KW_SELF      : 'self' ;
KW_STRUCT    : 'struct' ;
KW_THEN      : 'then' ;
KW_TRUE      : 'true' ;
KW_TYPE      : 'type' ;
KW_VAR       : 'var' ;
KW_WAIT      : 'wait' ;
KW_YIELD     : 'yield' ;

// Contextual words: ordinary identifiers everywhere outside their dedicated grammar positions.
CTX_UNDERSCORE : '_' ;
CTX_EXTERN     : 'extern' ;
CTX_SELECT     : 'select' ;
CTX_CAP        : 'cap' ;
CTX_FROM       : 'from' ;
CTX_BY         : 'by' ;
CTX_HASH       : 'hash' ;
CTX_BORROW     : 'borrow' ;
CTX_DEREF      : 'deref' ;
CTX_DEREF_MUT  : 'deref_mut' ;
CTX_ITER       : 'iter' ;
CTX_ITER_MOVE  : 'iter_move' ;
CTX_INTRINSIC  : 'intrinsic' ;

// Format strings, byte strings, and raw strings (checked before IDENT so f"/b"/r" win).
FSTRING_START       : 'f"' { startFString(); } -> pushMode(FSTRING) ;
BYTE_STRING_LITERAL : 'b"' ( ESCAPE_SEQ | ~["\\\r\n] )* '"' ;
// Hand-written lexer supports arbitrary N >= 0 '#' delimiters; 0..4 covers all practical nesting.
RAW_STRING_LITERAL
    : 'r"' ~["]* '"'
    | 'r#"' .*? '"#'
    | 'r##"' .*? '"##'
    | 'r###"' .*? '"###'
    | 'r####"' .*? '"####'
    ;

// Delimiters and multi-character operators (longest match first)
SYM_GENERIC_L : '![' { openDelim(); } ;
SYM_DOT_LBRACE : '.{' { openDelim(); } ;
OP_DOTDOTDOT  : '...' ;
OP_DOTDOT     : '..' ;
OP_SPACESHIP  : '<=>' ;
ASSIGN_POW    : '**=' ;
ASSIGN_SHL    : '<<=' ;
ASSIGN_SHR    : '>>=' ;
OP_POW        : '**' ;
OP_SHL        : '<<' ;
OP_SHR        : '>>' ;
OP_LEFT_ARROW : '<-' ;
SYM_ARROW     : '->' ;
SYM_FAT_ARROW : '=>' ;
OP_EQ         : '==' ;
OP_NE         : '!=' ;
OP_LE         : '<=' ;
OP_GE         : '>=' ;
ASSIGN_ADD    : '+=' ;
ASSIGN_SUB    : '-=' ;
ASSIGN_MUL    : '*=' ;
ASSIGN_DIV    : '/=' ;
ASSIGN_MOD    : '%=' ;
ASSIGN_BIT_AND : '&=' ;
ASSIGN_BIT_OR  : '|=' ;
ASSIGN_BIT_XOR : '^=' ;

LPAREN   : '(' { openDelim(); } ;
RPAREN   : ')' { closeDelim(); } ;
LBRACKET : '[' { openDelim(); } ;
RBRACKET : ']' { closeDelim(); } ;
LBRACE   : '{' { openDelim(); } ;
FSTRING_EXPR_END : { atFStringExprTop() }? '}' { leaveFStringExpr(); } -> popMode ;
RBRACE   : '}' { closeDelim(); } ;
FSTRING_FORMAT_SPEC
    : { atFStringExprTop() }? ':' ( ( ~[}"\r\n] [<>^] | [<>^] )? [+\- ]? '#'? '0'? [0-9]* ( '.' [0-9]+ )? [dxXbozfeEgsrp]? )
    ;
COLON    : ':' ;

OP_ADD      : '+' ;
OP_SUB      : '-' ;
OP_MUL      : '*' ;
OP_DIV      : '/' ;
OP_MOD      : '%' ;
OP_BIT_AND  : '&' ;
OP_BIT_OR   : '|' ;
OP_BIT_XOR  : '^' ;
OP_BIT_NOT  : '~' ;
ASSIGN      : '=' ;
OP_LT       : '<' ;
OP_GT       : '>' ;
OP_ACCESS   : '.' ;
OP_TRY      : '?' ;
SYM_AT      : '@' ;
SYM_COMMA   : ',' ;
SYM_SEMI    : ';' ;

// Literals
// Pure `digits.digits` (no underscores/exponent) serves both as a float literal and as chained
// tuple field indices (`t.0.1`), while `1.0e1` or `1_0.5` is strictly FLOAT_LITERAL.
TUPLE_CHAIN
    : [0-9]+ '.' [0-9]+
    ;

FLOAT_LITERAL
    : [0-9] ('_'? [0-9])* '.' [0-9] ('_'? [0-9])* ([eE] [+-]? [0-9] ('_'? [0-9])*)?
    | [0-9] ('_'? [0-9])* [eE] [+-]? [0-9] ('_'? [0-9])*
    ;

// Untyped arbitrary-precision integer literals (coerced by context; no `n` suffix)
INT_LITERAL
    : '0' [bB] [01] ('_'? [01])*
    | '0' [oO] [0-7] ('_'? [0-7])*
    | '0' [xX] [0-9a-fA-F] ('_'? [0-9a-fA-F])*
    | '0' [zZ] [0-9A-Za-z] ('_'? [0-9A-Za-z])*
    | [0-9] ('_'? [0-9])*
    ;

CHAR_LITERAL
    : '\'' ( ESCAPE_SEQ | ~['\\\r\n] ) '\''
    ;

STRING_LITERAL
    : '"' ( ESCAPE_SEQ | ~["\\\r\n] )* '"'
    ;

fragment ESCAPE_SEQ
    : '\\' ( ["'\\ntr0] | 'x' [0-9a-fA-F] [0-9a-fA-F] | 'u{' [0-9a-fA-F]+ '}' )
    ;

// Unicode XID identifiers (matching lib/lexer/unicode.cpp)
IDENT
    : [\p{XID_Start}_] [\p{XID_Continue}]*
    ;

// Comments and whitespace
DOC_COMMENT_LINE
    : '///' (~'/' ~[\r\n]*)? -> skip
    ;

LINE_COMMENT
    : '//' ~[\r\n]* -> skip
    ;

// Nested block comments (`/** ... */` preserved as doc comments by the hand-written lexer)
BLOCK_COMMENT
    : '/*' ( BLOCK_COMMENT | . )*? '*/' -> skip
    ;

WS
    : [ \t\r\n\u000B\f]+ -> skip
    ;

// ============================================================================
// Format String Lexer Mode
// ============================================================================

mode FSTRING;

FSTRING_END
    : '"' { endFString(); } -> popMode
    ;

FSTRING_EXPR_START
    : '{' { enterFStringExpr(); } -> pushMode(DEFAULT_MODE)
    ;

FSTRING_TEXT
    : ( '{{' | '}}' | ESCAPE_SEQ | ~["{}\\\r\n] )+
    ;
