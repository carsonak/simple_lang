grammar SimpleLang;

// ============================================================================
// simple_lang ANTLR4 Grammar Specification
// Designed for unambiguous LL(1) / Pratt parsing without backtracking.
// ============================================================================

program
    : importDecl* (topItem | fitsDecl)* EOF
    ;

importDecl
    : 'import' modulePath ('as' IDENT)? ';'
    ;

modulePath
    : IDENT ('.' IDENT)*
    ;

topItem
    : directive* 'op' IDENT genericParams? '.' operatorSymbol '(' methodParams? ')' ('->' typeRef)? block
    | directive* 'pub'? (funDecl | externFunDecl | structDecl | enumDecl | interfaceDecl | typeAlias | constDecl)
    ;

directive
    : '@' '[' IDENT ('(' (STRING_LITERAL | IDENT) ')')? ']'
    ;

externFunDecl
    : 'extern' STRING_LITERAL 'fun' IDENT '(' (paramList | param (',' param)* ',' '...' ','?)? ')' ('->' typeRef)? ';'
    ;

genericParams
    : SYM_GENERIC_L genericParam (',' genericParam)* ','? ']'
    ;

genericParam
    : IDENT (':' typeBound ('+' typeBound)*)?
    ;

typeBound
    : qualifiedType
    ;

funDecl
    : 'fun' IDENT genericParams? '(' paramList? ')' ('->' typeRef)? block
    | 'fun' IDENT genericParams? '.' IDENT genericParams? '(' methodParams? ')' ('->' typeRef)? block
    ;

// In a struct or an enum
methodDecl
    : 'fun' IDENT genericParams? '(' methodParams? ')' ('->' typeRef)? block
    ;

// What a type can define with `op`, not every operator there is: those are in `cmpExpr` and
// the rules after it. `!=` works for a type with `==`, and `<`, `<=`, `>`, `>=` for one with `<=>`.
operatorSymbol
    : 'hash' | 'borrow' | 'deref' | 'deref_mut' | 'iter' | 'iter_move'    // Ordinary names elsewhere
    | '[' ']' 'mut'? | '[' '..' ']' 'mut'?
    | '==' | '<=>' | '+' | '-' | '*' | '/' | '%' | '&' | '|' | '^' | '<<' | '>>' | '~'
    | '+=' | '-=' | '*=' | '/=' | '%=' | '&=' | '|=' | '^=' | '<<=' | '>>='
    ;

methodParams
    : receiver (',' paramList?)?
    | paramList
    ;

receiver
    : 'self' ':' ('*' 'mut'? 'Self' | 'move'? 'Self')
    ;

paramList
    : param (',' param)* ','?
    ;

param
    : 'move'? IDENT ':' typeRef ('=' expr)?
    ;

structDecl
    : 'packed'? 'struct' IDENT genericParams? '{' structMember* '}'
    ;

structMember
    : directive* 'pub'? IDENT ':' typeRef ';'
    | method
    ;

method
    : directive* 'pub'? methodDecl
    | directive* 'op' operatorSymbol '(' methodParams? ')' ('->' typeRef)? block
    ;

enumDecl
    : 'enum' IDENT genericParams? '{' enumVariant (',' enumVariant)* ','? method* '}'
    ;

enumVariant
    : IDENT ('(' typeRef (',' typeRef)* ','? ')')?
    ;

interfaceDecl
    : 'interface' IDENT genericParams? '{' interfaceMethod* '}'
    ;

interfaceMethod
    : 'fun' IDENT '(' methodParams? ')' ('->' typeRef)? ';'
    ;

// Says that a type fits an interface, and holds the methods that make it fit
fitsDecl
    : 'fits' typeRef 'for' IDENT genericParams? '{' (directive* funDecl)* '}'
    ;

typeAlias
    : 'type' IDENT genericParams? '=' typeRef ';'
    ;

constDecl
    : 'const' IDENT (':' typeRef)? '=' expr ';'
    ;

// ============================================================================
// Types
// ============================================================================

typeRef
    : '*' 'mut'? typeRef
    | '[' ']' 'mut'? typeRef
    | '[' expr ']' typeRef
    | '(' (typeRef (',' typeRef)* ','?)? ')'
    | directive* 'fun' '(' (typeRef (',' typeRef)* ','?)? ')' ('->' typeRef)?
    | qualifiedType
    ;

qualifiedType
    : IDENT ('.' IDENT)* genericArgs?
    ;

genericArgs
    : SYM_GENERIC_L genericArg (',' genericArg)* ','? ']'
    ;

