#!/usr/bin/env python3
"""Generates the Grav TextMate grammar (grav.tmLanguage.json) and copies it to
the editors that use it (VS Code, JetBrains). Run: python3 editors/grammar/build.py"""
import json, os

HERE = os.path.dirname(os.path.abspath(__file__))
ID = r"[A-Za-z_][A-Za-z0-9_]*"
PRIM = r"(?:int|long|uint|byte|float|float32|double|bool|string|void|binary|any|auto|int8|int16|int32|int64|uint8|uint16|uint32|uint64|Self)"

def type_patterns():
    return [
        {"include": "#comments"},
        {"match": r"\bfn\b", "name": "storage.type.function.grav"},
        {"match": r"\b" + PRIM + r"\b", "name": "storage.type.primitive.grav"},
        {"match": r"\b(" + ID + r")(?=\s*\.)", "name": "entity.name.namespace.grav"},
        {"match": r"\b" + ID + r"\b", "name": "entity.name.type.grav"},
        {"match": r"->", "name": "punctuation.separator.return.grav"},
        {"match": r"[<>]", "name": "punctuation.definition.generic.grav"},
        {"match": r"[\[\]*?]", "name": "keyword.operator.type.grav"},
        {"match": r"\d+", "name": "constant.numeric.grav"},
        {"match": r"[(),:.]", "name": "punctuation.separator.grav"},
    ]

