# CITU Compiler

CITU is a C++17 compiler front end for the CITU language. It currently provides a
lexer, an LL(1) parser, grammar analysis, and intermediate-file output.

## Build

```sh
mkdir -p bin
g++ -std=c++17 -Isrc \
  src/main.cpp \
  src/common/TokenFile.cpp \
  src/lexer/Lexer.cpp \
  src/parser/Grammar.cpp \
  src/parser/Parser.cpp \
  -o bin/citu
```

## Run

```sh
bin/citu lex docs/examples/program.citu
bin/citu parse build/program.tokens
bin/citu front docs/examples/program.citu --trace
bin/citu grammar -o build/grammar_report.txt
```

Run `bin/citu` without arguments to show all available commands and options.

## Documentation

- [Data structures](docs/data_structures.md)
- [Intermediate file formats](docs/intermediate_file_formats.md)
- [Grammar](docs/grammar/citu.grammar.txt)
- [Example source](docs/examples/program.citu)
