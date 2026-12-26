# Errors

Every mistake that the compiler or a running program reports has a code. `slangc explain S0041` prints its page: what it means, what usually causes it, and how to fix it. A code keeps its meaning for ever.

## Characters and words

| Code | Means |
| --- | --- |
| [L0001](L0001.md) | block comment without an end |
| [L0002](L0002.md) | malformed number |
| [L0003](L0003.md) | unknown or malformed escape sequence |
| [L0004](L0004.md) | string without an end |
| [L0005](L0005.md) | '!' on its own |
| [L0006](L0006.md) | character that starts no token |
| [L0007](L0007.md) | raw string without an end |
| [L0008](L0008.md) | malformed character literal |
| [L0009](L0009.md) | '}' without '{' in a format string |
| [L0010](L0010.md) | format specifier without an end |
| [L0011](L0011.md) | name not in Unicode normal form C |

## Syntax

| Code | Means |
| --- | --- |
| [P0001](P0001.md) | a different token was expected |
| [P0002](P0002.md) | token that starts no declaration |
| [P0003](P0003.md) | token that cannot stand in a struct body |
| [P0004](P0004.md) | a type was expected |
| [P0005](P0005.md) | label in front of something that takes none |
| [P0006](P0006.md) | unknown option of a 'region' block |
| [P0007](P0007.md) | a pattern was expected |
| [P0008](P0008.md) | label in front of an expression that takes none |
| [P0009](P0009.md) | an expression was expected |
| [P0012](P0012.md) | malformed format specifier |
| [P0013](P0013.md) | misplaced 'self' |
| [P0014](P0014.md) | parameter without a default after one that has one |
| [P0015](P0015.md) | capture that is not a variable |
| [P0016](P0016.md) | default of a function that gets every argument |
| [P0017](P0017.md) | '...' that cannot stand here |
| [P0018](P0018.md) | operator that a type cannot define |
| [P0019](P0019.md) | program nested too deeply |
| [P0020](P0020.md) | sign in front of a power |

## Modules

| Code | Means |
| --- | --- |
| [M0001](M0001.md) | imported module not found |
| [M0002](M0002.md) | modules that import each other |

## Names, types, and ownership

| Code | Means |
| --- | --- |
| [S0001](S0001.md) | name declared twice |
| [S0002](S0002.md) | constant or type alias defined by itself |
| [S0003](S0003.md) | value not known at compile time |
| [S0004](S0004.md) | number too large for its type |
| [S0005](S0005.md) | change of an immutable value |
| [S0006](S0006.md) | unknown name |
| [S0007](S0007.md) | invalid array length |
| [S0008](S0008.md) | bound not met |
| [S0009](S0009.md) | wrong number of type arguments |
| [S0010](S0010.md) | mismatched types |
| [S0011](S0011.md) | jump without a target |
| [S0012](S0012.md) | use of a moved value |
| [S0013](S0013.md) | operation that the type does not support |
| [S0015](S0015.md) | 'drop()' of a value without a destructor |
| [S0016](S0016.md) | wrong number of arguments |
| [S0017](S0017.md) | wrong fields in a struct literal |
| [S0018](S0018.md) | '?' that cannot return the failure |
| [S0020](S0020.md) | type without a zero value |
| [S0021](S0021.md) | type of infinite size |
| [S0022](S0022.md) | type arguments that cannot be inferred |
| [S0023](S0023.md) | missing 'move' |
| [S0024](S0024.md) | move out of a borrowed place |
| [S0025](S0025.md) | copy of a value that can only be moved |
| [S0026](S0026.md) | destructor called as a method |
| [S0027](S0027.md) | pattern that does not fit the value |
| [S0028](S0028.md) | operator that the type does not define |
| [S0029](S0029.md) | destructor on an enum |
| [S0030](S0030.md) | unknown field or method |
| [S0031](S0031.md) | type that cannot be written as JSON |
| [S0032](S0032.md) | path that ends without a value |
| [S0033](S0033.md) | 'match' with a missing or unreachable arm |
| [S0034](S0034.md) | impossible conversion |
| [S0036](S0036.md) | missing or unsupported 'main' |
| [S0037](S0037.md) | value that nothing uses |
| [S0038](S0038.md) | raw memory outside '@[unsafe]' |
| [S0039](S0039.md) | region used outside its block |
| [S0040](S0040.md) | 'str' literal that is not UTF-8 |
| [S0041](S0041.md) | reference outlives its target |
| [S0042](S0042.md) | target changed while a reference is in use |
| [S0043](S0043.md) | value shared between coroutines |
| [S0044](S0044.md) | destructor that could see a destroyed value |
| [S0045](S0045.md) | misplaced or malformed test |
| [S0046](S0046.md) | 'new' called by its name |
| [S0047](S0047.md) | name that is not a value |
| [S0048](S0048.md) | yielded value that nothing uses |
| [S0049](S0049.md) | method that cannot stand outside its type |
| [S0050](S0050.md) | unknown or repeated call option |
| [S0051](S0051.md) | use of a name that is private to its module |
| [S0052](S0052.md) | mark that does not fit the type |
| [S0053](S0053.md) | field type that a packed struct cannot hold |
| [S0054](S0054.md) | reference to a field of a packed struct |
| [S0055](S0055.md) | 'drop', 'fmt' or 'repr' with other parameters |
| [S0056](S0056.md) | argument name that does not fit |
| [S0058](S0058.md) | format specifier that does not fit the type |
| [S0059](S0059.md) | default that uses a later parameter |
| [S0060](S0060.md) | operator method with a wrong signature |
| [S0061](S0061.md) | comparison beside 'op borrow' |
| [S0062](S0062.md) | interface used as the type of a value |
| [S0063](S0063.md) | interface that cannot be a value |
| [S0064](S0064.md) | range with a step of zero |
| [S0065](S0065.md) | struct in an extern signature without '@[layout(C)]' |
| [S0066](S0066.md) | pointer that only reads made into one that writes |
| [S0067](S0067.md) | value that cannot be passed to another language |
| [S0068](S0068.md) | comparison or hash that waits |

