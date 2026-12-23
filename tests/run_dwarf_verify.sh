#!/bin/sh
# The debug information of assembly texts, checked by llvm-dwarfdump: each
# DIR/<triple>.<name>.s is assembled by clang for <triple> and
# `llvm-dwarfdump --verify` must report neither an error nor a warning.
# The unwind table (.eh_frame), which is not debug information, is removed
# first: llvm-dwarfdump resolves no s390x R_390_PC32 relocation in it and
# warns on clang's own objects too.  Without clang, llvm-dwarfdump or
# llvm-objcopy the check is skipped (a notice, success), and so is a triple
# the clang here does not assemble for.
#
# Usage: run_dwarf_verify.sh DIR [LABEL]
dir=$1
label=${2:-DWARF}
clang=clang
dwarfdump=llvm-dwarfdump
objcopy=llvm-objcopy
if ! command -v "$clang" >/dev/null 2>&1 || ! command -v "$dwarfdump" >/dev/null 2>&1 || ! command -v "$objcopy" >/dev/null 2>&1; then
    echo "  $label verify: skipped (no $clang, $dwarfdump or $objcopy)"
    exit 0
fi
passed=0
failed=0
skipped=0
for text in "$dir"/*.s; do
    [ -e "$text" ] || continue
    name=$(basename "$text" .s)
    triple=${name%%.*}
    object="${text%.s}.o"
    if ! printf '' | "$clang" --target="$triple" -c -x assembler - -o "$object" > /dev/null 2>&1; then
        skipped=$((skipped + 1))
    elif ! "$clang" --target="$triple" -c "$text" -o "$object" > "$object.log" 2>&1; then
        echo "  FAIL $name: not assembled"
        sed 's/^/    /' "$object.log" | head -5
        failed=$((failed + 1))
    elif ! "$objcopy" --remove-section=.eh_frame --remove-section=.rela.eh_frame "$object" > "$object.log" 2>&1; then
        echo "  FAIL $name: unwind table not removed"
        sed 's/^/    /' "$object.log" | head -5
        failed=$((failed + 1))
    elif "$dwarfdump" --verify "$object" > "$object.log" 2>&1 && ! grep -q -i -E '^(warning|error):' "$object.log"; then
        passed=$((passed + 1))
    else
        echo "  FAIL $name:"
        grep -i -E -A3 '^(warning|error):' "$object.log" | head -12 | sed 's/^/    /'
        failed=$((failed + 1))
    fi
    rm -f "$object" "$object.log"
done
echo "  $label verify: $passed passed, $failed failed, $skipped skipped (no assembler for the triple)"
test "$failed" -eq 0 && test "$passed" -gt 0
