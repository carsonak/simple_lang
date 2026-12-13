grammar SimpleLang;

// ============================================================================
// simple_lang ANTLR4 Grammar Specification
// Designed for unambiguous LL(1) / Pratt parsing without backtracking.
// ============================================================================

program
    : importDecl* topItem* EOF
    ;

importDecl
    : 'import' modulePath ('as' IDENT)? ';'
    ;

modulePath
    : IDENT ('.' IDENT)*
    ;

topItem
    : 'pub'? (funDecl | structDecl | enumDecl | interfaceDecl | typeAlias | constDecl)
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
    ;

paramList
    : param (',' param)* ','?
    ;

param
    : 'move'? IDENT ':' typeRef
    | 'self' ':' ('*' 'mut'? 'Self' | 'move'? 'Self')
    ;

structDecl
    : 'packed'? 'struct' IDENT genericParams? '{' structMember* '}'
    ;

structMember
    : 'pub'? IDENT ':' typeRef ';'
    | 'pub'? funDecl
    ;

enumDecl
    : 'enum' IDENT genericParams? '{' enumVariant (',' enumVariant)* ','? '}'
    ;

enumVariant
    : IDENT ('(' typeRef (',' typeRef)* ','? ')')?
    ;

interfaceDecl
    : 'interface' IDENT genericParams? '{' interfaceMethod* '}'
    ;

interfaceMethod
    : 'fun' IDENT '(' paramList? ')' ('->' typeRef)? ';'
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
    | '[' ']' typeRef
    | '[' expr ']' typeRef
    | 'fun' '(' (typeRef (',' typeRef)* ','?)? ')' ('->' typeRef)?
    | qualifiedType
    ;

qualifiedType
    : IDENT ('.' IDENT)* genericArgs?
    ;

genericArgs
    : SYM_GENERIC_L typeRef (',' typeRef)* ','? ']'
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
    | assignStmt
    | expr ';'
    ;

varDecl
    : ('let' | 'var') IDENT (':' typeRef)? '=' expr ';'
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
    : IDENT 'in' expr
    | varDecl expr? ';' expr?
    | expr ';' expr? ';' expr?
    | expr
    ;

regionBlock
    : 'region' (IDENT ('(' 'capacity' ':' expr ')')?)? block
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
    : bitOrExpr (('==' | '!=' | '<' | '<=' | '>' | '>=') bitOrExpr)*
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
    : ('-' | '+' | '~' | 'not' | 'cor' | 'wait' | 'move') unaryExpr
    | postfixExpr
    ;

postfixExpr
    : primaryExpr postfixOp*
    ;

postfixOp
    : '(' argList? ')'
    | '@(' callOption (',' callOption)* ','? ')' '(' argList? ')'
    | '[' expr ']'
    | '.' '*'
    | '.' '&' 'mut'?
    | '.' IDENT genericArgs?
    | '?'
    ;

callOption
    : IDENT ':' expr
    ;

argList
    : expr (',' expr)* ','?
    ;

primaryExpr
    : INT_LITERAL
    | FLOAT_LITERAL
    | STRING_LITERAL
    | FORMAT_STRING_HOOK
    | 'true'
    | 'false'
    | 'Self'
    | 'self'
    | closureExpr
    | ifExpr
    | matchExpr
    | anonStructLiteral
    | arrayLiteral
    | IDENT genericArgs? structLiteralSuffix?
    | '(' expr ')'
    | block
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
    ;

closureExpr
    : 'fun' '[' captureList? ']' '(' paramList? ')' ('->' typeRef)? block
    ;

captureList
    : captureItem (',' captureItem)* ','?
    ;

captureItem
    : 'move'? IDENT
    ;

ifExpr
    : 'if' expr block ('elif' expr block)* ('else' block)?
    ;

matchExpr
    : 'match' expr '{' matchArm* '}'
    ;

matchArm
    : pattern '=>' (block | expr ',')
    ;

pattern
    : '_'
    | INT_LITERAL
    | STRING_LITERAL
    | 'true' | 'false'
    | IDENT ('.' IDENT)? ('(' pattern (',' pattern)* ')')?
    ;

// ============================================================================
// Lexer Rules
// ============================================================================

SYM_GENERIC_L : '![' ;

// Future format string prefix reserved lexically (`f"..."`)
FORMAT_STRING_HOOK : 'f"' ( ~["\\\r\n] | '\\' . )* '"' ;

INT_LITERAL
    : '0' [bB] [01] ('_'? [01])* 'n'?
    | '0' [oO] [0-7] ('_'? [0-7])* 'n'?
    | '0' [xX] [0-9a-fA-F] ('_'? [0-9a-fA-F])* 'n'?
    | '0' [zZ] [0-9A-Za-z] ('_'? [0-9A-Za-z])* 'n'?
    | [0-9] ('_'? [0-9])* 'n'?
    ;

FLOAT_LITERAL
    : [0-9] ('_'? [0-9])* '.' [0-9] ('_'? [0-9])* ([eE] [+-]? [0-9] ('_'? [0-9])*)?
    ;

STRING_LITERAL
    : '"' ( ~["\\\r\n] | '\\' ["\\ntr0] )* '"'
    ;

IDENT
    : [a-zA-Z_] [a-zA-Z0-9_]*
    ;

LINE_COMMENT
    : '//' ~[\r\n]* -> skip
    ;

// Nested block comments support future doc-comments (/** */) & directives
BLOCK_COMMENT
    : '/*' ( BLOCK_COMMENT | . )*? '*/' -> skip
    ;

WS
    : [ \t\r\n]+ -> skip
    ;
