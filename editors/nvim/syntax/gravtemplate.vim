" Vim syntax file for Apogee view templates (*.tpl.html): HTML with apogee-view's
" {{ }}, {!! !!}, {{-- --}}, @directives and <x-components :attr="expr">.
" The rules follow apogee-view's parser, as the TextMate grammar
" (editors/grammar/build.py) and editors/lsp/grav-template.js do: only its
" directives count (CSS's @media and Alpine's @click stay as they are), after a
" letter, digit or '.' only the closing ones do (me@example.com stays text), and
" {{ ends at the first }}.

if exists("b:current_syntax")
  finish
endif

runtime! syntax/html.vim
unlet! b:current_syntax
syn case match

" ── expressions ─────────────────────────────────────────────────────────────
" (most general first: a later match at the same column wins, and keywords win over matches)
syn match   gravTplVariable "\h\w*" contained
syn match   gravTplFunction "\h\w*\ze\s*(" contained
syn match   gravTplHelper   "\<\%(upper\|lower\|ucfirst\|title\|trim\|length\|count\|default\|e\|json\|join\|truncate\|nl2br\|slug\|plural\|number\|round\|abs\|min\|max\|range\|keys\|first\|last\|str\|date\|now\|route\|url\|asset\|old\|session\|csrf_token\|class\)\ze\s*(" contained
syn match   gravTplOperator "=>\|??\|==\|!=\|<=\|>=\|&&\|||\|[-+*/%~<>!?:=]" contained
syn match   gravTplFilterBar "|\@1<!||\@!" contained nextgroup=gravTplFilterName skipwhite
syn match   gravTplFilterName "\h\w*" contained
syn match   gravTplDot      "\." contained nextgroup=gravTplMethod,gravTplProperty skipwhite
syn match   gravTplProperty "\h\w*" contained
syn match   gravTplMethod   "\h\w*\ze\s*(" contained
syn match   gravTplNumber   "\<\d\+\%(\.\d\+\)\=\>" contained
syn keyword gravTplConstant true false null contained
syn keyword gravTplWordOp   and or not in as contained
syn keyword gravTplLoop     loop contained
syn match   gravTplStrEscape "\\." contained
syn region  gravTplString   start=+"+ skip=+\\.+ end=+"+ contained contains=gravTplStrEscape
syn region  gravTplString   start=+'+ skip=+\\.+ end=+'+ contained contains=gravTplStrEscape
syn region  gravTplParens   start="(" end=")" contained transparent contains=@gravTplExpr
syn cluster gravTplExpr contains=gravTplVariable,gravTplFunction,gravTplHelper,gravTplOperator,gravTplFilterBar,gravTplDot,gravTplNumber,gravTplConstant,gravTplWordOp,gravTplLoop,gravTplString,gravTplParens

" Where the template's own syntax does not apply: its comments, expressions and @verbatim.
syn cluster gravTplInside contains=gravTplEscape,gravTplDirective,gravTplControl,gravTplDelim,gravTplArgParen,gravTplComponentName,gravTplComment,gravTplVerbatim,gravTplEcho,gravTplRaw,gravTplArgs,gravTplBound,gravTplBoundName,gravTplComponent,gravTplFilterName,gravTplProperty,gravTplMethod,gravTplStrEscape,@gravTplExpr

" ── output and comments ─────────────────────────────────────────────────────────
syn region  gravTplEcho matchgroup=gravTplDelim start="{{" end="}}" keepend contains=@gravTplExpr containedin=ALLBUT,@gravTplInside
syn region  gravTplRaw  matchgroup=gravTplDelim start="{!!" end="!!}" keepend contains=@gravTplExpr containedin=ALLBUT,@gravTplInside
syn region  gravTplComment start="{{--" end="--}}" keepend containedin=ALLBUT,@gravTplInside
syn match   gravTplEscape "@@\|@{{" containedin=ALLBUT,@gravTplInside

" ── directives ──────────────────────────────────────────────────────────────
" @name, then (arguments), an expression, when there are any
syn region  gravTplArgs matchgroup=gravTplArgParen start=" *(" end=")" contained contains=@gravTplExpr
syn match   gravTplDirective "\%([[:alnum:].]\)\@1<!@\%(include\|includeIf\|includeWhen\|includeFirst\|each\|extends\|section\|yield\|push\|prepend\|stack\|csrf\|method\|json\|checked\|selected\|disabled\|readonly\|required\|class\|set\|overwrite\|append\)\w\@!" nextgroup=gravTplArgs containedin=ALLBUT,@gravTplInside
syn match   gravTplDirective "@\%(endsection\|endpush\|endprepend\|show\|stop\|parent\)\w\@!" nextgroup=gravTplArgs containedin=ALLBUT,@gravTplInside
syn match   gravTplControl "\%([[:alnum:].]\)\@1<!@\%(if\|unless\|isset\|foreach\|forelse\|switch\|auth\|guest\|env\|production\|error\|once\)\w\@!" nextgroup=gravTplArgs containedin=ALLBUT,@gravTplInside
syn match   gravTplControl "@\%(end\%(if\|unless\|isset\|empty\|foreach\|forelse\|switch\|auth\|guest\|env\|production\|error\|once\)\|elseif\|else\|empty\|case\|default\|break\)\w\@!" nextgroup=gravTplArgs containedin=ALLBUT,@gravTplInside
syn region  gravTplVerbatim matchgroup=gravTplDirective start="\%([[:alnum:].]\)\@1<!@verbatim\w\@!" end="@endverbatim\w\@!" keepend containedin=ALLBUT,@gravTplInside

" ── components: <x-alert type="info" :count="n + 1">, </x-alert>, <x-slot:title> ──
syn region  gravTplBound matchgroup=gravTplBoundName start=+\s\@1<=:\h[[:alnum:]_.:-]*\s*=\s*"+ end=+"+ contained contains=@gravTplExpr
syn region  gravTplBound matchgroup=gravTplBoundName start=+\s\@1<=:\h[[:alnum:]_.:-]*\s*=\s*'+ end=+'+ contained contains=@gravTplExpr
syn region  gravTplComponent matchgroup=gravTplComponentName start="</\=x-[[:alnum:]_.:-]\+" end="/\=>" contains=gravTplBound,htmlArg,htmlString,gravTplEcho,gravTplRaw,gravTplDirective,gravTplControl containedin=ALLBUT,@gravTplInside

syn sync fromstart

hi def link gravTplDelim         Special
hi def link gravTplComment       Comment
hi def link gravTplEscape        SpecialChar
hi def link gravTplControl       Conditional
hi def link gravTplDirective     PreProc
hi def link gravTplArgParen      Special
hi def link gravTplVerbatim      Normal
hi def link gravTplString        String
hi def link gravTplStrEscape     SpecialChar
hi def link gravTplNumber        Number
hi def link gravTplConstant      Constant
hi def link gravTplWordOp        Operator
hi def link gravTplLoop          Special
hi def link gravTplOperator      Operator
hi def link gravTplFilterBar     Operator
hi def link gravTplFilterName    Function
hi def link gravTplHelper        Function
hi def link gravTplFunction      Function
hi def link gravTplMethod        Function
hi def link gravTplProperty      Identifier
hi def link gravTplVariable      Identifier
hi def link gravTplDot           Operator
hi def link gravTplBoundName     Type
hi def link gravTplComponentName Statement

let b:current_syntax = "gravtemplate"