repo = {
    "comments": {"patterns": [
        {"name": "comment.line.double-slash.grav", "begin": r"//", "end": r"$",
         "patterns": [{"match": r"\b(TODO|FIXME|NOTE|XXX|HACK)\b", "name": "keyword.other.todo.grav"}]},
        {"name": "comment.block.grav", "begin": r"/\*", "end": r"\*/"},
    ]},
    "inline-c": {
        "comment": "Inline C escape hatch %{ ... %}, highlighted with the C grammar.",
        "name": "meta.embedded.block.c.grav", "begin": r"%\{", "end": r"%\}",
        "beginCaptures": {"0": {"name": "punctuation.section.embedded.begin.grav"}},
        "endCaptures": {"0": {"name": "punctuation.section.embedded.end.grav"}},
        "patterns": [{"include": "source.c"}],
    },
    "strings": {"patterns": [
        {"comment": "r\"\"\"...\"\"\"  and r\"...\": raw, nothing inside is special",
         "name": "string.quoted.raw.triple.grav", "begin": r'\br"""', "end": r'"""'},
        {"name": "string.quoted.raw.grav", "begin": r'\br"', "end": r'"'},
        {"comment": "\"\"\"...\"\"\": multi-line, with escapes and ${...}",
         "name": "string.quoted.triple.grav", "begin": r'"""', "end": r'"""',
         "patterns": [{"include": "#string-content"}]},
        {"name": "string.quoted.double.grav", "begin": r'"', "end": r'"',
         "patterns": [{"include": "#string-content"}]},
        {"comment": "'a', '\\n', '\\u{1F600}': a character's code point",
         "name": "constant.character.grav", "match": r"'(?:\\(?:[ntr0\\\"'$e]|x[0-9A-Fa-f]{2}|u\{[0-9A-Fa-f]+\})|[^'\\])'"},
    ]},
    "string-content": {"patterns": [
             {"match": r"\\(?:[ntr0\\\"'$e]|x[0-9A-Fa-f]{2}|u\{[0-9A-Fa-f]+\})", "name": "constant.character.escape.grav"},
             {"name": "meta.interpolation.grav", "begin": r"\$\{", "end": r"\}",
              "beginCaptures": {"0": {"name": "punctuation.section.interpolation.begin.grav"}},
              "endCaptures": {"0": {"name": "punctuation.section.interpolation.end.grav"}},
              "contentName": "source.grav.embedded", "patterns": [
                  {"comment": "${x:.2f} — a format spec after the last ':'",
                   "match": r"(?<!:)(:)([<>^]?\+?0?\d*(?:\.\d+)?[dfexXobs%]?)(?=\})",
                   "captures": {"1": {"name": "punctuation.separator.format.grav"},
                                "2": {"name": "constant.other.format-spec.grav"}}},
                  {"include": "#expression"}]},
    ]},
    "imports": {"patterns": [
        {"comment": "import { A, B as C } from \"path\"",
         "begin": r"^\s*(import)\s*(\{)", "end": r"(\})\s*(from)\s*(\"[^\"]*\")",
         "beginCaptures": {"1": {"name": "keyword.control.import.grav"}, "2": {"name": "punctuation.definition.block.grav"}},
         "endCaptures": {"1": {"name": "punctuation.definition.block.grav"}, "2": {"name": "keyword.control.from.grav"},
                         "3": {"name": "string.quoted.double.import.grav"}},
         "patterns": [{"match": r"\bas\b", "name": "keyword.control.as.grav"},
                      {"match": ID, "name": "entity.name.type.import.grav"},
                      {"match": ",", "name": "punctuation.separator.grav"}]},
        {"comment": "import \"path\" [as name]",
         "match": r"^\s*(import)\s*(\"[^\"]*\")(?:\s+(as)\s+(" + ID + r"))?",
         "captures": {"1": {"name": "keyword.control.import.grav"}, "2": {"name": "string.quoted.double.import.grav"},
                      "3": {"name": "keyword.control.as.grav"}, "4": {"name": "entity.name.namespace.grav"}}},
        {"comment": "use a.b.*, use a::b::C as D, use a.b as x",
         "begin": r"^\s*(use)\b", "end": r"$|;",
         "beginCaptures": {"1": {"name": "keyword.control.import.use.grav"}},
         "patterns": [{"match": r"\bas\b\s*(" + ID + ")", "captures": {"0": {"name": "keyword.control.as.grav"}, "1": {"name": "entity.name.type.alias.grav"}}},
                      {"match": r"\*", "name": "keyword.operator.wildcard.grav"},
                      {"match": r"::|\.", "name": "punctuation.separator.namespace.grav"},
                      {"match": ID + r"(?=\s*(?:\.|::))", "name": "entity.name.namespace.grav"},
                      {"match": ID, "name": "entity.name.type.grav"}]},
    ]},
    "labels": {"patterns": [
        {"comment": "outer: for (...) — a labeled loop",
         "match": r"^\s*(" + ID + r")\s*(:)(?=\s*(?:for|while|do)\b)",
         "captures": {"1": {"name": "entity.name.label.grav"}, "2": {"name": "punctuation.separator.label.grav"}}},
        {"comment": "break outer / continue outer",
         "match": r"\b(break|continue)\s+(?!case\b|default\b)(" + ID + r")\b",
         "captures": {"1": {"name": "keyword.control.grav"}, "2": {"name": "entity.name.label.grav"}}},
    ]},
    "named-args": {
        "comment": "f(x, name: value) — a named argument (also struct literal fields)",
        "match": r"(?<!\$\{)(?<=[(,{])\s*(" + ID + r")\s*(:)(?!:)(?!\s*(?:" + PRIM + r"\b(?!\s*\()|fn\s*\())",
        "captures": {"1": {"name": "variable.parameter.named.grav"}, "2": {"name": "punctuation.separator.grav"}}},
    "decorators": {"match": r"(@)(" + ID + r"(?:\." + ID + r")*)", "captures": {"1": {"name": "punctuation.definition.decorator.grav"}, "2": {"name": "entity.name.function.decorator.grav"}}},
    "type-params": {
        "comment": "<T, U: Bound> after a declaration name",
        "begin": r"<", "end": r">",
        "beginCaptures": {"0": {"name": "punctuation.definition.generic.begin.grav"}},
        "endCaptures": {"0": {"name": "punctuation.definition.generic.end.grav"}},
        "patterns": [{"match": r"(" + ID + r")\s*(:)\s*(" + ID + r")",
                      "captures": {"1": {"name": "entity.name.type.parameter.grav"}, "2": {"name": "punctuation.separator.grav"}, "3": {"name": "entity.name.type.grav"}}},
                     {"match": ID, "name": "entity.name.type.parameter.grav"}, {"match": ",", "name": "punctuation.separator.grav"}],
    },
    "type-args": {
        "begin": r"<(?=[\w\s,.<>\[\]*?():\->]*>)", "end": r">",
        "beginCaptures": {"0": {"name": "punctuation.definition.generic.begin.grav"}},
        "endCaptures": {"0": {"name": "punctuation.definition.generic.end.grav"}},
        "patterns": [{"include": "#type-args"}] + type_patterns(),
    },
    "type-annotation": {
        "comment": "`: Type` in parameters, fields, lets; `-> Type` for returns",
        "patterns": [
            {"begin": r"(->)\s*", "end": r"(?=[{}=;),]|=>|$)", "beginCaptures": {"1": {"name": "punctuation.separator.return.grav"}},
             "patterns": [{"include": "#type-args"}] + type_patterns()},
            # `name: Type`: the ':' right after a name (`? a : B` is a ternary, not a type).
            {"begin": r"(?<=[A-Za-z0-9_])(:)(?!:)\s*(?=fn\b|\(|" + PRIM + r"\b|[A-Z]|[a-z_][\w.]*\s*(?:<|[,)=\]]|$))",
             "end": r"(?=[,)=;{}]|$)", "beginCaptures": {"1": {"name": "punctuation.separator.type.grav"}},
             "patterns": [{"include": "#type-args"},
                          {"begin": r"\b(fn)\s*(\()", "end": r"\)",
                           "beginCaptures": {"1": {"name": "storage.type.function.grav"}, "2": {"name": "punctuation.separator.grav"}},
                           "endCaptures": {"0": {"name": "punctuation.separator.grav"}},
                           "patterns": [{"include": "#type-args"}] + type_patterns()}] + type_patterns()},
        ]},
    "declarations": {"patterns": [
        {"comment": "namespace a.b",
         "match": r"\b(namespace)\s+(" + ID + r"(?:\." + ID + r")*)",
         "captures": {"1": {"name": "storage.type.namespace.grav"}, "2": {"name": "entity.name.namespace.grav"}}},
        {"comment": "test \"name\" / bench \"name\"",
         "match": r"^\s*(test|bench)\s+(\"[^\"]*\")",
         "captures": {"1": {"name": "keyword.other.test.grav"}, "2": {"name": "string.quoted.double.test.grav"}}},
        {"comment": "enum Name { A, B(x: T), ... }: its variants",
         "begin": r"\b(enum)\s+(" + ID + r")", "end": r"(?<=\})",
         "beginCaptures": {"1": {"name": "storage.type.enum.grav"}, "2": {"name": "entity.name.type.declaration.grav"}},
         "patterns": [{"include": "#comments"}, {"include": "#type-params"},
                      {"match": r"\b(implements)\b", "name": "storage.modifier.inherit.grav"},
                      {"begin": r"\{", "end": r"\}",
                       "beginCaptures": {"0": {"name": "punctuation.definition.block.grav"}},
                       "endCaptures": {"0": {"name": "punctuation.definition.block.grav"}},
                       "patterns": [{"include": "#comments"}, {"include": "#decorators"},
                                    {"match": r"(?:(?<=[{,])|^)\s*(?!fn\b|static\b|public\b|private\b)(" + ID + r")\b(?=\s*(?:[(,}=]|//|$))",
                                     "captures": {"1": {"name": "variable.other.enummember.grav"}}},
                                    {"include": "#block"}, {"include": "#expression"}]}]},
        {"comment": "class / struct / interface / trait Name<T>",
         "begin": r"\b(class|struct|interface|trait)\s+(" + ID + r")", "end": r"(?=\{)|$",
         "beginCaptures": {"1": {"name": "storage.type.$1.grav"}, "2": {"name": "entity.name.type.declaration.grav"}},
         "patterns": [{"include": "#type-params"},
                      {"match": r"\b(extends|implements)\b", "name": "storage.modifier.inherit.grav"},
                      {"match": r"\b(uses)\s+(" + ID + r")", "captures": {"1": {"name": "storage.modifier.uses.grav"}, "2": {"name": "variable.other.property.grav"}}},
                      {"include": "#type-annotation"}, {"include": "#type-args"},
                      {"match": ID, "name": "entity.other.inherited-class.grav"}, {"match": ",", "name": "punctuation.separator.grav"}]},
        {"comment": "type Name<T> = ...",
         "begin": r"\b(type)\s+(" + ID + r")", "end": r"=",
         "beginCaptures": {"1": {"name": "storage.type.alias.grav"}, "2": {"name": "entity.name.type.alias.grav"}},
         "endCaptures": {"0": {"name": "keyword.operator.assignment.grav"}},
         "patterns": [{"include": "#type-params"}]},
        {"comment": "fn operator+(...)",
         "match": r"\b(fn)\s+(operator)\s*(\[\]=?|==|!=|<=|>=|\*\*|[-+*/%<>!&|^~]=?)",
         "captures": {"1": {"name": "storage.type.function.grav"}, "2": {"name": "keyword.other.operator.grav"}, "3": {"name": "entity.name.function.operator.grav"}}},
        {"comment": "get name() -> T { } / set name(v: T) { }: a property's accessors",
         "match": r"(?<![.\w])(get|set)\s+(" + ID + r")(?=\s*\()",
         "captures": {"1": {"name": "storage.type.function.accessor.grav"}, "2": {"name": "entity.name.function.declaration.grav"}}},
        {"comment": "fn Point.norm( / fn Array<int>.total(: an extension method of that type",
         "match": r"\b(fn)\s+((?:" + ID + r"\.)*" + ID + r")(<[^>(]*>)?(\.)(" + ID + r")(?=\s*[<(])",
         "captures": {"1": {"name": "storage.type.function.grav"}, "2": {"name": "entity.name.type.grav"},
                      "3": {"patterns": [{"include": "#type-params"}]}, "4": {"name": "punctuation.accessor.grav"},
                      "5": {"name": "entity.name.function.declaration.grav"}}},
        {"comment": "fn name<T>(",
         "begin": r"\b(fn)\s+(" + ID + r")", "end": r"(?=\()",
         "beginCaptures": {"1": {"name": "storage.type.function.grav"}, "2": {"name": "entity.name.function.declaration.grav"}},
         "patterns": [{"include": "#type-params"}]},
        {"comment": "a lambda's parameters: fn(x, y: int) => ...",
         "begin": r"\b(fn)\s*(\()(?=[^()]*\)\s*(?:=>|->|\{))", "end": r"\)",
         "beginCaptures": {"1": {"name": "storage.type.function.grav"}, "2": {"name": "punctuation.definition.parens.grav"}},
         "endCaptures": {"0": {"name": "punctuation.definition.parens.grav"}},
         "patterns": [{"include": "#comments"}, {"include": "#type-annotation"},
                      {"match": ID, "name": "variable.parameter.grav"}, {"match": ",", "name": "punctuation.separator.grav"}]},
        {"match": r"\b(constructor|destructor)\b", "name": "entity.name.function.constructor.grav"},
        {"comment": "a constant static field: `[access] static const NAME: Type = value`",
         "match": r"^\s*((?:(?:public|private|protected)\s+)*static\s+const)\s+(" + ID + r")(?=\s*:(?!:))",
         "captures": {"1": {"patterns": [{"match": r"\w+", "name": "storage.modifier.grav"}]},
                      "2": {"name": "variable.other.constant.property.declaration.grav"}}},
        {"comment": "let / const name",
         "match": r"\b(let|const)\s+(" + ID + r")",
         "captures": {"1": {"name": "storage.type.variable.grav"}, "2": {"name": "variable.other.declaration.grav"}}},
        {"comment": "a field: `[modifiers] name: Type [= value]` starting a line (a parameter's line has a ) after its type, or ends with a comma)",
         "match": r"^\s*((?:(?:public|private|protected|static|readonly|weak|final|export)\s+)*)(" + ID + r")(?=\s*:(?!:)(?!\s*[^=(]*\))(?![^=]*,\s*(?://.*)?$))",
         "captures": {"1": {"patterns": [{"match": r"\w+", "name": "storage.modifier.grav"}]},
                      "2": {"name": "variable.other.property.declaration.grav"}}},
        {"comment": "a variadic parameter: `...name: Type`",
         "match": r"(\.\.\.)\s*(" + ID + r")(?=\s*:(?!:))",
         "captures": {"1": {"name": "keyword.operator.spread.grav"}, "2": {"name": "variable.parameter.grav"}}},
        {"comment": "field / parameter name before `: Type`",
         "match": r"(?<![\w.?])(" + ID + r")(?=\s*:(?!:)\s*(?:fn\b|" + PRIM + r"\b|[A-Z]))",
         "name": "variable.parameter.grav"},
    ]},
    "keywords": {"patterns": [
        {"match": r"\b(if|else|while|for|in|step|do|switch|match|case|default|break|continue|return|try|catch|finally|throw|defer|yield)\b", "name": "keyword.control.grav"},
        {"comment": "`arena { ... }`: contextual, a keyword only before a block",
         "match": r"\barena(?=\s*\{)", "name": "keyword.control.grav"},
        {"match": r"\b(async|await)\b", "name": "keyword.control.async.grav"},
        {"match": r"\b(public|private|protected|static|readonly|abstract|final|export|weak)\b", "name": "storage.modifier.grav"},
        {"match": r"\b(operator)\b", "name": "keyword.other.operator.grav"},
        {"match": r"\b(sizeof)\s*(\()\s*(" + PRIM + r")\s*(?=\))",
         "captures": {"1": {"name": "support.function.builtin.grav"}, "2": {"name": "punctuation.definition.parens.grav"}, "3": {"name": "storage.type.primitive.grav"}}},
        {"match": r"\b(new|free)\b", "name": "keyword.operator.new.grav"},
        {"comment": "x as Array<int>: a cast to a generic type",
         "begin": r"\b(is|as)\s+((?:" + ID + r"\.)*" + ID + r")(?=<)", "end": r"(?<=>)",
         "beginCaptures": {"1": {"name": "keyword.operator.type.grav"}, "2": {"name": "entity.name.type.grav"}},
         "patterns": [{"include": "#type-args"}]},
        {"match": r"\b(is|as)\s+(" + PRIM + r")\b", "captures": {"1": {"name": "keyword.operator.type.grav"}, "2": {"name": "storage.type.primitive.grav"}}},
        {"match": r"\b(is|as)\s+((?:" + ID + r"\.)*[A-Z]\w*)", "captures": {"1": {"name": "keyword.operator.type.grav"}, "2": {"name": "entity.name.type.grav"}}},
        {"match": r"\b(is|as)\b", "name": "keyword.operator.type.grav"},
        {"match": r"\b(import|from|use)\b", "name": "keyword.control.import.grav"},
    ]},
    "constants": {"patterns": [
        {"match": r"\b(true|false)\b", "name": "constant.language.boolean.grav"},
        {"match": r"\bnull\b", "name": "constant.language.null.grav"},
        {"comment": "std/types' NaN and Infinity", "match": r"\b(NaN|Infinity)\b", "name": "constant.language.float.grav"},
        {"match": r"\b(self|super)\b", "name": "variable.language.self.grav"},
    ]},
    "numbers": {"patterns": [
        {"match": r"\b0[xX][0-9A-Fa-f](?:_?[0-9A-Fa-f])*\b", "name": "constant.numeric.hex.grav"},
        {"match": r"\b0[bB][01](?:_?[01])*\b", "name": "constant.numeric.binary.grav"},
        {"match": r"\b0[oO][0-7](?:_?[0-7])*\b", "name": "constant.numeric.octal.grav"},
        {"match": r"\b\d(?:_?\d)*(?:\.\d(?:_?\d)*)?(?:[eE][+-]?\d+)?\b", "name": "constant.numeric.decimal.grav"},
    ]},
    "builtins": {"comment": "the compiler's built-in functions, and conversions such as long(x) and double(x)",
                 "match": r"\b(print|println|str|input|assert|assertEq|panic|exit|argc|argv|env|cwd|isInstance|typename|nameof|sizeof|reflect|" + PRIM[3:-1] + r")\b(?=\s*\()",
                 "name": "support.function.builtin.grav"},
    "case-pattern": {
        "comment": "case Circle(r, _): / case Shape.Empty:",
        "match": r"\b(case)\s+(?:(" + ID + r")(\.))?(" + ID + r")(?=\s*[(:,])",
        "captures": {"1": {"name": "keyword.control.grav"}, "2": {"name": "entity.name.type.grav"}, "3": {"name": "punctuation.accessor.grav"},
                     "4": {"name": "variable.other.enummember.grav"}}},
    "new-expr": {
        "begin": r"\b(new)\s+((?:" + ID + r"\.)*" + ID + r")", "end": r"(?=\()|(?=[^<\s])",
        "beginCaptures": {"1": {"name": "keyword.operator.new.grav"}, "2": {"name": "entity.name.type.grav"}},
        "patterns": [{"include": "#type-args"}]},
    "turbofish": {
        "begin": r"(::)(<)", "end": r">",
        "beginCaptures": {"1": {"name": "punctuation.separator.turbofish.grav"}, "2": {"name": "punctuation.definition.generic.begin.grav"}},
        "endCaptures": {"0": {"name": "punctuation.definition.generic.end.grav"}},
        "patterns": [{"include": "#type-args"}] + type_patterns()},
    "members": {"patterns": [
        {"comment": "a keyword used as a member name: req.string(...), Rule.in(...), self.type",
         "match": r"(?<=[^.]\.)\s*(?=[a-z])(" + ID + r")(?=\s*(?:::<[^>]*>)?\s*\()", "name": "entity.name.function.method.grav"},
        {"match": r"(?<=[^.]\.)\s*(?=[a-z])(" + ID + r")\b", "name": "variable.other.property.grav"},
        {"comment": "public type: string (a field named by a keyword)",
         "match": r"(?<=\b(?:public|private|protected|static|readonly|weak)\s)\s*(?!(?:static|readonly|weak|fn|get|set)\b)(" + ID + r")(?=\s*:(?!:))",
         "captures": {"1": {"name": "variable.other.property.declaration.grav"}}},
    ]},
    "calls": {"patterns": [
        {"match": r"(?<=^\.|[^.]\.)\s*(" + ID + r")(?=\s*(?:::<[^>]*>)?\s*\()", "name": "entity.name.function.method.grav"},
        {"match": r"\b(" + ID + r")(?=\s*(?:::<[^>]*>)?\s*\()", "name": "entity.name.function.call.grav"},
    ]},
    "names": {"patterns": [
        {"match": r"\b([A-Z][A-Z0-9_]{2,})\b", "name": "variable.other.constant.grav"},
        {"comment": "Color.Red, Shape.Circle(1.0): a variant after its enum",
         "match": r"\b([A-Z]\w*)\s*(\.)\s*([A-Z][A-Z0-9_]*[a-z]\w*)\b(?!\s*[<.])",
         "captures": {"1": {"name": "entity.name.type.grav"}, "2": {"name": "punctuation.accessor.grav"}, "3": {"name": "variable.other.enummember.grav"}}},
        {"match": r"\b([A-Z]\w*)(?=\s*<[\w\s,.<>\[\]*?]*>)", "name": "entity.name.type.grav"},
        {"match": r"\b([A-Z]\w*)\b", "name": "entity.name.type.grav"},
        {"comment": "a member follows one dot: not the `..` of a range (0..n) or the `...` of a spread (f(...xs))",
         "match": r"(?<=^\.|[^.]\.)\s*(" + ID + r")\b", "name": "variable.other.property.grav"},
        {"match": ID, "name": "variable.other.grav"},
    ]},
    "operators": {"patterns": [
        {"match": r"=>|->", "name": "keyword.operator.arrow.grav"},
        {"match": r"\?\?|\?\.", "name": "keyword.operator.null.grav"},
        {"comment": "x!: the value of a nullable x", "match": r"(?<=[\w)\]])!(?!=)", "name": "keyword.operator.unwrap.grav"},
        {"match": r"\.\.\.", "name": "keyword.operator.spread.grav"},
        {"match": r"\.\.=?", "name": "keyword.operator.range.grav"},
        {"match": r"==|!=|<=|>=|<|>", "name": "keyword.operator.comparison.grav"},
        {"match": r"&&|\|\||!", "name": "keyword.operator.logical.grav"},
        {"match": r"(?:\+|-|\*|/|%|&|\||\^|<<|>>|\*\*)?=", "name": "keyword.operator.assignment.grav"},
        {"match": r"\+\+|--|\*\*|[-+*/%&|^~]|<<|>>", "name": "keyword.operator.arithmetic.grav"},
    ]},
    "punctuation": {"patterns": [
        {"match": r"[{}]", "name": "punctuation.definition.block.grav"},
        {"match": r"[()]", "name": "punctuation.definition.parens.grav"},
        {"match": r"[\[\]]", "name": "punctuation.definition.brackets.grav"},
        {"match": r"[,;]", "name": "punctuation.separator.grav"},
        {"match": r"::|\.", "name": "punctuation.accessor.grav"},
        {"match": r"[:?]", "name": "punctuation.separator.grav"},
    ]},
    "block": {"begin": r"\{", "end": r"\}",
              "beginCaptures": {"0": {"name": "punctuation.definition.block.grav"}},
              "endCaptures": {"0": {"name": "punctuation.definition.block.grav"}},
              "patterns": [{"include": "#decorators"}, {"include": "#block"}, {"include": "#expression"}]},
    "expression": {"patterns": [
        {"include": "#comments"}, {"include": "#inline-c"}, {"include": "#strings"}, {"include": "#numbers"},
        {"include": "#labels"}, {"include": "#case-pattern"}, {"include": "#new-expr"}, {"include": "#turbofish"},
        {"include": "#declarations"}, {"include": "#type-annotation"}, {"include": "#named-args"}, {"include": "#members"}, {"include": "#keywords"}, {"include": "#constants"}, {"include": "#builtins"},
        {"include": "#calls"}, {"include": "#names"}, {"include": "#operators"}, {"include": "#punctuation"},
    ]},
}

