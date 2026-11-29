# Intermediate File Formats

Each compiler stage reads one file and writes one file. Default output location is `build/`.

| Stage | Input | Output | Command |
|---|---|---|---|
| Lexer | `<name>.citu` | `build/<name>.tokens` | `citu lex` |
| Parser | `build/<name>.tokens` + `docs/grammar/citu.grammar.txt` | `build/<name>.parse` (+ optional `build/<name>.trace`) | `citu parse` |
| Semantic analysis | `build/<name>.parse` | `build/<name>.symbols`, `build/<name>.typed` | `citu semantic` |
| Lexer + Parser | `<name>.citu` | all of the above | `citu front` |
| Grammar tool | `docs/grammar/citu.grammar.txt` | report file | `citu grammar` |

Errors are not written to intermediate files; they go to **stderr** as `file:line:col: error [lexer|parser|semantic]: message`. Exit codes: `0` success, `1` source error, `2` usage error, `3` grammar problem.

## 1. Lexer output – `.tokens`

Plain ASCII/UTF-8 text, one record per line.
```
# CITU token stream v1
# source: <path of the .citu file>
# line<TAB>col<TAB>type<TAB>lexeme
<line><TAB><col><TAB><TYPE><TAB><escaped lexeme>
```
- Lines starting with `#` are headers/comments. `# source:` carries the original file name for parser diagnostics.
- Fields are separated by a single TAB: `line` (1-based), `col` (1-based), `TYPE` (`KEYWORD`, `IDENTIFIER`, `INT_LITERAL`, `FLOAT_LITERAL`, `CHAR_LITERAL`, `STRING_LITERAL`, `OPERATOR`, `PUNCTUATOR`, `EOF`), `lexeme`.
- The lexeme is the exact source text, escaped to stay on one line: `\` → `\\`, newline → `\n`, tab → `\t`, CR → `\r`. A source string `"hi\n"` (backslash + `n`) is therefore stored as `"hi\\n"`.
- The last record is always `EOF` with an empty lexeme.

Example – source:
```
shuru
    int x = 10;
    likho("hi\n");
khatam
```
Output:
```
# CITU token stream v1
# source: example.citu
# line	col	type	lexeme
1	1	KEYWORD	shuru
2	5	KEYWORD	int
2	9	IDENTIFIER	x
2	11	OPERATOR	=
2	13	INT_LITERAL	10
2	15	PUNCTUATOR	;
3	5	KEYWORD	likho
3	10	PUNCTUATOR	(
3	11	STRING_LITERAL	"hi\\n"
3	17	PUNCTUATOR	)
3	18	PUNCTUATOR	;
4	1	KEYWORD	khatam
5	1	EOF	
```

## 2. Parser output – `.parse` (parse tree)

Indented text tree, 2 spaces per depth level, pre-order.
```
# CITU parse tree
# source: <path of the .citu file>
<NonTerminal>
  '<lexeme>' (<terminal>) @<line>:<col>
  eps
```
- Non-terminal: its name alone on a line.
- Terminal: lexeme in single quotes, grammar terminal in parentheses (`id`, `intlit`, `shuru`, ...), then `@line:col`.
- `eps`: an empty (epsilon) expansion.

Example – source `shuru khatam`:
```
# CITU parse tree
# source: min.citu
PROGRAM
  ITEMS
    ITEM
      'shuru' (shuru) @1:1
      STMTS
        eps
      'khatam' (khatam) @1:7
    ITEMS
      eps
```

## 3. Parser trace – `.trace` (optional, `--trace`)

TAB-separated, one parser step per line, with a header row:
```
step<TAB>action<TAB>detail
```
- `expand`: `<production#>: <LHS> -> <RHS symbols or eps><TAB>(lookahead <terminal>)`
- `match`: `<terminal><TAB>'<lexeme>'`

Production numbers follow the rule order in `docs/grammar/citu.grammar.txt`. Example (`shuru khatam`):
```
step	action	detail
1	expand	1: PROGRAM -> ITEMS	(lookahead shuru)
2	expand	2: ITEMS -> ITEM ITEMS	(lookahead shuru)
3	expand	5: ITEM -> shuru STMTS khatam	(lookahead shuru)
4	match	shuru	'shuru'
5	expand	30: STMTS -> eps	(lookahead khatam)
6	match	khatam	'khatam'
7	expand	3: ITEMS -> eps	(lookahead $)
```

## 4. Grammar input and report

**Input – `docs/grammar/citu.grammar.txt`** (read by the parser at runtime): one rule per line `LHS -> alt | alt`; a line starting with `|` continues the previous rule; `#` starts a comment; `eps` is the empty production; the first rule defines the start symbol; symbols never used as a left-hand side are terminals.

**Report – `citu grammar -o <file>`** (plain text):
```
CITU LL(1) GRAMMAR
==================
Start symbol: PROGRAM

PRODUCTIONS
  1: PROGRAM -> ITEMS
  2: ITEMS -> ITEM ITEMS
  ...

FIRST SETS
  <NonTerminal> = { terminal, terminal, ... }

FOLLOW SETS
  <NonTerminal> = { terminal, ..., $ }

LL(1) CONFLICTS: none
```