## Warnings

| Code | Means |
| --- | --- |
| [W0001](W0001.md) | variable that is never used |
| [W0002](W0002.md) | import that is never used |
| [W0003](W0003.md) | code that never runs |
| [W0004](W0004.md) | condition that is always the same |
| [W0005](W0005.md) | name in the wrong case |
| [W0006](W0006.md) | function, method or type that is never used |
| [W0007](W0007.md) | constant that is never used |
| [W0008](W0008.md) | parameter that is never used |
| [W0009](W0009.md) | name that mixes scripts |
| [W0010](W0010.md) | function that calls itself without end |
| [W0011](W0011.md) | loop whose condition never changes |

## Programs that were stopped

| Code | Means |
| --- | --- |
| [RT0000](RT0000.md) | fault in the compiler or its runtime |
| [RT0001](RT0001.md) | division by zero |
| [RT0002](RT0002.md) | reference into a region that was reset |
| [RT0003](RT0003.md) | out of memory |
| [RT0005](RT0005.md) | shift amount or exponent out of range |
| [RT0006](RT0006.md) | number without a result in its type |
| [RT0007](RT0007.md) | send on a closed channel |
| [RT0009](RT0009.md) | missing value |
| [RT0010](RT0010.md) | index out of range |
| [RT0011](RT0011.md) | slice bounds out of range |
| [RT0012](RT0012.md) | bytes that are not UTF-8 |
| [RT0013](RT0013.md) | RefCell lent in conflict |
| [RT0014](RT0014.md) | 'panic' called |
| [RT0015](RT0015.md) | assertion failed |
| [RT0016](RT0016.md) | integer overflow |
| [RT0017](RT0017.md) | stack overflow |
| [RT0018](RT0018.md) | output that cannot be written |
| [RT0019](RT0019.md) | key that is not there |
| [RT0020](RT0020.md) | text cut inside a character |
| [RT0021](RT0021.md) | number that is no character |
| [RT0022](RT0022.md) | range with a step of zero |
| [RT0023](RT0023.md) | lock taken twice by one coroutine |
| [RT0024](RT0024.md) | wait group counted below zero |
| [RT0025](RT0025.md) | channel with a negative capacity |
| [RT0026](RT0026.md) | coroutines that wait forever |
| [RT0027](RT0027.md) | coroutines left waiting at the end of a test |
| [RT0028](RT0028.md) | locks taken in different orders |