genericArg
    : typeRef
    | INT_LITERAL    // The length of an array
    ;

// ============================================================================
// Statements & Blocks (with-style Drop on {}, no `defer` keyword)
// ============================================================================

block
    : '{' stmt* '}'
    ;

labeledStmt
    : labelPrefix (forStmt | ifExpr | matchExpr | regionBlock | block)
    ;

labelPrefix
    : ':' IDENT
    ;

stmt
    : varDecl
    | labeledStmt
    | forStmt
    | regionBlock
    | 'return' expr? ';'
    | 'break' labelPrefix? expr? ';'
    | 'continue' labelPrefix? ';'
    | 'yield' labelPrefix? expr ';'
    | channelSendStmt
    | assignStmt
    | expr ';'
    ;

varDecl
    : ('const' | 'var') IDENT ':' typeRef ('=' expr)? ';'
    | ('const' | 'var') IDENT '=' expr ';'
    | ('const' | 'var') '(' IDENT (',' IDENT)+ ','? ')' '=' expr ';'
    ;

channelSendStmt
    : expr '<-' expr ';'
    ;

assignStmt
    : expr assignOp expr ';'
    ;

assignOp
    : '=' | '+=' | '-=' | '*=' | '/=' | '%=' | '**='
    | '&=' | '|=' | '^=' | '<<=' | '>>='
    ;

forStmt
    : 'for' forClause? block ('then' block)? ('finally' block)?
    ;

forClause
    : IDENT (',' IDENT)? '<-' expr ('..' expr)?
    | varDecl expr? ';' ((expr assignOp expr) | expr)?
    | expr ';' expr? ';' ((expr assignOp expr) | expr)?
    | expr
    ;

regionBlock
    : 'region' (IDENT ('(' ('cap' | 'from') ':' expr ')')?)? block
    ;

// ============================================================================
// Expressions (Precedence-Ordered)
// ============================================================================

expr
    : orExpr
    ;

orExpr
    : andExpr ('or' andExpr)*
    ;

andExpr
    : cmpExpr ('and' cmpExpr)*
    ;

cmpExpr
    : bitOrExpr (('==' | '!=' | '<' | '<=' | '>' | '>=' | '<=>') bitOrExpr | 'fits' typeRef)*
    ;

bitOrExpr
    : bitXorExpr ('|' bitXorExpr)*
    ;

bitXorExpr
    : bitAndExpr ('^' bitAndExpr)*
    ;

bitAndExpr
    : shiftExpr ('&' shiftExpr)*
    ;

shiftExpr
    : addExpr (('<<' | '>>') addExpr)*
    ;

addExpr
    : mulExpr (('+' | '-') mulExpr)*
    ;

mulExpr
    : powExpr (('*' | '/' | '%') powExpr)*
    ;

// Right-associative exponentiation
powExpr
    : castExpr ('**' powExpr)?
    ;

castExpr
    : unaryExpr ('as' typeRef)*
    ;

unaryExpr
    : ('-' | '+' | '~' | 'not' | 'cor' | 'wait' | 'move' | '<-') unaryExpr
    | postfixExpr
    ;

postfixExpr
    : primaryExpr postfixOp*
    ;

postfixOp
    : '(' argList? ')'
    | '@(' callOption (',' callOption)* ','? ')' '(' argList? ')'
    | '[' expr ']'
    | '[' expr? '..' expr? ']'
    | '.' '*'
    | '.' '&' 'mut'?
    | '.' (IDENT | INT_LITERAL) genericArgs?
    | '?'
    ;

callOption
    : IDENT ':' expr
    ;

argList
    : argument (',' argument)* ','?
    ;

argument
    : expr
    | IDENT ':' expr
    ;

primaryExpr
    : INT_LITERAL
    | FLOAT_LITERAL
    | CHAR_LITERAL
    | STRING_LITERAL
    | RAW_STRING_LITERAL
    | BYTE_STRING_LITERAL
    | formatStringExpr
    | 'true'
    | 'false'
    | 'Self'
    | 'self'
    | closureExpr
    | ifExpr
    | matchExpr
    | selectExpr
    | anonStructLiteral
    | arrayLiteral
    | IDENT genericArgs? structLiteralSuffix?
    | '(' (expr (',' expr)* ','?)? ')'
    | block
    ;

formatStringExpr
    : FSTRING_START (FSTRING_TEXT | FSTRING_EXPR_START expr FSTRING_FORMAT_SPEC? FSTRING_EXPR_END)* FSTRING_END
    ;

structLiteralSuffix
    : '.{' (fieldInit (',' fieldInit)* ','?)? '}'
    ;

