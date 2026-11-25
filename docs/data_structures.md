# Data Structures (Phase 01 – Lexer and Parser)

All code is C++17 in namespace `citu`, organised as classes with one responsibility each.

## 1. Overview

| Component | Source | Main data structures |
|---|---|---|
| Common | `src/common/` | `TokenType`, `Token`, `Diagnostic`, `DiagnosticList`, `TokenFile`, file helpers |
| Lexer | `src/lexer/` | `Lexer` (scanner state), keyword set, unsupported-construct map |
| Parser | `src/parser/` | `Production`, `Grammar` (FIRST/FOLLOW/table), `ParseNode`, `Parser` |
| Driver | `src/main.cpp` | command dispatch and file orchestration |

## 2. Token and token list
```cpp
enum class TokenType { KEYWORD, IDENTIFIER, INT_LITERAL, FLOAT_LITERAL,
                       CHAR_LITERAL, STRING_LITERAL, OPERATOR, PUNCTUATOR, END_OF_FILE };

struct Token {
    TokenType   type;     // lexical class
    std::string lexeme;   // exact source text (strings/chars keep their quotes)
    int line, col;        // 1-based source position
    std::string terminal() const; // grammar terminal: "id","intlit","floatlit","charlit","strlit","$",
                                  // or the lexeme itself for keywords/operators/punctuation
};
```
The **token list** is a `std::vector<Token>` in source order, always ending with one `END_OF_FILE` token. It is the lexer's output and (through a file) the parser's input.

## 3. Diagnostics
```cpp
struct Diagnostic { std::string stage; int line, col; std::string message; };
class DiagnosticList { void error(...); bool hasErrors(); size_t count(); void print(std::ostream&); };
```
A `std::vector<Diagnostic>` collects errors so the lexer can report many errors in one run. Output format: `file:line:col: error [stage]: message`.

## 4. Lexer
```cpp
class Lexer {
    std::string src_;               // entire source text
    size_t pos_; int line_, col_;   // cursor and position tracking
    DiagnosticList& diag_;
    std::vector<Token> tokenize();  // scanWord / scanNumber / scanString / scanChar / scanSymbol
};
```
- `std::unordered_set<std::string> kKeywords` – O(1) keyword recognition (23 keywords).
- `std::unordered_map<std::string,std::string> kUnsupported` – maps `karo` (do-while) and `class` to their error messages.
- Hand-written maximal-munch scanner (no regex); lookahead through `peek(offset)`.

## 5. Token file I/O
`TokenFile::write` / `TokenFile::read` serialise a `std::vector<Token>` to and from the `.tokens` file (see `intermediate_file_formats.md`). Lexemes are escaped (`\\`, `\n`, `\t`, `\r`) so each token fits on one line.

## 6. Grammar structures
```cpp
struct Production { int id; std::string lhs; std::vector<std::string> rhs; }; // empty rhs = epsilon

class Grammar {
    std::vector<Production> prods_;                               // numbered productions, 1-based
    std::set<std::string> nts_;                                   // non-terminal set
    std::vector<std::string> ntOrder_;                            // declaration order (for reports)
    std::string start_;                                           // start symbol
    std::map<std::string, std::set<std::string>> first_, follow_; // FIRST / FOLLOW sets
    std::map<std::string, std::map<std::string,int>> table_;      // LL(1) table: table_[NT][terminal] = production id
    std::vector<std::string> conflicts_;                          // LL(1) conflicts found
};
```
- Loaded from `docs/grammar/citu.grammar.txt` by `Grammar::load`; any symbol that never appears on a left-hand side is a terminal.
- FIRST and FOLLOW are computed by fixed-point iteration; the table is filled from them. A table cell assigned two different productions is recorded as a conflict and the compiler refuses to run.
- `lookup(nt, terminal)` is O(log n).

## 7. Parse tree
```cpp
struct ParseNode {
    std::string symbol;      // grammar symbol (non-terminal or terminal)
    std::string lexeme;      // matched text (terminals only)
    int line, col;           // source position (terminals only)
    int production;          // applied production id (non-terminals only)
    bool terminal;
    std::vector<std::unique_ptr<ParseNode>> children;  // owns the subtree
};
```
A concrete n-ary tree mirroring the derivation. An epsilon expansion is stored as a single child with symbol `eps`.

## 8. Parser
```cpp
class Parser {
    const Grammar& g_;
    DiagnosticList& diag_;
    // parse(): explicit stack std::vector<ParseNode*> (non-recursive predictive parsing)
};
```
- Predictive LL(1) with an **explicit stack** (no recursion), so deeply nested programs cannot overflow the call stack.
- Each step: pop the top; a terminal is matched against `Token::terminal()`; a non-terminal is expanded using the table entry for the lookahead, pushing the right-hand side in reverse.
- After parsing, `validateProgram` iteratively walks the tree to verify there is exactly one main block.

## 9. Semantic analyzer (initial)
`SemanticAnalyzer` reads a `ParseNode` reconstructed from the saved `.parse` file. It tracks parent-linked scopes and declared names, reports same-scope duplicates and undeclared variable/function uses, and writes the `.symbols` dump. Function parameters and loop initializers enter their appropriate scopes; nested blocks may shadow outer declarations.
