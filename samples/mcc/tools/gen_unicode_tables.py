#!/usr/bin/env python3
"""Generate MCC's Unicode tables (src/lexer/lex_unicode_data.c) from the Unicode
Character Database and the Unicode security data.

Inputs, all of one Unicode version:
  UCD directory: UnicodeData.txt, DerivedCoreProperties.txt,
    DerivedNormalizationProps.txt and PropList.txt
    (https://www.unicode.org/Public/<version>/ucd/, or a distribution's
    unicode-ucd package, such as /usr/share/unicode/ucd)
  confusables.txt (https://www.unicode.org/Public/security/<version>/confusables.txt)

  gen_unicode_tables.py --ucd DIR --confusables FILE --output src/lexer/lex_unicode_data.c

Tables:
  identifier characters: C99 Annex D and its digits (not initial, C99
    6.4.2.1p3), C11 Annex D.1 and D.2 (transcribed below from ISO/IEC 9899),
    XID_Start and XID_Continue (C23 6.4.2.1p3);
  normalization: NFC_QC No and Maybe, the canonical combining classes, and
    the primary composites with their canonical pairs (C23 6.4.2.1p3: an
    identifier is in Normalization Form C);
  homoglyphs: characters that look like an ASCII character, with their names:
    UTS #39 skeletons equal to a C punctuator's or quote's, single-character
    compatibility decompositions to an ASCII graphic character (the fullwidth
    forms), White_Space (like a space) and the default-ignorable format
    characters (invisible).  Letters and digits stand for themselves: a
    skeleton match of one (CYRILLIC LETTER PALOCHKA, whose skeleton is the
    one of '|') is not taken.
"""
import argparse
import re
import sys

C99_ALLOWED = """
00AA 00BA 00C0-00D6 00D8-00F6 00F8-01F5 01FA-0217 0250-02A8 1E00-1E9B 1EA0-1EF9 207F
0386 0388-038A 038C 038E-03A1 03A3-03CE 03D0-03D6 03DA 03DC 03DE 03E0 03E2-03F3 1F00-1F15 1F18-1F1D
1F20-1F45 1F48-1F4D 1F50-1F57 1F59 1F5B 1F5D 1F5F-1F7D 1F80-1FB4 1FB6-1FBC 1FC2-1FC4 1FC6-1FCC
1FD0-1FD3 1FD6-1FDB 1FE0-1FEC 1FF2-1FF4 1FF6-1FFC
0401-040C 040E-044F 0451-045C 045E-0481 0490-04C4 04C7-04C8 04CB-04CC 04D0-04EB 04EE-04F5 04F8-04F9
0531-0556 0561-0587
05B0-05B9 05BB-05BD 05BF 05C1-05C2 05D0-05EA 05F0-05F2
0621-063A 0640-0652 0670-06B7 06BA-06BE 06C0-06CE 06D0-06DC 06E5-06E8 06EA-06ED
0901-0903 0905-0939 093E-094D 0950-0952 0958-0963
0981-0983 0985-098C 098F-0990 0993-09A8 09AA-09B0 09B2 09B6-09B9 09BE-09C4 09C7-09C8 09CB-09CD
09DC-09DD 09DF-09E3 09F0-09F1
0A02 0A05-0A0A 0A0F-0A10 0A13-0A28 0A2A-0A30 0A32-0A33 0A35-0A36 0A38-0A39 0A3E-0A42 0A47-0A48
0A4B-0A4D 0A59-0A5C 0A5E 0A74
0A81-0A83 0A85-0A8B 0A8D 0A8F-0A91 0A93-0AA8 0AAA-0AB0 0AB2-0AB3 0AB5-0AB9 0ABD-0AC5
0AC7-0AC9 0ACB-0ACD 0AD0 0AE0
0B01-0B03 0B05-0B0C 0B0F-0B10 0B13-0B28 0B2A-0B30 0B32-0B33 0B36-0B39 0B3E-0B43 0B47-0B48 0B4B-0B4D
0B5C-0B5D 0B5F-0B61
0B82-0B83 0B85-0B8A 0B8E-0B90 0B92-0B95 0B99-0B9A 0B9C 0B9E-0B9F 0BA3-0BA4 0BA8-0BAA 0BAE-0BB5
0BB7-0BB9 0BBE-0BC2 0BC6-0BC8 0BCA-0BCD
0C01-0C03 0C05-0C0C 0C0E-0C10 0C12-0C28 0C2A-0C33 0C35-0C39 0C3E-0C44 0C46-0C48 0C4A-0C4D 0C60-0C61
0C82-0C83 0C85-0C8C 0C8E-0C90 0C92-0CA8 0CAA-0CB3 0CB5-0CB9 0CBE-0CC4 0CC6-0CC8 0CCA-0CCD 0CDE
0CE0-0CE1
0D02-0D03 0D05-0D0C 0D0E-0D10 0D12-0D28 0D2A-0D39 0D3E-0D43 0D46-0D48 0D4A-0D4D 0D60-0D61
0E01-0E3A 0E40-0E5B
0E81-0E82 0E84 0E87-0E88 0E8A 0E8D 0E94-0E97 0E99-0E9F 0EA1-0EA3 0EA5 0EA7 0EAA-0EAB
0EAD-0EAE 0EB0-0EB9 0EBB-0EBD 0EC0-0EC4 0EC6 0EC8-0ECD 0EDC-0EDD
0F00 0F18-0F19 0F35 0F37 0F39 0F3E-0F47 0F49-0F69 0F71-0F84 0F86-0F8B 0F90-0F95 0F97 0F99-0FAD
0FB1-0FB7 0FB9
10A0-10C5 10D0-10F6
3041-3093 309B-309C
30A1-30F6 30FB-30FC
3105-312C
4E00-9FA5
AC00-D7A3
00B5 00B7 02B0-02B8 02BB 02BD-02C1 02D0-02D1 02E0-02E4 037A 0559 093D 0B3D 1FBE 203F-2040 2102
2107 210A-2113 2115 2118-211D 2124 2126 2128 212A-2131 2133-2138 2160-2182 3005-3007 3021-3029
"""

