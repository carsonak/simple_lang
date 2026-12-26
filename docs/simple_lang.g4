parser grammar simple_lang;

options {
    tokenVocab = simple_lang_lexer;
}

// ============================================================================
// simple_lang ANTLR4 Parser Specification
// Designed for unambiguous LL(1) / Pratt parsing without backtracking.
// Lexer rules live in docs/simple_lang_lexer.g4.
// ============================================================================

program
    : (importDecl | fitsDecl | topItem)* EOF
    ;

importDecl
    : 'import' modulePath ('as' ident)? ';'
    ;

modulePath
    : ident ('.' ident)*
    ;

topItem
    : directive* 'op' ident genericParams? '.' operatorSymbol '(' methodParams? ')' ('->' typeRef)? block
    | intrinsicFunDecl
    | directive* 'pub'? (funDecl | externFunDecl | structDecl | enumDecl | interfaceDecl | typeAlias | constDecl)
    ;

directive
    : '@' '[' ident ('(' (STRING_LITERAL | ident) ')')? ']'
    ;

intrinsicFunDecl
    : directive* '@' '[' 'intrinsic' ('(' (STRING_LITERAL | ident) ')')? ']' directive* 'pub'? 'fun' ident genericParams? '(' paramList? ')' ('->' typeRef)? ';'
    ;

externFunDecl
    : 'extern' STRING_LITERAL 'fun' ident '(' externParamList? ')' ('->' typeRef)? ';'
    ;

externParamList
    : requiredParam (',' requiredParam)* (',' '...')? ','?
    ;

genericParams
    : '![' genericParam (',' genericParam)* ','? ']'
    ;

genericParam
    : ident (':' typeBound ('+' typeBound)*)?
    ;

typeBound
    : typeRef
    ;

funDecl
    : 'fun' ident genericParams? '(' paramList? ')' ('->' typeRef)? block
    | 'fun' ident genericParams? ('.' methodName genericParams?)+ '(' methodParams? ')' ('->' typeRef)? block
    ;

// In a struct, an enum, or a `fits` block (`wait` is allowed as a method name).
methodDecl
    : 'fun' methodName genericParams? '(' methodParams? ')' ('->' typeRef)? block
    ;

methodName
    : ident
    | 'wait'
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

interfaceParams
    : receiver (',' interfaceParamList?)?
    | interfaceParamList
    ;

receiver
    : 'self' ':' ('*' 'mut'? 'Self' | 'move'? 'Self')
    ;

paramList
    : requiredParam (',' requiredParam)* (',' defaultParam)* (',' variadicParam)? ','?
    | defaultParam (',' defaultParam)* (',' variadicParam)? ','?
    | variadicParam ','?
    ;

interfaceParamList
    : requiredParam (',' requiredParam)* (',' variadicParam)? ','?
    | variadicParam ','?
    ;

noDefaultParamList
    : requiredParam (',' requiredParam)* ','?
    ;

requiredParam
    : 'move'? ident ':' typeRef
    ;

defaultParam
    : 'move'? ident ':' typeRef '=' expr
    ;

variadicParam
    : '...' 'move'? ident ':' typeRef
    ;

structDecl
    : 'packed'? 'struct' ident genericParams? '{' structMember* '}'
    ;

structMember
    : directive* 'pub'? ident ':' typeRef ';'
    | method
    ;

method
    : directive* 'pub'? methodDecl
    | directive* 'op' operatorSymbol genericParams? '(' methodParams? ')' ('->' typeRef)? block
    ;

enumDecl
    : 'enum' ident genericParams? '{' (enumVariant (',' enumVariant)* ','?)? method* '}'
    ;

enumVariant
    : ident ('(' (typeRef (',' typeRef)* ','?)? ')')?
    ;

interfaceDecl
    : 'interface' ident genericParams? '{' interfaceMethod* '}'
    ;

interfaceMethod
    : 'fun' methodName genericParams? '(' interfaceParams? ')' ('->' typeRef)? ';'
    ;

// Says that a type fits an interface, and holds the methods that make it fit
fitsDecl
    : 'fits' typeRef 'for' ident genericParams? '{' (directive* methodDecl)* '}'
    ;

typeAlias
    : 'type' ident genericParams? '=' typeRef ';'
    ;

constDecl
    : 'const' ident (':' typeRef)? '=' expr ';'
    ;

// ============================================================================
// Types
// ============================================================================

typeRef
    : ('*' | '**') 'mut'? typeRef
    | '[' ']' 'mut'? typeRef
    | '[' expr ']' typeRef
    | '(' (typeRef (',' typeRef)* ','?)? ')'
    | directive* 'fun' '(' (typeRef (',' typeRef)* ','?)? ')' ('->' typeRef)?
    | qualifiedType
    ;

qualifiedType
    : (ident | 'Self') ('.' ident)* genericArgs?
    ;

