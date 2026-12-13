# Intermediate File Formats

Each compiler stage reads saved files and writes its output file. Most stages
have one input; the linker accepts multiple saved object files. Default output
location is `build/`.

| Stage | Input | Output | Command |
|---|---|---|---|
| Lexer | `<name>.citu` | `build/<name>.tokens` | `citu lex` |
| Parser | `build/<name>.tokens` + `docs/grammar/citu.grammar.txt` | `build/<name>.parse` (+ optional `build/<name>.trace`) | `citu parse` |
| Semantic analysis | `build/<name>.parse` | `build/<name>.symbols`, `build/<name>.typed` | `citu semantic` |
| Lexer + Parser | `<name>.citu` | all of the above | `citu front` |
| Code generation | `build/<name>.typed` | `build/<name>.s` | `citu codegen` |
| Object generation | `build/<name>.s` | `build/<name>.o` (Mach-O arm64 relocatable object) | `citu assemble` |
| Linking | One or more `build/*.o` files | `build/<name>` (Mach-O arm64 executable) | `citu link` |
| End-to-end build | `<name>.citu` | all intermediate files and executable | `citu build` |
| Grammar tool | `docs/grammar/citu.grammar.txt` | report file | `citu grammar` |

Errors are not written to intermediate files. Lexer, parser, and semantic
diagnostics use `file:line:col: error [stage]: message`; assembler and linker
tool errors are printed to stderr. Exit codes: `0` success, `1` source or tool
failure, `2` usage error, `3` grammar problem.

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

## 7. Code generation output – `.s`

The code generator reads the semantic stage's `.typed` tree and writes
macOS ARM64 (AArch64) assembly to a plain-text `.s` file. The file contains
GNU/Clang assembler directives, labels, and one assembly instruction per line;
it starts with a source comment and `__TEXT,__text` section directive. For
example, a function begins with a global `_name` symbol and an AArch64 stack
frame prologue. The compiler's instruction records are internal only and are
not written to an intermediate TAC file.

Code generation applies a small algebraic peephole before emitting assembly:
addition or subtraction by zero and multiplication by one reuse the existing
operand, while multiplication by zero becomes the constant zero. These cases
remove the corresponding arithmetic instruction from the generated assembly.
When both operands of an integer arithmetic operation are constants, code
generation also folds them to one constant, provided the result fits in a
signed 32-bit integer. Division by zero and overflowing folds are left intact.
Multiplication by a positive power of two is strength-reduced to an AArch64
left shift; for example, `x * 8` becomes an instruction such as
`lsl w11, w9, #3`.
Division by one reuses the original value. Division by a positive power of two
uses arithmetic shifts with a sign correction, preserving integer division's
rounding toward zero for negative operands.
Repeated arithmetic expressions in one straight-line region reuse the earlier
temporary; the cache is cleared at writes, calls, memory accesses, and control
flow boundaries. Remainder by one is folded to zero.
After lowering, local constants are propagated within straight-line regions,
allowing expressions and comparisons that become constant to be folded before
assembly is written.
For Apple M1's AArch64 instruction set, a product used only by the immediately
following addition is combined into one `madd` instruction when possible.
Conditional comparisons against encodable nonnegative constants use AArch64's
immediate `cmp` form, avoiding a separate constant load into another register.
Equality checks against zero use `cbz` or `cbnz`, combining the test and branch
into one instruction.
Leaf functions avoid saving and restoring the link register; when they need no
stack slots, they also omit the stack frame entirely.
Assignments of a variable to itself (`x = x`) are also removed before
assembly emission because they do not change the variable's value.
Comparisons between integer constants are folded too: an always-true branch
becomes an unconditional jump, and an always-false branch is omitted.
Instructions after an unconditional jump or return are removed up to the next
label. Array reads and writes with a constant index use a direct frame-relative
memory operand when its offset fits the AArch64 load/store encoding, avoiding
the separate index and address calculation instructions.

Use `citu codegen <typed_file> [-o assembly_file]`; by default the output is
`build/<name>.s`. This code generation slice supports local integer scalars,
integer arrays, structs with scalar integer fields, one-level array indexing
and field access, integer arithmetic, relational conditions, `agar`,
`jabtak`, `liye`, and calls to functions with integer parameters and `int` or
`void` return types. Generated assembly uses the platform AArch64 calling
convention for up to eight integer arguments. Unsupported constructs produce
a code generation error rather than being silently omitted.

## 8. Object generation output – `.o`

The assembler stage reads the saved `.s` assembly file and invokes Apple's
Clang assembler for `arm64`. It writes a standard Mach-O 64-bit relocatable
object file. This is a binary format, not a custom text file; it contains
sections, symbols, and relocation records for the linker.

Use `citu assemble <assembly_file> [-o object_file]`; by default the output is
`build/<name>.o`. For example:

```text
citu assemble build/pipeline_demo.s
[assemble] OK  Mach-O arm64 object -> build/pipeline_demo.o
```

The object can be inspected with macOS tools such as `file`, `otool -hv`, and
`nm`. Linking the object into an executable is the next stage.

## 9. Linker output – executable

The linker reads one or more saved Mach-O 64-bit ARM64 relocatable object
files (`.o`) and writes one Mach-O 64-bit ARM64 executable. These are standard
binary Mach-O formats; this stage does not define a custom text representation
or serialize the executable as text. The command invokes Apple's Clang driver,
which calls the system linker and supplies the normal macOS startup/runtime
pieces. The output can be identified with `file` and run directly.

Use `citu link <object_file>... [-o executable]`. With no `-o`, the output is
`build/<name>`, using the first object's filename stem. For example:

```text
citu link build/pipeline_demo.o
[link] OK  Mach-O arm64 executable -> build/pipeline_demo
```

Multiple objects can be provided as separate file arguments:

```text
citu link build/main.o build/math.o -o build/program
```

Each input must be an existing regular file. The linker rejects a missing
input, an output path that resolves to one of the input objects, or a missing
object list. A missing object list is a usage error (exit code `2`); input,
output-path, and Clang linker failures return exit code `1`. Clang's diagnostics
for unresolved symbols, incompatible architectures, or unavailable toolchain
components are printed to stderr. Successful linking prints the output path.

## 10. End-to-end pipeline

Use `citu build <program.citu> [--out-dir dir] [-o executable] [--trace]
[--grammar file]` to run the saved-file pipeline:

```text
source.citu
  -> source.tokens
  -> source.parse
  -> source.symbols and source.typed
  -> source.s
  -> source.o
  -> source (Mach-O arm64 executable)
```

The default output directory is `build/`. Each phase reads the previous
phase's file from that directory; no phase receives the previous phase's data
through an in-memory pipeline. `--trace` additionally writes
`<out-dir>/<name>.trace`, and `-o` chooses the final executable path. The build
stops on the first failing stage and returns that stage's error code.