# C99 Annex D, "Digits": allowed, but not as an identifier's first character.
C99_DIGITS = """
0660-0669 06F0-06F9 0966-096F 09E6-09EF 0A66-0A6F 0AE6-0AEF 0B66-0B6F 0BE7-0BEF 0C66-0C6F 0CE6-0CEF
0D66-0D6F 0E50-0E59 0ED0-0ED9 0F20-0F33
"""

C11_ALLOWED = """
00A8 00AA 00AD 00AF 00B2-00B5 00B7-00BA 00BC-00BE 00C0-00D6 00D8-00F6 00F8-00FF
0100-167F 1681-180D 180F-1FFF
200B-200D 202A-202E 203F-2040 2054 2060-206F
2070-218F 2460-24FF 2776-2793 2C00-2DFF 2E80-2FFF
3004-3007 3021-302F 3031-303F
3040-D7FF
F900-FD3D FD40-FDCF FDF0-FE44 FE47-FFFD
10000-1FFFD 20000-2FFFD 30000-3FFFD 40000-4FFFD 50000-5FFFD 60000-6FFFD 70000-7FFFD 80000-8FFFD
90000-9FFFD A0000-AFFFD B0000-BFFFD C0000-CFFFD D0000-DFFFD E0000-EFFFD
"""

C11_NOT_INITIAL = "0300-036F 1DC0-1DFF 20D0-20FF FE20-FE2F"

# The C punctuators' characters and the two quotes: a homoglyph of one of
# them misleads (lex_unicode_punctuation).
PUNCTUATION = "[](){}.-+*/%<>=!~^&|?:;,#\"'"

# Characters UTS #39 gives no ASCII prototype that read as one in source
# code: EM DASH and HORIZONTAL BAR (mapped to U+30FC) as '-', DOUBLE LOW-9
# QUOTATION MARK (no entry) as '"'.
EXTRA_PROTOTYPES = {0x2014: ord("-"), 0x2015: ord("-"), 0x201E: ord('"')}

CLASS_ASCII = 0
CLASS_SPACE = 1
CLASS_INVISIBLE = 2


def parse_ranges(text):
    ranges = []
    for item in text.split():
        first, _, last = item.partition("-")
        ranges.append((int(first, 16), int(last or first, 16)))
    return merge(ranges)


def merge(ranges):
    merged = []
    for first, last in sorted(ranges):
        if merged and first <= merged[-1][1] + 1:
            merged[-1] = (merged[-1][0], max(merged[-1][1], last))
        else:
            merged.append((first, last))
    return merged


def ranges_of(points):
    return merge((p, p) for p in points)


def read_version(path, pattern):
    with open(path, encoding="utf-8") as f:
        for line in f:
            found = re.search(pattern, line)
            if found:
                return found.group(1)
    sys.exit("%s: no Unicode version line" % path)


def property_lines(path):
    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.split("#", 1)[0].strip()
            if not line:
                continue
            fields = [field.strip() for field in line.split(";")]
            first, _, last = fields[0].partition("..")
            yield int(first, 16), int(last or first, 16), fields[1:]


def property_set(path, name, value=None):
    points = set()
    for first, last, fields in property_lines(path):
        if fields[0] == name and (value is None or (len(fields) > 1 and fields[1] == value)):
            points.update(range(first, last + 1))
    return points