## 5. Semantic output – `.symbols`

The semantic command reads the saved `.parse` tree and writes a tab-separated symbol table:
```
# CITU symbol table v2
# source: <path of the .citu file>
# scope<TAB>id<TAB>parent<TAB>kind
scope<TAB>0<TAB>-<TAB>global
# symbol<TAB>scope<TAB>name<TAB>type<TAB>line<TAB>col<TAB>id<TAB>kind
symbol<TAB><scope id><TAB><name><TAB><type><TAB><line><TAB><col><TAB><symbol id><TAB><variable|parameter|function>
function<TAB><symbol id><TAB><return type><TAB><comma-separated parameter types>
struct<TAB><symbol id><TAB><tag>
field<TAB><struct id><TAB><symbol id><TAB><name><TAB><type><TAB><line><TAB><col>
```
Scopes are listed in traversal order. The analyzer records primitive and struct-variable declarations, function names and signatures, parameters, and struct fields. It resolves names through enclosing scopes, permits shadowing in nested scopes, and reports duplicate declarations or undeclared names.

The initial type rules are: `int` and `char` may widen to `float`, `char` may widen to `int`, and other assignments/arguments/returns require matching types. Arithmetic uses numeric operands (`%` requires `int`); `aur`, `ya`, and `nahi` require `bool`; conditions require `bool`; ordering comparisons require numeric operands. Function calls check name, argument count, and argument types. Struct member access and array indexing are validated; array indexes must be `int`, and array sizes must be positive. Constant array bounds are not checked yet.

If any semantic errors are reported to stderr, neither output file is written.

## 6. Semantic output – `.typed`

The annotated parse tree is the first code-generation input. It preserves the `.parse` indentation and grammar nodes, adding inferred types to expression/non-terminal nodes and resolved symbol IDs to bound identifiers:
```
# CITU typed AST v1
# source: <path of the .citu file>
# Annotated parser tree: [type=...] and [symbol=<id> type=...]
PROGRAM
  ...
  EXPR [type=bool]
    ...
    'i' (id) @3:9 [symbol=4 type=int]
```
Use `citu semantic <parse_file> --typed-out <file>` to choose the typed-tree path. `-o <file>` continues to choose the symbol-table path; by default both files are written to `build/<name>.symbols` and `build/<name>.typed`.

## 7. Code generation output – `.tac`

The code generator reads `.typed` and writes three-address code to `.tac`:

```
# CITU three-address code v1
# source: <path of the .citu file>
# instruction<TAB>index<TAB>opcode<TAB>arg1<TAB>arg2<TAB>result
instruction<TAB>1<TAB>if_ge<TAB>x<TAB>5<TAB>$L1
instruction<TAB>2<TAB>add<TAB>x<TAB>1<TAB>$t1
instruction<TAB>3<TAB>move<TAB>$t1<TAB>-<TAB>x
instruction<TAB>4<TAB>goto<TAB>-<TAB>-<TAB>$L2
instruction<TAB>5<TAB>label<TAB>-<TAB>-<TAB>$L1
instruction<TAB>6<TAB>move<TAB>0<TAB>-<TAB>x
instruction<TAB>7<TAB>label<TAB>-<TAB>-<TAB>$L2
```

Use `citu codegen <typed_file> [-o tac_file]`; by default the output is
`build/<name>.tac`. Conditional opcodes `if_eq`, `if_ne`, `if_lt`, `if_le`,
`if_gt`, and `if_ge` jump to the target in `result` when the condition is true.
`goto` jumps unconditionally and `label` marks a target. `agar` supports one
relational comparison and an optional `warna` block, including `warna agar`
chains. `jabtak` and `liye` lower to labels and jumps; `nikalo` jumps to the
loop exit and `jari` jumps to the next loop test or update.

Functions use `func` (name and parameter count), `param_in` (parameter index
and local name), `param` (an outgoing argument value), `call` (function,
argument count, result or `-`), `return` (value or `-`), and `endfunc`.
The supported function subset has `int` or `void` return type and `int`
parameters. `alloc_array` records the size and variable; `load_index` and
`store_index` access array elements. `alloc_struct` names the struct tag and
variable; `load_field` and `store_field` access a field by its zero-based
integer slot. Code generation supports local `int` arrays, local structs with
scalar `int` fields, one-level array indexing and field access, simple
assignments, integer arithmetic, relational conditions, `agar`, `jabtak`,
`liye`, and function calls. Struct fields with other types, arrays inside
structs, nested aggregate access, logical `aur`/`ya`, and global variables are
not lowered yet. Unsupported constructs produce an error rather than being
silently omitted.

## 8. Planned for later phases
Optimization, assembly, object and executable outputs will follow the same one-file-in, one-file-out rule and be documented when implemented.
