#!/bin/sh
# The mainframe target names choose the linkage (tests.mk, test-driver):
# s370-mvs, s370xa-mvs and s390-mvs the MVS OS linkage (the next save
# area's address at 76 in the 72-byte area, the caller's chained at 4),
# zarch-zos the z/OS one (F4SA: the next area at 136, the caller's at
# 128, the area marked 'F4SA'), each -arena name ANVIL's arena (a frame
# above the caller's, no chained area); under the OS linkage the headers
# declare PDPCLIB's standard streams, which the arena's do not, and their
# names spell as GCCMVS spells them on every form (__gtout is @@GTOUT).
#
# Usage: target_names.sh MCC OUTPUT_DIR

MCC=$1
OUT=$2
mkdir -p "$OUT" || exit 1
SRC=$OUT/target_names.c
printf 'int callee(int);\nint caller(int x) { return callee(x) + 1; }\n' > "$SRC"
STREAMS=$OUT/target_streams.c
printf '#include <stdio.h>\nint put(void) { return fputs("x", stdout); }\n' > "$STREAMS"
INCLUDES=$(cd "$(dirname "$0")/../../includes" && pwd)
failed=0

# check TARGET HAS LACKS [SOURCE]: the output for TARGET holds HAS and not LACKS.
check()
{
    if ! "$MCC" --target="$1" -O2 -I "$INCLUDES" -o "$OUT/target_names.s" "${4:-$SRC}" 2>"$OUT/target_names.err"; then
        echo "  --target=$1: compilation failed"
        cat "$OUT/target_names.err"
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
    check $target "L     R15,76(,R13)" "LR    R11,R13"
    check $target "EXTRN @@GTOUT" "STDOUT" "$STREAMS"
    check $target "EXTRN @@GTOUT" "__GTOUT" "$STREAMS"
done
check zarch-zos "MVC   4(4,R15),=X'C6F4E2C1'" "LGR   R11,R13"
for target in s370-arena s370xa-arena s390-arena; do
    check $target "LR    R11,R13" "76(,R13)"
    check $target "STDOUT" "GTOUT" "$STREAMS"
done
check zarch-arena "LGR   R11,R13" "C6F4E2C1"

if [ $failed -ne 0 ]; then
    exit 1
fi
echo "  mainframe target names: OK"