def read_unicode_data(path):
    names, categories, combining, decompositions = {}, {}, {}, {}
    with open(path, encoding="utf-8") as f:
        pending = None
        for line in f:
            fields = line.rstrip("\n").split(";")
            point = int(fields[0], 16)
            name = fields[1]
            if name.endswith(", First>"):
                pending = point
                continue
            points = range(pending, point + 1) if name.endswith(", Last>") else (point,)
            pending = None
            for p in points:
                categories[p] = fields[2]
                if fields[3] != "0":
                    combining[p] = int(fields[3])
            if not name.startswith("<"):
                names[point] = name
            if fields[5]:
                parts = fields[5].split()
                tag = parts[0] if parts[0].startswith("<") else None
                decompositions[point] = (tag, [int(part, 16) for part in parts[1 if tag else 0:]])
    return names, categories, combining, decompositions


def read_confusables(path):
    mapping = {}
    with open(path, encoding="utf-8-sig") as f:
        for line in f:
            line = line.split("#", 1)[0].strip()
            if not line:
                continue
            source, target = [field.strip() for field in line.split(";")[:2]]
            mapping[int(source, 16)] = [int(part, 16) for part in target.split()]
    return mapping


def decompose(points, decompositions, compatibility):
    result = []
    for point in points:
        entry = decompositions.get(point)
        if entry and (compatibility or entry[0] is None):
            result.extend(decompose(entry[1], decompositions, compatibility))
        else:
            result.append(point)
    return result


def skeleton(point, confusables, decompositions):
    """UTS #39 skeleton: NFD, each character's prototype, NFD."""
    mapped = []
    for p in decompose([point], decompositions, False):
        mapped.extend(confusables.get(p, [p]))
    return tuple(decompose(mapped, decompositions, False))


def homoglyphs(names, categories, decompositions, confusables, white_space, ignorable):
    table = {}
    punctuation_skeletons = {}
    for c in PUNCTUATION:
        punctuation_skeletons.setdefault(skeleton(ord(c), confusables, decompositions), ord(c))
    for point in sorted(names):
        if point < 0x80:
            continue
        if point in white_space:
            table[point] = (CLASS_SPACE, 0x20)
        elif point in ignorable and categories.get(point) == "Cf":
            table[point] = (CLASS_INVISIBLE, 0)
        elif point in EXTRA_PROTOTYPES:
            table[point] = (CLASS_ASCII, EXTRA_PROTOTYPES[point])
        else:
            compat = decompose([point], decompositions, True)
            if len(compat) == 1 and 0x21 <= compat[0] <= 0x7E and (decompositions.get(point, ("",))[0] in ("<wide>", "<narrow>")
                                                                    or chr(compat[0]) in PUNCTUATION):
                table[point] = (CLASS_ASCII, compat[0])
                continue
            target = punctuation_skeletons.get(skeleton(point, confusables, decompositions))
            if target is not None and categories.get(point, "Cn")[0] not in "LN":
                table[point] = (CLASS_ASCII, target)
    return table


