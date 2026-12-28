" Vim syntax file for the Grav language (.grav)
" Maintainer: generated for the Grav compiler (gravc)

if exists("b:current_syntax")
  finish
endif

" Comments
syn keyword gravTodo contained TODO FIXME XXX NOTE
syn match   gravLineComment "//.*$" contains=gravTodo
syn region  gravBlockComment start="/\*" end="\*/" contains=gravTodo

" Operators, and capitalized names as types: defined first, so that every later,
" more specific match starting at the same column wins over them.
syn match gravOperator "[-+*/%<>=!&|^~?:.]"
syn match gravTypeName "\<\u\w*\>"

" Declaration / structure keywords
" `fn` is followed by its name, even a keyword one (fn in, fn match): nextgroup
" items are tried before `syn keyword` at the next position.
syn keyword gravKeyword fn nextgroup=gravFuncName skipwhite
syn match   gravFuncName "\%(operator\>\)\@!\h\w*" contained
syn keyword gravKeyword class struct enum type typedef interface abstract namespace
syn keyword gravKeyword constructor extends implements uses new return import export from use test bench
syn keyword gravKeyword trait destructor operator final
syn keyword gravStorage  let const static readonly public private protected weak
syn keyword gravKeyword async await

" Control flow
syn keyword gravConditional if else switch case default match
syn keyword gravRepeat     while for do in step
syn keyword gravStatement  break continue defer yield
" `arena { ... }` (contextual: `arena` stays usable as a name)
syn match   gravStatement  /\<arena\ze\s*{/
syn keyword gravException  try catch finally throw
syn keyword gravOperatorKw as is

" Built-in types: the core set plus the widened numeric / binary types. These are
" only types in type position (resolved by the parser), so they are matched, not
" reserved — but highlighting them as types reads well.
syn keyword gravType int float bool string void binary
syn keyword gravType long int64 int32 int16 int8 signed
syn keyword gravType uint unsigned uint64 ulong uint32 uint16 uint8 byte
syn keyword gravType double float64 float32 any auto Self

" Constants
syn keyword gravBoolean true false
syn keyword gravConstant null self this super
syn keyword gravConstant NaN Infinity

" Built-in functions
syn keyword gravBuiltin print println typename nameof isInstance reflect str input argc argv len
syn keyword gravBuiltin free panic assert assertEq exit cwd env sizeof

" Numbers: 42, 1_000_000, 0xff_ff, 0b1010, 2.5, 1e9, 2.5e-3
syn match gravNumber "\<\d\%(_\=\d\)*\>"
syn match gravNumber "\<0[xX]\x\%(_\=\x\)*\>"
syn match gravNumber "\<0[bB][01]\%(_\=[01]\)*\>"
syn match gravNumber "\<0[oO]\o\%(_\=\o\)*\>"
syn match gravFloat  "\<\d\%(_\=\d\)*\.\d\+\%([eE][-+]\=\d\+\)\=\>"
syn match gravFloat  "\<\d\%(_\=\d\)*[eE][-+]\=\d\+\>"

" Strings with ${...} interpolation. The interpolated expression highlights its
" own numbers / booleans / builtins / types / operators, calls and nested strings.
syn cluster gravInterpInner contains=gravNumber,gravFloat,gravBoolean,gravConstant,gravBuiltin,gravType,gravOperator,gravString,gravChar,gravFuncCall,gravMethodCall,gravField
syn match  gravFormatSpec ":\%([<>^]\=+\=0\=\d*\%(\.\d\+\)\=[dfexXobs%]\=\)\ze}" contained   " ${x:.2f}
syn region gravInterp matchgroup=gravInterpDelim start="\${" end="}" contained contains=@gravInterpInner,gravFormatSpec
syn region gravString start=+"+ skip=+\\"+ end=+"+ contains=gravInterp,gravEscape
" """...""" (multi-line) and r"..." / r"""...""" (raw: nothing inside is special).
" Of regions starting at one spot the last defined wins, so the longer openers come later.
syn region gravString start=+"""+ end=+"""+ contains=gravInterp,gravEscape
syn region gravString start=+\<r"+ end=+"+
syn region gravString start=+\<r"""+ end=+"""+
syn match  gravEscape "\\\%([ntr0e\\\"'$]\|x\x\x\|u{\x\+}\)" contained
" 'a', '\n': a character literal (its code point).
syn match  gravChar "'\%(\\\%([ntr0e\\\"'$]\|x\x\x\|u{\x\+}\)\|[^'\\]\)'"

" Inline C escape hatch: %{ ... %} — highlight the body with the real C syntax.
syn include @gravCSyntax syntax/c.vim
if exists("b:current_syntax")
  unlet b:current_syntax
endif
syn region gravCBlock matchgroup=gravCBlockDelim start="%{" end="%}" keepend contains=@gravCSyntax

" Decorators
syn match gravDecorator "@\w\+\%(\.\w\+\)*"

" Semantic matches. `syn keyword` always wins at its own position, so names
" after a keyword are matched with a look-behind (the match starts at the name).
" Among matches starting at the same column, the one defined last wins.
syn match gravFuncCall    "\<\w\+\ze\s*\%(::<[^>]*>\)\=\s*("     " foo( / foo::<int>(
" A member after "." or "->": the access is matched first and names its member
" as the next group, which then wins over `syn keyword` (req.string, Rule.in).
" (lower-case members only: Enum.Member and CONSTANTS keep their own rules)
syn match gravMemberDot   "\%([^.?]\)\@<=\%(\.\|->\)\ze\l" nextgroup=gravMemberName,gravMemberCall
syn match gravMemberName  "\l\w*" contained
syn match gravMemberCall  "\l\w*\ze\s*\%(::<[^>]*>\)\=\s*(" contained
syn match gravEnumMember  "\%(\<\u\w*\.\)\@<=\u\w*\>"            " Enum.Member
syn match gravTypeRef     "\%(\<\%(new\|extends\|implements\|as\|is\)\s\+\)\@<=\%(\w\+\.\)*\u\w*"
syn match gravTypeRef     "\%(\%(^\|[^:]\):\s*\)\@<=\%(\w\+\.\)*\u\w*"   " x: Type
syn match gravTypeRef     "\%(->\s*\)\@<=\%(\w\+\.\)*\u\w*"              " -> Type
syn match gravTypeRef     "\%([<,]\s*\)\@<=\u\w*\ze\s*[<>,\[*]"           " Array<Type>, Map<K, V>
syn match gravTypeParam   "\%(\<\%(class\|struct\|enum\|interface\|trait\|type\|fn\)\s\+\w\+\s*<\s*\%(\w\+\s*\%(:\s*\w\+\s*\)\=,\s*\)*\)\@<=\u\w*"
syn match gravField       "\<static\s\+const\s\+\zs\w\+\ze\s*:[^:]"   " static const MAX: int
syn match gravField       "\%(\<\%(public\|private\|protected\|static\|readonly\|weak\)\)\@<=\s\+\zs\%(\%(static\|readonly\|weak\|fn\|get\|set\)\>\)\@!\w\+\ze\s*:[^:]"   " public type: T
syn match gravFuncDef     "\%(\<fn\s\+operator\s*\)\@<=\S\{1,3}\ze\s*("    " fn operator==
syn match gravAccessor    "\%(\.\)\@<!\<\%(get\|set\)\ze\s\+\h\w*\s*("   " get name( / set name(
syn match gravFuncDef     "\%(\<\%(get\|set\)\s\+\)\@<=\h\w*\ze\s*("    " get name( / set name(
syn match gravTypeDef     "\%(\<\%(class\|struct\|enum\|interface\|trait\|type\)\s\+\)\@<=\w\+"
syn match gravNamespace   "\%(\<\%(namespace\|use\)\s\+\)\@<=\w\+\%(\%(\.\|::\)\w\+\)*"
syn match gravNamespace   +\%(\<import\s\+"[^"]*"\s\+as\s\+\)\@<=\w\++
syn match gravEnumMember  "\%(\<case\s\+\%(\w\+\.\)*\)\@<=\u\w*\ze\s*[(:,]"   " case Circle(r):, case Shape.Square(s):
" An enum's variants: a capitalized name opening a line, or after `{` or `,`,
" followed by its payload, a comma, `}` or the end of the line (enum Color { Red, Green }).
syn match gravEnumMember  "\%(^\s*\|[{,]\s*\)\@<=\u\w*\ze\s*\%([(,}=]\|//\|$\)"
syn match gravTypeRef     "\%(\<implements\>[^{]*\)\@<=\<\u\w*"         " implements A, B<T>
syn match gravImportPath  +\%(\<\%(import\|from\)\s*\)\@<="[^"]*"+
syn match gravTestName    +\%(^\s*\%(test\|bench\)\s\+\)\@<="[^"]*"+
syn match gravLabel       "^\s*\zs\w\+\ze\s*:\s*\%(for\|while\|do\)\>"      " outer: for (...)
syn match gravLabel       "\%(\<\%(break\|continue\)\s\+\)\@<=\w\+"        " break outer
syn match gravNamedArg    "\%([(,]\s*\)\@<=\w\+\ze\s*:[^:]"                " f(name: value)
syn match gravSpread      "\.\.\."                                         " f(...xs)

hi def link gravLineComment   Comment
hi def link gravBlockComment  Comment
hi def link gravTodo          Todo
hi def link gravKeyword       Keyword
hi def link gravStorage       StorageClass
hi def link gravAccessor      Keyword
hi def link gravConditional   Conditional
hi def link gravRepeat        Repeat
hi def link gravStatement     Statement
hi def link gravException     Exception
hi def link gravOperatorKw    Operator
hi def link gravType          Type
hi def link gravBoolean       Boolean
hi def link gravConstant      Constant
hi def link gravBuiltin       Function
hi def link gravNumber        Number
hi def link gravFloat         Float
hi def link gravString        String
hi def link gravChar          Character
hi def link gravEscape        SpecialChar
hi def link gravInterp        Special
hi def link gravInterpDelim   SpecialChar
hi def link gravFormatSpec    SpecialChar
hi def link gravLabel         Label
hi def link gravNamedArg      Identifier
hi def link gravSpread        Operator
hi def link gravCBlock        PreProc
hi def link gravCBlockDelim   Special
hi def link gravDecorator     PreProc
hi def link gravOperator      Operator
hi def link gravFuncDef       Function
hi def link gravFuncName      Function
hi def link gravMemberCall    Function
hi def link gravMemberName    Identifier
hi def link gravFuncCall      Function
hi def link gravMethodCall    Function
hi def link gravTypeDef       Structure
hi def link gravTypeRef       Type
hi def link gravTypeName      Type
hi def link gravField         Identifier
hi def link gravEnumMember    Constant
hi def link gravImportPath    Include
hi def link gravNamespace     Identifier
hi def link gravTypeParam     Type
hi def link gravTestName      Title

let b:current_syntax = "grav"