anonStructLiteral
    : '.{' (fieldInit (',' fieldInit)* ','?)? '}'
    ;

fieldInit
    : IDENT ':' expr
    ;

arrayLiteral
    : '[' (expr (',' expr)* ','?)? ']'
    | '[' expr ';' expr ']'
    ;

closureExpr
    : 'fun' '[' captureList? ']' '(' paramList? ')' ('->' typeRef)? block
    ;

captureList
    : captureItem (',' captureItem)* ','?
    ;

captureItem
    : 'move' captureName
    | captureName ('.&' 'mut'?)?
    ;

captureName
    : IDENT
    | 'self'
    ;

ifBranchCond
    : ('const' | 'var') pattern '=' expr
    | expr
    ;

ifExpr
    : 'if' ifBranchCond block ('else' 'if' ifBranchCond block)* ('else' block)?
    ;

matchExpr
    : 'match' expr '{' matchArm* '}'
    ;

matchArm
    : pattern '=>' (block | expr ',')
    ;

selectExpr
    : 'select' '{' selectArm* '}'
    ;

selectArm
    : 'const' IDENT (',' IDENT)? '<-' expr block
    | expr '<-' expr block
    | '_' block
    ;

pattern
    : '_'
    | INT_LITERAL
    | CHAR_LITERAL
    | STRING_LITERAL
    | 'true' | 'false'
    | IDENT ':' typeRef
    | IDENT ('.' IDENT)* ('(' pattern (',' pattern)* ')')?
    ;

// ============================================================================
// Lexer Rules
// ============================================================================

SYM_GENERIC_L : '![' ;
SYM_DOT_LBRACE : '.{' ;
OP_LEFT_ARROW : '<-' ;

// Untyped arbitrary-precision integer literals (coerced by context; no `n` suffix)
INT_LITERAL
    : '0' [bB] [01] ('_'? [01])*
    | '0' [oO] [0-7] ('_'? [0-7])*
    | '0' [xX] [0-9a-fA-F] ('_'? [0-9a-fA-F])*
    | '0' [zZ] [0-9A-Za-z] ('_'? [0-9A-Za-z])*
    | [0-9] ('_'? [0-9])*
    ;

FLOAT_LITERAL
    : [0-9] ('_'? [0-9])* '.' [0-9] ('_'? [0-9])* ([eE] [+-]? [0-9] ('_'? [0-9])*)?
    | [0-9] ('_'? [0-9])* [eE] [+-]? [0-9] ('_'? [0-9])*
    ;

CHAR_LITERAL
    : '\'' ( ~['\\\r\n] | '\\' (['"\\ntr0] | 'x' [0-9a-fA-F][0-9a-fA-F] | 'u{' [0-9a-fA-F]+ '}') ) '\''
    ;

STRING_LITERAL
    : '"' ( ~["\\\r\n] | '\\' (["'\\ntr0] | 'x' [0-9a-fA-F][0-9a-fA-F] | 'u{' [0-9a-fA-F]+ '}') )* '"'
    ;

// Bytes, of type `[]u8`; unlike a string they need not be UTF-8.
BYTE_STRING_LITERAL
    : 'b' STRING_LITERAL
    ;

// Note: The hand-written lexer supports arbitrary matching N >= 0 '#' delimiters (r"...", r#"..."#, r##"..."##, etc.).
RAW_STRING_LITERAL
    : 'r"' ~["]* '"'
    | 'r#"' .*? '"#'
    ;

// Format string tokens are produced by the stateful brace-nesting lexer mode:
// FSTRING_START (`f"`), FSTRING_TEXT, FSTRING_EXPR_START (`{`),
// FSTRING_FORMAT_SPEC (`:...`), FSTRING_EXPR_END (`}`), FSTRING_END (`"`).
FSTRING_START : 'f"' ;
FSTRING_TEXT : ~["{}]+ ;
FSTRING_EXPR_START : '{' ;
FSTRING_FORMAT_SPEC : ':' ~[}]+ ;
FSTRING_EXPR_END : '}' ;
FSTRING_END : '"' ;

IDENT
    : [a-zA-Z_] [a-zA-Z0-9_]*
    ;

DOC_COMMENT_LINE
    : '///' (~'/' ~[\r\n]*)?
    ;

LINE_COMMENT
    : '//' ~[\r\n]* -> skip
    ;

// Nested block comments (`/** ... */` preserved as doc comments)
BLOCK_COMMENT
    : '/*' ( BLOCK_COMMENT | . )*? '*/' -> skip
    ;

WS
    : [ \t\r\n]+ -> skip
    ;