grammar = {
    "$schema": "https://raw.githubusercontent.com/martinring/tmlanguage/master/tmlanguage.json",
    "name": "Grav", "scopeName": "source.grav", "fileTypes": ["grav"],
    "comment": "Generated by editors/grammar/build.py — edit that file, not this one.",
    "patterns": [{"include": "#comments"}, {"include": "#inline-c"}, {"include": "#imports"},
                 {"include": "#decorators"}, {"include": "#expression"}],
    "repository": repo,
}
text = json.dumps(grammar, indent=2) + "\n"
for dst in ["../vscode/syntaxes/grav.tmLanguage.json", "../jetbrains/textmate/grav.tmLanguage.json"]:
    p = os.path.normpath(os.path.join(HERE, dst))
    open(p, "w").write(text)
    print("wrote", os.path.relpath(p, os.path.join(HERE, "..", "..")))

# ── Apogee view templates (*.tpl.html) ─────────────────────────────────────────
# HTML with apogee-view's syntax: {{ }}, {!! !!}, {{-- --}}, @directives and
# <x-component :attr="expr">. The rules follow apogee-view's parser
# (src/template.grav), as editors/lsp/grav-template.js does: only its
# directives count (CSS's @media and Alpine's @click stay as they are), after a
# word only the closing ones do (me@example.com stays text), and {{ ends at the
# first }}.
T = "grav-template"
CONTROL = ["if", "elseif", "else", "endif", "unless", "endunless", "isset", "endisset", "empty", "endempty",
           "foreach", "endforeach", "forelse", "endforelse", "switch", "case", "default", "break", "endswitch",
           "auth", "endauth", "guest", "endguest", "env", "endenv", "production", "endproduction", "error", "enderror",
           "once", "endonce"]
