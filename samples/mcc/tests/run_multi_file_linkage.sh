#!/bin/sh
# Linkage across the units of one compilation (tests/multi_file_linkage):
# MCC compiles the three units together on every target at -O0 and -O2;
# clang assembles the GNU targets' output, and on the host's target
# (tests/host_arch.sh), and i386 on an x86-64 host, the program runs and
# prints what clang's build of the same sources prints (tests/run_qemu.py
# --corpus runs it on the others under qemu).
# The HLASM targets are only compiled.  conflict.c, block_conflict.c,
# kind_conflict.c and record_conflict.c after second.c must be rejected: a
# unit that declares a name external then static, at file or block scope,
# conflicts, and so do a function declaration that names an object through
# its linkage and an object declared with a record type of the same tag and
# other members.
# Usage: run_multi_file_linkage.sh MCC OUTPUT_DIR
MCC=$1
OUTPUT_DIR=$2
SCRIPT_DIR=$(cd "$(dirname "$0")" && pwd)
SOURCES="$SCRIPT_DIR/multi_file_linkage/first.c $SCRIPT_DIR/multi_file_linkage/second.c $SCRIPT_DIR/multi_file_linkage/third.c"
INCLUDES="$SCRIPT_DIR/../includes"
rm -rf "$OUTPUT_DIR"
mkdir -p "$OUTPUT_DIR" || exit 1
failures=0
. "$SCRIPT_DIR/../../../tests/host_arch.sh"

# target:triple
TARGETS="x86_64:x86_64-linux-gnu x86:i386-linux-gnu x86_64_windows:x86_64-windows-gnu arm64:aarch64-linux-gnu
arm64_macos:arm64-apple-macos ppc32:powerpc-linux-gnu ppc64:powerpc64-linux-gnu ppc64le:powerpc64le-linux-gnu
zarch: s390: s370: s370_xa:"

for target in $TARGETS; do
    arch=${target%%:*}
    triple=${target#*:}
    # The clang flags that link and run it here ("-": it does not run here).
    run=-
    if [ "$arch" = "$host_arch" ]; then
        run=
    elif [ "$arch" = x86 ] && [ "$host_arch" = x86_64 ]; then
        run=-m32
    fi
    for level in -O0 -O2; do
        out="$OUTPUT_DIR/$arch$level"
        if ! "$MCC" -arch="$arch" $level -std=c99 -I "$INCLUDES" -o "$out.s" $SOURCES > "$out.log" 2>&1; then
            echo "  FAIL multi_file_linkage $arch $level: not compiled"
            failures=$((failures + 1))
            continue
        fi
        [ -n "$triple" ] || continue
        if ! clang --target="$triple" -c "$out.s" -o "$out.o" 2>> "$out.log"; then
            echo "  FAIL multi_file_linkage $arch $level: not assembled"
            failures=$((failures + 1))
            continue
        fi
        [ "$run" = - ] && continue
        if ! clang $run $(mcc_link_flags "$arch" "") -o "$out" "$out.s" 2>> "$out.log" || ! clang $run -std=c99 -w -o "$out.ref" $SOURCES 2>> "$out.log" ||
           [ "$("$out")" != "$("$out.ref")" ]; then
            echo "  FAIL multi_file_linkage $arch $level: output differs from clang's"
            failures=$((failures + 1))
        fi
    done
done
# unit:the diagnostic it must give after second.c.
CONFLICTS="conflict:conflicting linkage for variable 'count'
block_conflict:static declaration of 'count' follows a block-scope declaration with external linkage
kind_conflict:'count' declared as a function, though it names an object through its linkage
record_conflict:conflicting types for variable 'shared'"
while IFS= read -r conflict; do
    unit=${conflict%%:*}
    expected=${conflict#*:}
    if "$MCC" -std=c99 -I "$INCLUDES" -o "$OUTPUT_DIR/$unit.s" "$SCRIPT_DIR/multi_file_linkage/second.c" \
            "$SCRIPT_DIR/multi_file_linkage/$unit.c" > "$OUTPUT_DIR/$unit.log" 2>&1 ||
       ! grep -qF "$expected" "$OUTPUT_DIR/$unit.log"; then
        echo "  FAIL multi_file_linkage: $unit.c is not rejected with: $expected"
        failures=$((failures + 1))
    fi
done <<EOF_CONFLICTS
$CONFLICTS
EOF_CONFLICTS
case " $TARGETS " in
    *[[:space:]]"$host_arch:"*) ;;
    *) echo "  [skip] multi_file_linkage run: this host's target (${host_arch:-none}) is not among those run here" ;;
esac
[ $failures -eq 0 ] && echo "  multi_file_linkage: every target compiles, the host's prints clang's output, the conflicting units are rejected"
[ $failures -eq 0 ]
