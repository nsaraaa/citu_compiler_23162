#!/usr/bin/env bash

set -u

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TARGET="${1:-bin/citu}"
if [[ "$TARGET" != /* ]]; then
	TARGET="$ROOT_DIR/$TARGET"
fi
TEMP_DIR="$(mktemp -d "${TMPDIR:-/tmp}/citu-linker-test.XXXXXX")"

cleanup() {
	rm -rf "$TEMP_DIR"
}
trap cleanup EXIT

fail() {
	echo "FAIL: $1" >&2
	exit 1
}

if [[ ! -x "$TARGET" ]]; then
	fail "compiler not found or not executable: $TARGET"
fi

SOURCE="$ROOT_DIR/docs/examples/codegen/pipeline_demo.citu"

"$TARGET" lex "$SOURCE" -o "$TEMP_DIR/demo.tokens" >/dev/null || fail "lex sample program"
"$TARGET" parse "$TEMP_DIR/demo.tokens" -o "$TEMP_DIR/demo.parse" >/dev/null || fail "parse sample program"
"$TARGET" semantic "$TEMP_DIR/demo.parse" -o "$TEMP_DIR/demo.symbols" \
	--typed-out "$TEMP_DIR/demo.typed" >/dev/null || fail "analyze sample program"
"$TARGET" codegen "$TEMP_DIR/demo.typed" -o "$TEMP_DIR/demo.s" >/dev/null || fail "generate sample assembly"
"$TARGET" assemble "$TEMP_DIR/demo.s" -o "$TEMP_DIR/demo.o" >/dev/null || fail "assemble sample object"
"$TARGET" link "$TEMP_DIR/demo.o" -o "$TEMP_DIR/demo" >/dev/null || fail "link sample executable"

file_info="$(file "$TEMP_DIR/demo")"
if ! grep -Eq 'Mach-O 64-bit executable arm64' <<< "$file_info"; then
	fail "linked output is not a Mach-O ARM64 executable: $file_info"
fi
echo "PASS: linker produces a Mach-O ARM64 executable"

if "$TEMP_DIR/demo"; then
	echo "PASS: linked sample executable runs successfully"
else
	status=$?
	fail "linked sample executable exited with status $status"
fi

if "$TARGET" link "$TEMP_DIR/missing.o" -o "$TEMP_DIR/missing" \
	>"$TEMP_DIR/missing.log" 2>&1; then
	fail "link unexpectedly accepted a missing object file"
else
	status=$?
	if [[ "$status" -ne 1 ]] || ! grep -q "object input is not a readable file" "$TEMP_DIR/missing.log"; then
		cat "$TEMP_DIR/missing.log" >&2
		fail "missing object did not produce the expected linker error"
	fi
fi
echo "PASS: linker reports a missing object file"

cat > "$TEMP_DIR/unresolved.s" <<'ASM'
.section __TEXT,__text,regular,pure_instructions
.globl _main
.p2align 2
_main:
    bl _citu_link_test_missing_symbol
    mov w0, #0
    ret
ASM

"$TARGET" assemble "$TEMP_DIR/unresolved.s" -o "$TEMP_DIR/unresolved.o" \
	>/dev/null || fail "assemble unresolved-symbol fixture"
if "$TARGET" link "$TEMP_DIR/unresolved.o" -o "$TEMP_DIR/unresolved" \
	>"$TEMP_DIR/unresolved.log" 2>&1; then
	fail "link unexpectedly accepted an unresolved symbol"
else
	status=$?
	if [[ "$status" -ne 1 ]] || ! grep -q "citu_link_test_missing_symbol" "$TEMP_DIR/unresolved.log"; then
		cat "$TEMP_DIR/unresolved.log" >&2
		fail "unresolved symbol did not produce the expected linker error"
	fi
fi
echo "PASS: linker reports an unresolved symbol"

echo "All linker tests passed."
