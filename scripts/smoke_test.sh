#!/usr/bin/env bash

set -u

TARGET="${1:-bin/citu}"
VALID_SOURCE="docs/examples/program.citu"
INVALID_DIR="docs/examples/invalid"
GRAMMAR="docs/grammar/citu.grammar.txt"
TEMP_DIR="$(mktemp -d "${TMPDIR:-/tmp}/citu-smoke-test.XXXXXX")"

cleanup() {
	rm -rf "$TEMP_DIR"
}
trap cleanup EXIT

pass_count=0

fail() {
	echo "FAIL: $1" >&2
	exit 1
}

expect_status() {
	expected="$1"
	label="$2"
	shift 2

	"$@" >/dev/null 2>&1
	actual="$?"
	if [ "$actual" -ne "$expected" ]; then
		fail "$label: expected exit code $expected, got $actual"
	fi
	pass_count=$((pass_count + 1))
	echo "PASS: $label (exit $actual)"
}

if [ ! -x "$TARGET" ]; then
	fail "compiler not found or not executable: $TARGET"
fi

mkdir -p "$TEMP_DIR/front"

expect_status 0 "lex valid program" \
	"$TARGET" lex "$VALID_SOURCE" -o "$TEMP_DIR/program.tokens"

expect_status 0 "parse valid token stream" \
	"$TARGET" parse "$TEMP_DIR/program.tokens" \
	-o "$TEMP_DIR/program.parse" --grammar "$GRAMMAR"

expect_status 0 "front valid program" \
	"$TARGET" front "$VALID_SOURCE" \
	--out-dir "$TEMP_DIR/front" --trace --grammar "$GRAMMAR"

expect_status 0 "semantic analysis reads parse file" \
	"$TARGET" semantic "$TEMP_DIR/front/program.parse" -o "$TEMP_DIR/program.symbols"
if ! grep -q $'\ti\tint\t' "$TEMP_DIR/program.symbols" ||
   ! grep -q $'\tmain$' "$TEMP_DIR/program.symbols"; then
	fail "semantic output is missing the main-scope int declaration"
fi
pass_count=$((pass_count + 1))
echo "PASS: semantic output contains main-scope int declaration"

expect_status 0 "grammar report" \
	"$TARGET" grammar -o "$TEMP_DIR/grammar.txt" --grammar "$GRAMMAR"

if ! grep -q "^LL(1) CONFLICTS: none$" "$TEMP_DIR/grammar.txt"; then
	fail "grammar report contains LL(1) conflicts"
fi
pass_count=$((pass_count + 1))
echo "PASS: grammar has no LL(1) conflicts"

found_invalid=0
for source in "$INVALID_DIR"/*.citu; do
	if [ ! -f "$source" ]; then
		continue
	fi
	found_invalid=$((found_invalid + 1))
	expect_status 1 "reject invalid program $source" \
		"$TARGET" front "$source" --out-dir "$TEMP_DIR/front"
done

if [ "$found_invalid" -eq 0 ]; then
	fail "no invalid programs found in $INVALID_DIR"
fi

"$TARGET" lex "$INVALID_DIR/test3.citu" -o "$TEMP_DIR/test3.tokens" >/dev/null 2>&1
test3_lex_status="$?"
if [ "$test3_lex_status" -eq 0 ]; then
	expect_status 1 "parse syntactically invalid token stream" \
		"$TARGET" parse "$TEMP_DIR/test3.tokens" \
		-o "$TEMP_DIR/test3.parse" --grammar "$GRAMMAR"
else
	expect_status 1 "lex syntactically invalid program" \
		"$TARGET" lex "$INVALID_DIR/test3.citu" -o "$TEMP_DIR/test3.tokens"
fi

expect_status 2 "missing command usage error" \
	"$TARGET"

expect_status 2 "unknown command usage error" \
	"$TARGET" unknown

echo "All $pass_count smoke tests passed."
