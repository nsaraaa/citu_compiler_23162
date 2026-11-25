# Semantic analyzer examples

Run each file through the existing front-end and semantic commands:

```sh
bin/citu front docs/examples/semantic/valid_returns_and_lvalues.citu
bin/citu semantic build/valid_returns_and_lvalues.parse
```

The valid example should produce both `.symbols` and `.typed` output. The
following files should parse, then fail semantic analysis:

- `invalid_missing_return.citu`: one branch of a non-void function falls through.
- `invalid_lvalue.citu`: a scalar is indexed in a loop initializer, update, and
  `padho` input target.

For either invalid example, run `citu front` first, then pass its `.parse` file
to `citu semantic`.
