#!/bin/sh
# The mainframe target names choose the linkage (Makefile, test-targets):
# s370-mvs, s370xa-mvs and s390-mvs the MVS OS linkage (the next save
# area's address at 76 in the 72-byte area), zarch-zos the z/OS one (the
# F4SA area, marked 'F4SA'), each -arena name ANVIL's arena (a frame
# above the caller's, no chained area).
#
# Usage: target_names.sh COBCY OUTPUT_DIR

COBCY=$1
OUT=$2
SRC=$(cd "$(dirname "$0")" && pwd)/exec/arithmetic/arithmetic.cob
mkdir -p "$OUT" || exit 1
failed=0

# check TARGET HAS LACKS: the output for TARGET holds HAS and not LACKS.
check()
{
    if ! "$COBCY" --target="$1" -O2 -o "$OUT/target_names.s" "$SRC" >"$OUT/target_names.log" 2>&1; then
        echo "  --target=$1: compilation failed"
        cat "$OUT/target_names.log"
        failed=1
        return
    fi
    if ! grep -qF "$2" "$OUT/target_names.s"; then
        echo "  --target=$1: no '$2'"
        failed=1
    fi
    if grep -qF "$3" "$OUT/target_names.s"; then
        echo "  --target=$1: '$3'"
        failed=1
    fi
}

for target in s370-mvs s370xa-mvs s390-mvs; do
    check $target "L     R15,76(,R13)" "C6F4E2C1"
done
check zarch-zos "MVC   4(4,R15),=X'C6F4E2C1'" "L     R15,76(,R13)"
for target in s370-arena s370xa-arena s390-arena; do
    check $target "LR    R11,R13" "L     R15,76(,R13)"
done
check zarch-arena "LGR   R11,R13" "C6F4E2C1"

if [ $failed -ne 0 ]; then
    exit 1
fi
echo "cobcy mainframe target names: OK"
