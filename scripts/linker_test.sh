#!/usr/bin/env bash

set -u

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TARGET="${1:-bin/citu}"
if [[ "$TARGET" != /* ]]; then
	TARGET="$ROOT_DIR/$TARGET"
fi

mkdir -p "$ROOT_DIR/build"
RUN_DIR="$(mktemp -d "$ROOT_DIR/build/linker-test.XXXXXX")"
REPORT="$RUN_DIR/report.txt"
SOURCE="$ROOT_DIR/docs/examples/codegen/pipeline_demo.citu"

say() {
	printf '%s\n' "$*" | tee -a "$REPORT"
}

fail() {
	say "    FAIL: $1"
	say "    Report preserved at: $REPORT"
	exit 1
}

run_stage() {
	label="$1"
	shift
	say ""
	say "$label"
	printf '    Command:' | tee -a "$REPORT"
	printf ' %q' "$@" | tee -a "$REPORT"
	say ""
	if output="$("$@" 2>&1)"; then
		status=0
	else
		status=$?
	fi
	if [[ -n "$output" ]]; then
		printf '%s\n' "$output" | tee -a "$REPORT"
	fi
	if [[ "$status" -ne 0 ]]; then
		fail "$label failed with exit status $status"
	fi
}

if [[ ! -x "$TARGET" ]]; then
	echo "FAIL: compiler not found or not executable: $TARGET" >&2
	exit 1
fi

cat > "$REPORT" <<EOF
============================================================
                 CITU LINKER TEST RUN
============================================================

Input program: $SOURCE
Preserved run directory: $RUN_DIR
Report file: $REPORT
Target: macOS ARM64 (Apple Silicon)
EOF
cat "$REPORT"

run_stage "[1] LEXICAL ANALYSIS" \
	"$TARGET" lex "$SOURCE" -o "$RUN_DIR/demo.tokens"
say "    Token file: $RUN_DIR/demo.tokens"
say "    Tokens generated (excluding EOF): $(awk '!/^#/ && NF && $5 != "EOF" { count++ } END { print count+0 }' "$RUN_DIR/demo.tokens")"
say "    Token records stored (including EOF): $(awk '!/^#/ && NF { count++ } END { print count+0 }' "$RUN_DIR/demo.tokens")"
say "    Token file excerpt:"
sed -n '1,14p' "$RUN_DIR/demo.tokens" | tee -a "$REPORT"

run_stage "[2] SYNTAX ANALYSIS" \
	"$TARGET" parse "$RUN_DIR/demo.tokens" -o "$RUN_DIR/demo.parse"
say "    Parse tree file: $RUN_DIR/demo.parse"
say "    Parse tree excerpt:"
sed -n '1,24p' "$RUN_DIR/demo.parse" | tee -a "$REPORT"

run_stage "[3] SEMANTIC ANALYSIS" \
	"$TARGET" semantic "$RUN_DIR/demo.parse" -o "$RUN_DIR/demo.symbols" \
	--typed-out "$RUN_DIR/demo.typed"
say "    Symbol table: $RUN_DIR/demo.symbols"
say "    Typed tree: $RUN_DIR/demo.typed"
say "    Symbol table contents:"
cat "$RUN_DIR/demo.symbols" | tee -a "$REPORT"

run_stage "[4] CODE GENERATION AND CURRENT OPTIMIZATIONS" \
	"$TARGET" codegen "$RUN_DIR/demo.typed" -o "$RUN_DIR/demo.s"
say "    Assembly file: $RUN_DIR/demo.s"
say "    Simple and ARM64 optimizations are currently applied inside code generation."
say "    Generated assembly:"
cat "$RUN_DIR/demo.s" | tee -a "$REPORT"

run_stage "[5] OBJECT GENERATION" \
	"$TARGET" assemble "$RUN_DIR/demo.s" -o "$RUN_DIR/demo.o"
say "    Object file format: $(file "$RUN_DIR/demo.o")"

run_stage "[6] LINKING" \
	"$TARGET" link "$RUN_DIR/demo.o" -o "$RUN_DIR/demo"
say "    Executable format: $(file "$RUN_DIR/demo")"
if ! file "$RUN_DIR/demo" | grep -Eq 'Mach-O 64-bit executable arm64'; then
	fail "linked output is not a Mach-O ARM64 executable"
fi

say ""
say "[7] RUNNING EXECUTABLE"
if program_output="$("$RUN_DIR/demo" 2>&1)"; then
	program_status=0
else
	program_status=$?
fi
say "    Exit status: $program_status"
if [[ -n "$program_output" ]]; then
	say "    Program output:"
	printf '%s\n' "$program_output" | tee -a "$REPORT"
else
	say "    Program output: <no stdout; this sample program is silent>"
fi
if [[ "$program_status" -ne 0 ]]; then
	fail "sample executable returned a nonzero exit status"
fi

say ""
say "[8] MISSING OBJECT FILE ERROR CASE"
if missing_output="$("$TARGET" link "$RUN_DIR/missing.o" -o "$RUN_DIR/missing" 2>&1)"; then
	fail "link unexpectedly accepted a missing object file"
else
	missing_status=$?
fi
printf '%s\n' "$missing_output" | tee -a "$REPORT"
if [[ "$missing_status" -ne 1 ]] ||
	! grep -q "object input is not a readable file" <<< "$missing_output"; then
	fail "missing object did not produce the expected error"
fi
say "    PASS: missing object file was rejected (exit $missing_status)"

say ""
say "[9] UNRESOLVED SYMBOL ERROR CASE"
cat > "$RUN_DIR/unresolved.s" <<'ASM'
.section __TEXT,__text,regular,pure_instructions
.globl _main
.p2align 2
_main:
    bl _citu_link_test_missing_symbol
    mov w0, #0
    ret
ASM
run_stage "    Assembling unresolved-symbol fixture" \
	"$TARGET" assemble "$RUN_DIR/unresolved.s" -o "$RUN_DIR/unresolved.o"
if unresolved_output="$("$TARGET" link "$RUN_DIR/unresolved.o" \
	-o "$RUN_DIR/unresolved" 2>&1)"; then
	fail "link unexpectedly accepted an unresolved symbol"
else
	unresolved_status=$?
fi
printf '%s\n' "$unresolved_output" | tee -a "$REPORT"
if [[ "$unresolved_status" -ne 1 ]] ||
	! grep -q "citu_link_test_missing_symbol" <<< "$unresolved_output"; then
	fail "unresolved symbol did not produce the expected error"
fi
say "    PASS: unresolved symbol was reported (exit $unresolved_status)"

say ""
say "[10] END-TO-END BUILD COMMAND"
PIPELINE_DIR="$RUN_DIR/full-pipeline"
run_stage "    Running citu build" \
	"$TARGET" build "$SOURCE" --out-dir "$PIPELINE_DIR"
for artifact in .tokens .parse .symbols .typed .s .o; do
	if [[ ! -f "$PIPELINE_DIR/pipeline_demo$artifact" ]]; then
		fail "end-to-end build did not produce $PIPELINE_DIR/pipeline_demo$artifact"
	fi
done
if [[ ! -f "$PIPELINE_DIR/pipeline_demo" ]] ||
	! file "$PIPELINE_DIR/pipeline_demo" | grep -Eq 'Mach-O 64-bit executable arm64'; then
	fail "end-to-end build did not produce a Mach-O ARM64 executable"
fi
if ! "$PIPELINE_DIR/pipeline_demo"; then
	fail "end-to-end executable failed to run"
fi
say "    PASS: citu build saved all intermediate files and ran its executable"

say ""
say "============================================================"
say "                   COMPILATION SUMMARY"
say "============================================================"
say "Lexer                  PASS"
say "Parser                 PASS"
say "Semantic Analysis      PASS"
say "Code Generation        PASS"
say "Object Generation      PASS"
say "Linker                 PASS"
say "Executable Run         PASS (exit $program_status)"
say "Missing Object Check   PASS"
say "Unresolved Symbol      PASS"
say "End-to-End Build       PASS"
say ""
say "Generated files:"
say "    $RUN_DIR/demo.tokens"
say "    $RUN_DIR/demo.parse"
say "    $RUN_DIR/demo.symbols"
say "    $RUN_DIR/demo.typed"
say "    $RUN_DIR/demo.s"
say "    $RUN_DIR/demo.o"
say "    $RUN_DIR/demo  (executable)"
say "    $RUN_DIR/unresolved.s and $RUN_DIR/unresolved.o  (error fixture)"
say "    $PIPELINE_DIR/  (outputs from citu build)"
say "    $REPORT"
say ""
say "Generated files are preserved in: $RUN_DIR"
say "Detailed report: $REPORT"
say "============================================================"