OTHER = ["include", "includeIf", "includeWhen", "includeFirst", "each", "extends", "section", "endsection", "show",
         "stop", "overwrite", "append", "yield", "parent", "push", "endpush", "prepend", "endprepend", "stack",
         "csrf", "method", "json", "checked", "selected", "disabled", "readonly", "required", "class", "set"]
CLOSING = {"else", "elseif", "empty", "break", "show", "stop", "case", "default", "parent"}
HELPERS = ["upper", "lower", "ucfirst", "title", "trim", "length", "count", "default", "e", "json", "join", "truncate",
           "nl2br", "slug", "plural", "number", "round", "abs", "min", "max", "range", "keys", "first", "last", "str",
           "date", "now", "route", "url", "asset", "old", "session", "csrf_token", "class"]

def directive_re(names):
    """@name where apogee-view takes it: openers not right after a letter, digit or '.'."""
    by_len = lambda xs: sorted(xs, key=len, reverse=True)
    closing = [n for n in names if n.startswith("end") or n in CLOSING]
    opening = [n for n in names if n not in closing]
    alts = []
    if opening: alts.append(r"(?<![A-Za-z0-9.])(@)(" + "|".join(by_len(opening)) + r")")
    if closing: alts.append(r"(@)(" + "|".join(by_len(closing)) + r")")
    return "(?:" + "|".join(alts) + r")(?![A-Za-z0-9_])"

