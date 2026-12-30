#!/bin/sh
# The debug information of assembly texts, checked by llvm-dwarfdump: each
# DIR/<triple>.<name>.s is assembled by clang for <triple> and
# `llvm-dwarfdump --verify` must report neither an error nor a warning.
# The unwind table (.eh_frame), which is not debug information, is removed
# first: llvm-dwarfdump resolves no s390x R_390_PC32 relocation in it and
# warns on clang's own objects too.  Without clang, llvm-dwarfdump or
# llvm-objcopy (tests/host_arch.sh's llvm_tool finds them) the check is
# skipped (a notice, success), and so is a triple the clang here does not
# assemble for, and m68k: its text is in GNU as syntax, which a clang with
# an m68k target does not read (`|` comments), and llvm-dwarfdump resolves no
# R_68K_32 relocation (R140 reads m68k's rows with GNU objdump instead).
#
# Usage: run_dwarf_verify.sh DIR [LABEL]
dir=$1
label=${2:-DWARF}
host_arch_dir=$(dirname "$0")
. "$host_arch_dir/host_arch.sh"
clang=clang
dwarfdump=$(llvm_tool llvm-dwarfdump)
objcopy=$(llvm_tool llvm-objcopy)
if ! command -v "$clang" >/dev/null 2>&1 || [ -z "$dwarfdump" ] || [ -z "$objcopy" ]; then
    echo "  $label verify: skipped (no clang, llvm-dwarfdump or llvm-objcopy)"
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
    if [ "${triple%%-*}" = m68k ] || ! printf '' | "$clang" --target="$triple" -c -x assembler - -o "$object" > /dev/null 2>&1; then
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
echo "  $label verify: $passed passed, $failed failed, $skipped skipped (m68k, or no assembler for the triple)"
test "$failed" -eq 0 && test "$passed" -gt 0
