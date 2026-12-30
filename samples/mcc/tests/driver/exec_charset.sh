#!/bin/sh
# -fexec-charset over exec_charset.c: the MVS and z/OS targets write plain
# literals in IBM-1047 ('\n' the NL character 0x15), -fexec-charset=IBM-037
# and UTF-8 change that; #if reads character constants in UTF-8 (the
# literal exists), octal and hexadecimal escapes keep their byte, u8
# literals stay UTF-8, __func__, __FILE__ and a stringified argument
# follow the set and s390x Linux stays UTF-8.  A source character in a
# character constant is its code point in the set.  A character outside
# the set (or, in UTF-8, of more than one byte in a character constant) and an
# unknown set name are errors.  A source byte that is no UTF-8 character
# stays where the set is UTF-8 and is an error in EBCDIC, in a string
# literal (an escape's byte never completing a character) as in a
# character constant.
#
# Usage: exec_charset.sh MCC OUTPUT_DIR

MCC=$1
OUT=$2
SRC=$(cd "$(dirname "$0")" && pwd)/exec_charset.c
mkdir -p "$OUT" || exit 1
failed=0

# expect FLAGS TEXT...: the output of $SOURCE (exec_charset.c by default)
# holds each TEXT.
expect()
{
    flags=$1
    shift
    # The flags are words: split on purpose.
    # shellcheck disable=SC2086
    if ! "$MCC" -std=c11 $flags -o "$OUT/exec_charset.s" "${SOURCE:-$SRC}" 2>"$OUT/exec_charset.err"; then
        echo "  -fexec-charset ($flags): compilation failed"
        cat "$OUT/exec_charset.err"
        failed=1
        return
    fi
    for text in "$@"; do
        if ! grep -qF "$text" "$OUT/exec_charset.s"; then
            echo "  -fexec-charset ($flags): no '$text'"
            failed=1
        fi
    done
}

# refuse FLAGS MESSAGE SOURCE: the compilation fails, saying MESSAGE.
refuse()
{
    # shellcheck disable=SC2086
    if "$MCC" -std=c11 $1 -o "$OUT/exec_charset_bad.s" "$3" 2>"$OUT/exec_charset.err"; then
        echo "  -fexec-charset ($1): FALSE GREEN"
        failed=1
    elif ! grep -qF "$2" "$OUT/exec_charset.err"; then
        echo "  -fexec-charset ($1): no message '$2'"
        cat "$OUT/exec_charset.err"
        failed=1
    fi
}

# 'a', '\x41' and '\n'; u8"[" after "a", u8"A[\n"; the plain literal; __func__; SPELL(a"\x41"); __FILE__.
for target in s370-mvs zarch-zos s390-arena; do
    expect "--target=$target" "DC    X'00000081'" "DC    X'00000041'" "DC    X'00000015'" "DC    X'615B00'" "DC    X'415B0A00'" \
        "DC    X'C1AD154181516D5100'" "DC    X'86A49583A38996956D9581948500'" "DC    X'817FE0A7F4F17F00'" "DC    X'864B8300'"
done
expect "--target=s370-mvs -fexec-charset=IBM-037" "DC    X'C1BA154181516D5100'" "DC    X'00000015'"
expect "--target=s370-mvs -fexec-charset=UTF-8" "DC    X'00000061'" "DC    X'0000000A'" "DC    X'415B0A4161C3A95FC3A900'" \
    "DC    X'66756E6374696F6E5F6E616D6500'" "DC    X'61225C7834312200'" "DC    X'662E6300'"
expect "--target=s370-mvs -fexec-charset=ibm1047" "DC    X'C1AD154181516D5100'"
expect "--target=s390x-linux" ".asciz \"A[\\nAa\\303\\251_\\303\\251\""

printf 'const char *euro = "\342\202\254";\n' > "$OUT/exec_charset_euro.c"
refuse "--target=s370-mvs" "the character U+20AC is not in the execution character set IBM-1047" "$OUT/exec_charset_euro.c"
printf "const int acute = '\303\251';\n" > "$OUT/exec_charset_acute.c"
SOURCE="$OUT/exec_charset_acute.c" expect "--target=s370-mvs" "DC    X'00000051'"
SOURCE="$OUT/exec_charset_acute.c" expect "--target=s370-mvs -fexec-charset=IBM-037" "DC    X'00000051'"
refuse "--target=s390x-linux" "U+00E9 does not fit in one code unit of a plain character constant" "$OUT/exec_charset_acute.c"
refuse "--target=s370-mvs -fexec-charset=EBCDIC" "unknown execution character set 'EBCDIC'" "$SRC"

printf 'const char *joined = "\303\\xA9";\n' > "$OUT/exec_charset_lead.c"
refuse "--target=s370-mvs" "a string literal holds bytes that are no UTF-8 character" "$OUT/exec_charset_lead.c"
SOURCE="$OUT/exec_charset_lead.c" expect "--target=s390x-linux" ".asciz \"\303\251\""
printf "const int latin = '\351';\n" > "$OUT/exec_charset_latin.c"
refuse "--target=s370-mvs" "a character constant holds bytes that are no UTF-8 character" "$OUT/exec_charset_latin.c"
SOURCE="$OUT/exec_charset_latin.c" expect "--target=s390x-linux" ".long 0xe9"

if [ $failed -ne 0 ]; then
    exit 1
fi
echo "  -fexec-charset: OK"