def directive_rules(names, scope):
    """One rule for @name(args) (the arguments are an expression) and one for a bare @name."""
    rx = directive_re(names)
    n = rx.count("(@)")
    caps = {}
    for k in range(n):
        caps[str(2 * k + 1)] = {"name": "punctuation.definition.directive." + T}
        caps[str(2 * k + 2)] = {"name": scope + "." + T}
    with_args = dict(caps)
    with_args[str(2 * n + 1)] = {"name": "punctuation.section.arguments.begin." + T}
    return [
        {"begin": rx + r"( *\()", "end": r"\)", "name": "meta.directive." + T,
         "beginCaptures": with_args, "endCaptures": {"0": {"name": "punctuation.section.arguments.end." + T}},
         "contentName": "meta.embedded.expression." + T, "patterns": [{"include": "#expression"}]},
        {"match": rx, "name": "meta.directive." + T, "captures": caps},
    ]

tpl_repo = {
    "comment": {"name": "comment.block." + T, "begin": r"\{\{--", "end": r"--\}\}",
                "captures": {"0": {"name": "punctuation.definition.comment." + T}}},
    "escape": {"patterns": [
        {"comment": "@@ is @, and @{{ is {{ (the rest stays text)", "match": r"@@|@\{\{", "name": "constant.character.escape." + T},
    ]},
    "verbatim": {"comment": "@verbatim ... @endverbatim: printed as it is",
                 "begin": r"(?<![A-Za-z0-9.])(@)(verbatim)(?![A-Za-z0-9_])", "end": r"(@)(endverbatim)(?![A-Za-z0-9_])",
                 "name": "meta.verbatim." + T,
                 "beginCaptures": {"1": {"name": "punctuation.definition.directive." + T}, "2": {"name": "keyword.other.directive." + T}},
                 "endCaptures": {"1": {"name": "punctuation.definition.directive." + T}, "2": {"name": "keyword.other.directive." + T}},
                 "patterns": [{"include": "text.html.basic"}]},
    "raw-echo": {"begin": r"\{!!", "end": r"!!\}", "name": "meta.embedded.expression.raw." + T,
                 "beginCaptures": {"0": {"name": "punctuation.section.embedded.begin." + T}},
                 "endCaptures": {"0": {"name": "punctuation.section.embedded.end." + T}},
                 "patterns": [{"include": "#expression"}]},
    "echo": {"begin": r"\{\{", "end": r"\}\}", "name": "meta.embedded.expression.echo." + T,
             "beginCaptures": {"0": {"name": "punctuation.section.embedded.begin." + T}},
             "endCaptures": {"0": {"name": "punctuation.section.embedded.end." + T}},
             "patterns": [{"include": "#expression"}]},
    "directives": {"patterns": directive_rules(CONTROL, "keyword.control.directive") + directive_rules(OTHER, "keyword.other.directive")},
    "component": {"comment": "<x-alert ...>, </x-alert>, <x-slot:title>: apogee-view's components (any <x-name>)",
        "begin": r"(</?)(x-[A-Za-z0-9_.:-]+)", "end": r"/?>", "name": "meta.tag.component." + T,
        "beginCaptures": {"1": {"name": "punctuation.definition.tag.begin." + T}, "2": {"name": "entity.name.tag.component." + T}},
        "endCaptures": {"0": {"name": "punctuation.definition.tag.end." + T}},
        "patterns": [{"include": "#component-attribute"}, {"include": "text.html.basic#attribute"}]},
    "component-attribute": {"comment": "<x-alert :count=\"n + 1\">: a bound attribute's value is an expression",
        "patterns": [
            {"begin": r"(?<=\s)(:)([A-Za-z_][\w.:-]*)\s*(=)\s*([\"'])", "end": r"\4", "name": "meta.attribute.bound." + T,
             "beginCaptures": {"1": {"name": "punctuation.definition.attribute." + T},
                               "2": {"name": "entity.other.attribute-name." + T},
                               "3": {"name": "punctuation.separator.key-value." + T},
                               "4": {"name": "punctuation.definition.string.begin." + T}},
             "endCaptures": {"0": {"name": "punctuation.definition.string.end." + T}},
             "contentName": "meta.embedded.expression." + T, "patterns": [{"include": "#expression"}]},
        ]},
    "expression": {"patterns": [
        {"name": "string.quoted.double." + T, "begin": '"', "end": '"',
         "patterns": [{"match": r"\\.", "name": "constant.character.escape." + T}]},
        {"name": "string.quoted.single." + T, "begin": "'", "end": "'",
         "patterns": [{"match": r"\\.", "name": "constant.character.escape." + T}]},
        {"match": r"\b\d+(?:\.\d+)?\b", "name": "constant.numeric." + T},
        {"match": r"\b(?:true|false|null)\b", "name": "constant.language." + T},
        {"match": r"\b(?:and|or|not|in|as)\b", "name": "keyword.operator.word." + T},
        {"match": r"\bloop\b", "name": "variable.language.loop." + T},
        {"comment": "x | upper: a filter",
         "match": r"(?<!\|)(\|)(?!\|)\s*([A-Za-z_]\w*)",
         "captures": {"1": {"name": "keyword.operator.filter." + T}, "2": {"name": "support.function.filter." + T}}},
        {"match": r"(\.)\s*([A-Za-z_]\w*)(?=\s*\()",
         "captures": {"1": {"name": "punctuation.accessor." + T}, "2": {"name": "entity.name.function.member." + T}}},
        {"match": r"(\.)\s*([A-Za-z_]\w*)",
         "captures": {"1": {"name": "punctuation.accessor." + T}, "2": {"name": "variable.other.property." + T}}},
        {"match": r"\b(?:" + "|".join(sorted(HELPERS, key=len, reverse=True)) + r")\b(?=\s*\()", "name": "support.function.helper." + T},
        {"match": r"\b[A-Za-z_]\w*(?=\s*\()", "name": "entity.name.function." + T},
        {"match": r"\b[A-Za-z_]\w*\b", "name": "variable.other." + T},
        {"match": r"=>", "name": "keyword.operator.arrow." + T},
        {"match": r"\?\?", "name": "keyword.operator.coalesce." + T},
        {"match": r"==|!=|<=|>=|<|>", "name": "keyword.operator.comparison." + T},
        {"match": r"&&|\|\||!", "name": "keyword.operator.logical." + T},
        {"match": r"[-+*/%~]", "name": "keyword.operator.arithmetic." + T},
        {"match": r"[?:]", "name": "keyword.operator.ternary." + T},
        {"match": r"=", "name": "keyword.operator.assignment." + T},
        {"begin": r"\(", "end": r"\)", "beginCaptures": {"0": {"name": "punctuation.section.parens.begin." + T}},
         "endCaptures": {"0": {"name": "punctuation.section.parens.end." + T}}, "patterns": [{"include": "#expression"}]},
        {"match": r"[\[\]{}]", "name": "punctuation.section.brackets." + T},
        {"match": r",", "name": "punctuation.separator." + T},
    ]},
}
TEMPLATE_PARTS = [{"include": "#comment"}, {"include": "#escape"}, {"include": "#verbatim"},
                  {"include": "#raw-echo"}, {"include": "#echo"}, {"include": "#directives"}, {"include": "#component"}]