genericArgs
    : '![' genericArg (',' genericArg)* ','? ']'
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
    : labelPrefix (forStmt | block | (ifExpr | matchExpr | regionBlock) ';'?)
    ;

labelPrefix
    : ':' ident
    ;

stmt
    : varDecl
    | localFunDecl
    | labeledStmt
    | forStmt
    | block
    | 'return' expr? ';'
    | 'break' labelPrefix? expr? ';'
    | 'continue' labelPrefix? ';'
    | 'yield' ';'
    | 'yield' labelPrefix? expr ';'
    | channelSendStmt
    | assignStmt
    | (ifExpr | matchExpr | selectExpr | regionBlock) ';'?
    | expr ';'
    ;

localFunDecl
    : 'fun' ident ('[' captureList? ']')? '(' noDefaultParamList? ')' ('->' typeRef)? block
    ;

varDecl
    : ('const' | 'var') ident ':' typeRef ('=' expr)? ';'
    | ('const' | 'var') ident '=' expr ';'
    | ('const' | 'var') '(' ident (',' ident)* ','? ')' '=' expr ';'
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
    : ident '<-' '(' expr '..' expr ')' '.' 'by' '(' expr ')'
    | ident '<-' expr ('..' expr)?
    | ident ',' ident '<-' expr
    | varDecl expr? ';' loopStep?
    | loopStep ';' expr? ';' loopStep?
    | expr
    ;

loopStep
    : expr assignOp expr
    | expr
    ;

regionBlock
    : 'region' (ident ('(' ('cap' | 'from') ':' expr ')')?)? block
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

// Right-associative exponentiation; a leading sign (`-a ** b`) requires parentheses (P0020).
powExpr
    : noSignCastExpr ('**' powExpr)?
    | signUnaryExpr ('as' typeRef)*
    ;

noSignCastExpr
    : noSignUnaryExpr ('as' typeRef)*
    ;

signUnaryExpr
    : ('-' | '+' | '~') unaryExpr
    ;

noSignUnaryExpr
    : ('not' | 'cor' | 'wait' | 'move' | '<-') unaryExpr
    | postfixExpr
    ;

unaryExpr
    : signUnaryExpr
    | noSignUnaryExpr
    ;

postfixExpr
    : primaryExpr postfixOp*
    ;

postfixOp
    : '(' argList? ')'
    | '@' '(' callOption (',' callOption)* ','? ')' '(' argList? ')'
    | '[' expr ']'
    | '[' expr? '..' expr? ']'
    | '.' '*'
    | '.' '&' 'mut'?
    | '.' (ident | 'wait' | INT_LITERAL | TUPLE_CHAIN) genericArgs?
    | structLiteralSuffix
    | '?'
    ;

callOption
    : (ident | 'region') ':' expr
    ;

argList
    : argument (',' argument)* ','?
    ;

argument
    : '...' expr
    | expr
    | ident ':' expr
    ;

primaryExpr
    : INT_LITERAL
    | TUPLE_CHAIN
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
    | regionBlock
    | labeledExpr
    | anonStructLiteral
    | arrayLiteral
    | ident genericArgs?
    | '(' (expr (',' expr)* ','?)? ')'
    | block
    ;

labeledExpr
    : labelPrefix (ifExpr | matchExpr | regionBlock | block)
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
    : ident ':' expr
    ;

arrayLiteral
    : '[' (expr (',' expr)* ','?)? ']'
    | '[' expr ';' expr ']'
    ;

closureExpr
    : 'fun' ('[' captureList? ']')? '(' noDefaultParamList? ')' ('->' typeRef)? block
    ;

captureList
    : captureItem (',' captureItem)* ','?
    ;

captureItem
    : 'move' captureName
    | captureName ('.' '&' 'mut'?)?
    ;

captureName
    : ident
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
    : 'match' expr '{' matchArm* lastMatchArm? '}'
    ;

matchArm
    : pattern '=>' block ','?
    | pattern '=>' expr ','
    ;

lastMatchArm
    : pattern '=>' expr
    ;

selectExpr
    : 'select' '{' selectArm* '}'
    ;

selectArm
    : 'const' ident (',' ident)? '<-' expr block ','?
    | expr '<-' expr block ','?
    | '_' block ','?
    ;

pattern
    : ident ':' typeRef
    | '_'
    | '-'? INT_LITERAL
    | CHAR_LITERAL
    | STRING_LITERAL
    | RAW_STRING_LITERAL
    | 'true' | 'false'
    | ident ('.' ident)* ('(' (pattern (',' pattern)* ','?)? ')')?
    ;

// Contextual tokens remain valid identifiers everywhere outside their dedicated grammar positions.
ident
    : IDENT
    | '_'
    | 'extern'
    | 'select'
    | 'cap'
    | 'from'
    | 'by'
    | 'hash'
    | 'borrow'
    | 'deref'
    | 'deref_mut'
    | 'iter'
    | 'iter_move'
    | 'intrinsic'
    ;