def emit_ranges(out, name, ranges):
    out.append("const lex_unicode_range_t %s[] = {" % name)
    items = ["{0x%04X, 0x%04X}" % r for r in ranges]
    for i in range(0, len(items), 8):
        out.append("    " + ", ".join(items[i:i + 8]) + ",")
    out.append("};")
    out.append("const size_t %s_count = sizeof(%s) / sizeof(%s[0]);" % (name, name, name))
    out.append("")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--ucd", required=True, help="directory of the Unicode Character Database files")
    parser.add_argument("--confusables", required=True, help="confusables.txt of the same Unicode version")
    parser.add_argument("--output", required=True)
    args = parser.parse_args()

    ucd = args.ucd.rstrip("/")
    version = read_version(ucd + "/DerivedCoreProperties.txt", r"DerivedCoreProperties-([0-9.]+)\.txt")
    security_version = read_version(args.confusables, r"Version: ([0-9.]+)")
    if version != security_version:
        sys.exit("UCD %s and confusables.txt %s differ" % (version, security_version))

    names, categories, combining, decompositions = read_unicode_data(ucd + "/UnicodeData.txt")
    derived = ucd + "/DerivedCoreProperties.txt"
    # C23 6.4.2.1p3 takes the properties of the latest UCD (an undated
    # reference, C23 clause 2), where ZERO WIDTH JOINER and NON-JOINER are
    # XID_Continue since Unicode 15.1; the informative D.2.2 says C allows
    # no format characters, which 6.4.2.1p3 does not say. The lexer warns
    # of them as invisible (the homoglyph table).
    xid_start = {p for p in property_set(derived, "XID_Start") if p >= 0x80}
    xid_continue = {p for p in property_set(derived, "XID_Continue") if p >= 0x80}
    ignorable = property_set(derived, "Default_Ignorable_Code_Point")
    normalization = ucd + "/DerivedNormalizationProps.txt"
    nfc_no = property_set(normalization, "NFC_QC", "N")
    nfc_maybe = property_set(normalization, "NFC_QC", "M")
    excluded = property_set(normalization, "Full_Composition_Exclusion")
    white_space = {p for p in property_set(ucd + "/PropList.txt", "White_Space") if p >= 0x80}
    confusables = read_confusables(args.confusables)

    composites = sorted((point, entry[1][0], entry[1][1]) for point, entry in decompositions.items()
                        if entry[0] is None and len(entry[1]) == 2 and point not in excluded)
    by_pair = sorted(range(len(composites)), key=lambda i: (composites[i][1], composites[i][2]))
    classes = []
    for point in sorted(combining):
        if classes and classes[-1][1] == point - 1 and classes[-1][2] == combining[point]:
            classes[-1] = (classes[-1][0], point, classes[-1][2])
        else:
            classes.append((point, point, combining[point]))
    glyphs = homoglyphs(names, categories, decompositions, confusables, white_space, ignorable)

    out = ["/* Generated by samples/mcc/tools/gen_unicode_tables.py from the Unicode %s" % version,
           " * Character Database and confusables.txt: do not edit (MCC's docs/LEXER.md, \"Unicode\"). */",
           "#include \"lex_unicode.h\"",
           "",
           "const char lex_unicode_version[] = \"%s\";" % version,
           "const char lex_unicode_punctuation[] = \"%s\";" % PUNCTUATION.replace("\\", "\\\\").replace("\"", "\\\""),
           ""]
    emit_ranges(out, "lex_unicode_c99_allowed", parse_ranges(C99_ALLOWED + C99_DIGITS))
    emit_ranges(out, "lex_unicode_c99_digits", parse_ranges(C99_DIGITS))
    emit_ranges(out, "lex_unicode_c11_allowed", parse_ranges(C11_ALLOWED))
    emit_ranges(out, "lex_unicode_c11_not_initial", parse_ranges(C11_NOT_INITIAL))
    emit_ranges(out, "lex_unicode_xid_start", ranges_of(xid_start))
    emit_ranges(out, "lex_unicode_xid_continue", ranges_of(xid_continue))
    emit_ranges(out, "lex_unicode_nfc_no", ranges_of(nfc_no))
    emit_ranges(out, "lex_unicode_nfc_maybe", ranges_of(nfc_maybe))

    out.append("const lex_unicode_class_range_t lex_unicode_combining_classes[] = {")
    items = ["{0x%04X, 0x%04X, %d}" % c for c in classes]
    for i in range(0, len(items), 7):
        out.append("    " + ", ".join(items[i:i + 7]) + ",")
    out.append("};")
    out.append("const size_t lex_unicode_combining_classes_count = sizeof(lex_unicode_combining_classes) / sizeof(lex_unicode_combining_classes[0]);")
    out.append("")

    out.append("const lex_unicode_composite_t lex_unicode_composites[] = {")
    items = ["{0x%04X, 0x%04X, 0x%04X}" % c for c in composites]
    for i in range(0, len(items), 6):
        out.append("    " + ", ".join(items[i:i + 6]) + ",")
    out.append("};")
    out.append("const size_t lex_unicode_composites_count = sizeof(lex_unicode_composites) / sizeof(lex_unicode_composites[0]);")
    out.append("const uint16_t lex_unicode_composites_by_pair[] = {")
    items = ["%d" % i for i in by_pair]
    for i in range(0, len(items), 20):
        out.append("    " + ", ".join(items[i:i + 20]) + ",")
    out.append("};")
    out.append("")

    out.append("const char lex_unicode_names[] =")
    offsets = {}
    offset = 0
    for point in sorted(glyphs):
        offsets[point] = offset
        out.append("    \"%s\\0\"" % names[point])
        offset += len(names[point]) + 1
    out.append("    ;")
    if offset > 0xFFFF:
        sys.exit("names do not fit 16-bit offsets")
    out.append("")
    out.append("const lex_unicode_homoglyph_t lex_unicode_homoglyphs[] = {")
    items = ["{0x%04X, %d, 0x%02X, %d}" % (p, glyphs[p][0], glyphs[p][1], offsets[p]) for p in sorted(glyphs)]
    for i in range(0, len(items), 6):
        out.append("    " + ", ".join(items[i:i + 6]) + ",")
    out.append("};")
    out.append("const size_t lex_unicode_homoglyphs_count = sizeof(lex_unicode_homoglyphs) / sizeof(lex_unicode_homoglyphs[0]);")

    with open(args.output, "w", encoding="ascii") as f:
        f.write("\n".join(out) + "\n")


if __name__ == "__main__":
    main()