template = {
    "$schema": "https://raw.githubusercontent.com/martinring/tmlanguage/master/tmlanguage.json",
    "name": "Grav Template", "scopeName": "text.html." + T, "fileTypes": ["tpl.html"],
    "comment": "Generated by editors/grammar/build.py — edit that file, not this one. Apogee view templates (apogee-view).",
    "patterns": [{"include": "text.html.basic"}],
    "injections": {
        # everywhere in the document, HTML's own tags, strings, <script> and <style> included,
        # except inside the template's own comments, expressions and @verbatim
        "L:text.html." + T + " - (comment.block." + T + " | meta.embedded.expression." + T + " | meta.verbatim." + T + ")":
            {"patterns": TEMPLATE_PARTS},
        "L:text.html." + T + " meta.tag - (comment.block." + T + " | meta.embedded.expression." + T + " | meta.verbatim." + T + ")":
            {"patterns": [{"include": "#component-attribute"}]},
    },
    "repository": tpl_repo,
}
text = json.dumps(template, indent=2) + "\n"
for dst in ["../vscode/syntaxes/grav-template.tmLanguage.json", "../jetbrains/textmate/grav-template.tmLanguage.json"]:
    p = os.path.normpath(os.path.join(HERE, dst))
    open(p, "w").write(text)
    print("wrote", os.path.relpath(p, os.path.join(HERE, "..", "..")))
