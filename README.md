# CITU Compiler

CITU is a C++17 compiler front end for the CITU language. It currently provides a
lexer, an LL(1) parser, grammar analysis, and intermediate-file output.

## Build

```sh
make
```

## Test

```sh
make test
```

The automated smoke test covers valid lexer, parser, front-end, and grammar
invocations, invalid examples, LL(1) grammar conflicts, and command exit codes.

Remove generated binaries and build output with:

```sh
make clean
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
