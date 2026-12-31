#!/usr/bin/env python3
"""Source character set and extended identifier cases (docs/LEXER.md, "Unicode").

Each case is a small translation unit written here with escapes (its
non-ASCII characters and ill-formed bytes never stand in this file), the
standard it is compiled under, whether a conforming compiler accepts it, and
MCC's diagnostics, compared line for line (errors, warnings and notes with
their line and column).

--compare also compiles every case with clang and gcc (-fsyntax-only) and
checks that they accept or reject it as the case says; a case whose
reference compilers decide otherwise names them and why.

Usage: run_unicode_tests.py --mcc PATH [--out DIR] [--compare] [--show]
"""
import argparse
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path


def utf8(text):
    return text.encode("utf-8")


OWNER = utf8("int main(int argc, const char *argv[]) { return 0") + b"\xcd\xbe" + utf8(" }\n")

C11_RANGES_IN_C23 = "takes C11's Annex D ranges in C23, not XID_Start and XID_Continue"
C99_OTHER_CHARACTERS = "takes C11's ranges as C99's implementation-defined identifier characters (C99 6.4.2.1p1)"

# name, standard, source bytes, accepted, MCC's diagnostics ("LINE:COLUMN: kind: message"),
# and the reference compilers that decide otherwise ({"clang": "why"}).
CASES = [
    ("owner_c89", "c89", OWNER, False,
     ["1:50: error: unexpected character U+037E GREEK QUESTION MARK", "1:50: note: U+037E looks like ';' (U+003B)"], {}),
    ("owner_c11", "c11", OWNER, False,
     ["1:50: error: unexpected character U+037E GREEK QUESTION MARK after the constant '0'", "1:50: note: U+037E looks like ';' (U+003B)"], {}),
    ("owner_c23", "c23", OWNER, False,
     ["1:50: error: unexpected character U+037E GREEK QUESTION MARK", "1:50: note: U+037E looks like ';' (U+003B)"], {}),
    ("semicolon_fullwidth", "c11", utf8("int x = 1\uff1b\nint y;\n"), False,
     ["1:10: error: unexpected character U+FF1B FULLWIDTH SEMICOLON after the constant '1'", "1:10: note: U+FF1B looks like ';' (U+003B)"], {}),
    ("minus_sign", "c11", utf8("int x = 2 \u2212 1;\n"), False,
     ["1:11: error: unexpected character U+2212 MINUS SIGN", "1:11: note: U+2212 looks like '-' (U+002D)"], {}),
    ("hyphen", "c11", utf8("int x = 2 \u2010 1;\n"), False,
     ["1:11: error: unexpected character U+2010 HYPHEN", "1:11: note: U+2010 looks like '-' (U+002D)"], {}),
    ("en_dash", "c11", utf8("int x = 2 \u2013 1;\n"), False,
     ["1:11: error: unexpected character U+2013 EN DASH", "1:11: note: U+2013 looks like '-' (U+002D)"], {}),
    ("em_dash", "c11", utf8("int x = 2 \u2014 1;\n"), False,
     ["1:11: error: unexpected character U+2014 EM DASH", "1:11: note: U+2014 looks like '-' (U+002D)"], {}),
    ("double_quotes", "c11", utf8("const char *s = \u201chello\u201d;\nint y;\n"), False,
     ["1:17: error: unexpected character U+201C LEFT DOUBLE QUOTATION MARK", "1:17: note: U+201C looks like '\"' (U+0022)"], {}),
    ("low_double_quote", "c11", utf8("const char *s = \u201ehello\u201c;\n"), False,
     ["1:17: error: unexpected character U+201E DOUBLE LOW-9 QUOTATION MARK", "1:17: note: U+201E looks like '\"' (U+0022)"], {}),
    ("fullwidth_quote", "c11", utf8("const char *s = \uff02hello\uff02;\n"), False,
     ["1:17: warning: identifier contains U+FF02 FULLWIDTH QUOTATION MARK", "1:17: note: U+FF02 looks like '\"' (U+0022)",
      "1:23: warning: identifier contains U+FF02 FULLWIDTH QUOTATION MARK", "1:23: note: U+FF02 looks like '\"' (U+0022)",
      "1:17: error: undeclared identifier '\uff02hello\uff02'"], {}),
    ("single_quotes", "c11", utf8("int c = \u2018a\u2019;\n"), False,
     ["1:9: error: unexpected character U+2018 LEFT SINGLE QUOTATION MARK", "1:9: note: U+2018 looks like ''' (U+0027)"], {}),
    ("fullwidth_apostrophe", "c11", utf8("int c = \uff07a\uff07;\n"), False,
     ["1:9: warning: identifier contains U+FF07 FULLWIDTH APOSTROPHE", "1:9: note: U+FF07 looks like ''' (U+0027)",
      "1:11: warning: identifier contains U+FF07 FULLWIDTH APOSTROPHE", "1:11: note: U+FF07 looks like ''' (U+0027)", "1:9: error: undeclared identifier '\uff07a\uff07'"], {}),
    ("no_break_space", "c11", utf8("int\u00a0x;\n"), False,
     ["1:4: error: unexpected character U+00A0 NO-BREAK SPACE", "1:4: note: U+00A0 looks like a space"],
     {"clang": "reads U+00A0 as whitespace, with a warning"}),
    ("ideographic_space", "c11", utf8("int\u3000x;\n"), False,
     ["1:4: error: unexpected character U+3000 IDEOGRAPHIC SPACE", "1:4: note: U+3000 looks like a space"], {"clang": "reads Unicode spaces as whitespace"}),
    ("em_space", "c89", utf8("int\u2003x;\n"), False,
     ["1:4: error: unexpected character U+2003 EM SPACE", "1:4: note: U+2003 looks like a space"], {"clang": "reads Unicode spaces as whitespace"}),
    ("zero_width_space_c89", "c89", utf8("int x\u200b = 1;\n"), False,
     ["1:6: error: unexpected character U+200B ZERO WIDTH SPACE", "1:6: note: U+200B is invisible"], {}),
    ("zero_width_space_c11", "c11", utf8("int x\u200b = 1;\nint *p = &x;\n"), False,
     ["1:6: warning: identifier contains U+200B ZERO WIDTH SPACE", "1:6: note: U+200B is invisible", "2:11: error: undeclared identifier 'x'"], {}),
    ("zero_width_space_c23", "c23", utf8("int x\u200b = 1;\n"), False,
     ["1:6: error: unexpected character U+200B ZERO WIDTH SPACE", "1:6: note: U+200B is invisible"], {"gcc": C11_RANGES_IN_C23}),
    ("byte_order_mark_inside", "c11", utf8("int x;\ufeff\n"), False,
     ["1:7: warning: identifier contains U+FEFF ZERO WIDTH NO-BREAK SPACE", "1:7: note: U+FEFF is invisible", "2:1: error: expected ;, got 'EOF'"], {}),
    ("fullwidth_parenthesis", "c11", utf8("int f\uff08void);\n"), False,
     ["1:6: warning: identifier contains U+FF08 FULLWIDTH LEFT PARENTHESIS", "1:6: note: U+FF08 looks like '(' (U+0028)", "1:11: error: expected ;, got ')'"], {}),
    ("fullwidth_letter_c11", "c11", utf8("int \uff21 = 1;\n"), True, [], {}),
    ("multiplication_sign", "c11", utf8("int x = 2 \u00d7 3;\n"), False, ["1:11: error: unexpected character U+00D7"], {}),
    ("after_constant", "c11", utf8("int x = 1\u200b;\n"), False,
     ["1:10: error: unexpected character U+200B ZERO WIDTH SPACE after the constant '1'", "1:10: note: U+200B is invisible"], {}),
    ("overlong_two", "c11", b"int x\xc0\xaf;\n", False, ["1:6: error: invalid UTF-8: an overlong encoding (bytes C0 AF)"], {}),
    ("overlong_three", "c11", b"int x\xe0\x80\xaf;\n", False, ["1:6: error: invalid UTF-8: an overlong encoding (bytes E0 80 AF)"], {}),
    ("surrogate", "c11", b"int x\xed\xa0\x80;\n", False, ["1:6: error: invalid UTF-8: an encoded surrogate (bytes ED A0 80)"], {}),
    ("past_maximum", "c11", b"int x\xf4\x90\x80\x80;\n", False,
     ["1:6: error: invalid UTF-8: a code point past U+10FFFF (bytes F4 90 80 80)"], {}),
    ("lead_f5", "c11", b"int x\xf5\x80\x80\x80;\n", False, ["1:6: error: invalid UTF-8: a code point past U+10FFFF (bytes F5 80 80 80)"], {}),
    ("truncated", "c11", b"int x\xc3;\n", False, ["1:6: error: invalid UTF-8: a truncated sequence (bytes C3)"], {}),
    ("truncated_three", "c11", b"int x\xe2\x82;\n", False, ["1:6: error: invalid UTF-8: a truncated sequence (bytes E2 82)"], {}),
    ("stray_continuation", "c11", b"int x\x80;\n", False, ["1:6: error: invalid UTF-8: a continuation byte without a lead byte (bytes 80)"], {}),
    ("invalid_byte", "c11", b"int x\xff;\n", False, ["1:6: error: invalid UTF-8: a byte no UTF-8 sequence holds (bytes FF)"], {}),
    ("ill_formed_in_string", "c11", b"const char *s = \"\xff\";\n", True,
     ["1:18: warning: invalid UTF-8 in a literal: a byte no UTF-8 sequence holds (bytes FF)"], {}),
    ("raw_identifier_c89", "c89", utf8("int \u00e1gua = 1;\n"), False,
     ["1:5: error: unexpected character U+00E1", "1:5: note: extended characters in identifiers are a C99 feature"],
     {"clang": "accepts extended characters as an extension in C89"}),
    ("raw_identifier_c99", "c99", utf8("int \u00e1gua = 1;\n"), True, [], {}),
    ("raw_identifier_c11", "c11", utf8("int \u00e1gua = 1;\n"), True, [], {}),
    ("raw_identifier_c23", "c23", utf8("int \u00e1gua = 1;\n"), True, [], {}),
    ("gnu89_identifier", "gnu89", utf8("int \u00e1gua = 1;\n"), False,
     ["1:5: error: unexpected character U+00E1", "1:5: note: extended characters in identifiers are a C99 feature"],
     {"clang": "accepts extended characters as an extension in C89"}),
    ("ucn_identifier_c89", "c89", utf8("int \\u00e1gua = 1;\n"), False,
     ["1:5: error: unexpected character '\\' (U+005C)", "1:5: note: universal character names are a C99 feature"], {}),
    ("ucn_identifier_c99", "c99", utf8("int \\u00e1gua = 1;\n"), True, [], {}),
    ("ucn_identifier_c11", "c11", utf8("int \\U000000e1gua = 1;\n"), True, [], {}),
    ("ucn_identifier_c23", "c23", utf8("int \\u00e1gua = 1;\n"), True, [], {}),
    ("same_identifier", "c11", utf8("int \u00e1gua = 1;\nint \\u00e1gua = 2;\n"), False,
     ["2:1: error: redefinition of variable '\u00e1gua'"], {}),
    ("same_identifier_use", "c11", utf8("int \u00e1gua = 1;\nint *p = &\\u00e1gua;\n"), True, [], {}),
    ("emoji_c99", "c99", utf8("int \U0001f600;\n"), False,
     ["1:5: error: unexpected character U+1F600", "1:5: note: C11 identifiers take this character"], {"gcc": C99_OTHER_CHARACTERS}),
    ("emoji_c11", "c11", utf8("int \U0001f600;\n"), True, [], {}),
    ("emoji_c23", "c23", utf8("int \U0001f600;\n"), False, ["1:5: error: unexpected character U+1F600"], {"gcc": C11_RANGES_IN_C23}),
    ("combining_initial_c11", "c11", utf8("int \u0301x;\n"), False, ["1:5: error: U+0301 cannot start an identifier"], {}),
    ("combining_after_c11", "c11", utf8("int x\u0301;\n"), True, [], {}),
    ("digit_initial_c99", "c99", utf8("int \u0660x;\n"), False, ["1:5: error: U+0660 cannot start an identifier"], {"gcc": C99_OTHER_CHARACTERS}),
    ("digit_initial_c11", "c11", utf8("int \u0660x;\n"), True, [], {}),
    ("digit_initial_c23", "c23", utf8("int \\u0660x;\n"), False, ["1:5: error: U+0660 cannot start an identifier"], {"gcc": C11_RANGES_IN_C23}),
    ("middle_dot_initial_c23", "c23", utf8("int \u00b7x;\n"), False, ["1:5: error: U+00B7 cannot start an identifier"], {"gcc": C11_RANGES_IN_C23}),
    ("middle_dot_after_c23", "c23", utf8("int x\u00b7;\n"), True, [], {}),
    ("not_nfc_c23", "c23", utf8("int e\u0301 = 1;\n"), True, ["1:5: warning: identifier 'e\u0301' is not in Normalization Form C"], {}),
    ("not_nfc_c11", "c11", utf8("int e\u0301 = 1;\n"), True, [], {}),
    ("ucn_basic_character", "c11", utf8("int a\\u0041;\n"), False,
     ["1:6: error: 'A' (U+0041) cannot be spelled as a universal character name"], {}),
    ("ucn_basic_character_c23", "c23", utf8("int a\\u0041;\n"), False,
     ["1:6: error: 'A' (U+0041) cannot be spelled as a universal character name outside a literal"], {}),
    ("ucn_dollar_c11", "c11", utf8("int a\\u0024;\n"), False,
     ["1:6: error: '$' (U+0024) is not allowed in an identifier"], {"gcc": "accepts '$' in identifiers, as an extension"}),
    ("ucn_surrogate", "c11", utf8("int a\\ud800;\n"), False, ["1:6: error: universal character name \\uD800 designates a surrogate"], {}),
    ("ucn_past_maximum", "c11", utf8("int a\\U00110000;\n"), False,
     ["1:6: error: universal character name \\U00110000 designates no code point (past U+10FFFF)"], {}),
    ("ucn_incomplete", "c11", utf8("int a\\u12x;\n"), False,
     ["1:6: error: incomplete universal character name (2 of its 4 hexadecimal digits)"], {}),
    ("ucn_in_string_c89", "c89", utf8("const char *s = \"\\u00e1\";\n"), True, ["1:18: warning: \\u escape sequence requires C99 or later"], {}),
    ("ucn_in_string_c11", "c11", utf8("const char *s = \"\\u00e1\";\nchar t[sizeof \"\\u00e1\" == 3 ? 1 : -1];\n"), True, [], {}),
    ("char_constant_too_wide", "c11", utf8("int c = '\u00e1';\n"), False,
     ["1:10: error: U+00E1 does not fit in one code unit of a plain character constant"],
     {"gcc": "takes a multi-character constant, with a warning"}),
    ("char16_constant_too_wide", "c11", utf8("#include <uchar.h>\nchar16_t c = u'\\U0001f600';\n"), False,
     ["2:16: error: U+1F600 does not fit in one code unit of a u character constant"],
     {"gcc": "keeps one code unit of the value, with a warning (the value is implementation-defined, C11 6.4.4.4p11)"}),
    ("macro_name", "c11", utf8("#define \u00e1gua 3\n#if \u00e1gua != 3\n#error wrong\n#endif\nint x = \\u00e1gua;\n"), True, [], {}),
    ("stringize", "c11", utf8("#define S(x) #x\nchar t[sizeof S(\u00e1gua) == 6 ? 1 : -1];\nchar u[sizeof S(\\u00e1) >= 3 ? 1 : -1];\n"), True, [], {}),
    ("paste", "c11", utf8("#define CAT(a, b) a##b\nint CAT(x, \u00e9) = 1;\nint *p = &x\u00e9;\n"), True, [], {}),
    ("byte_order_mark", "c89", utf8("\ufeffint main(void) { return 0; }\n"), True, [], {}),
    ("homoglyph_in_identifier", "c11", utf8("int x\u037e = 1;\n"), True,
     ["1:6: warning: identifier contains U+037E GREEK QUESTION MARK", "1:6: note: U+037E looks like ';' (U+003B)"], {}),
    ("column_after_utf8", "c11", utf8("/* \u00e1gua */ @\n"), False, ["1:12: error: unexpected character '@' (U+0040)"], {}),
    ("column_after_stray_bytes", "c11", b"int x;\n  \x80\x80@\n", False,
     ["2:3: error: invalid UTF-8: a continuation byte without a lead byte (bytes 80)",
      "2:4: error: invalid UTF-8: a continuation byte without a lead byte (bytes 80)", "2:5: error: unexpected character '@' (U+0040)"], {}),
    ("skipped_group", "c11", utf8("#if 0\n\u20ac @ \u037e don't \u201chello\n") + b"\xc0\xaf\n" + utf8("#endif\nint x;\n"), True, [], {}),
    ("error_directive", "c11", utf8("#error stop \u20ac here\n"), False, ["1:2: error: #error stop \u20ac here"], {}),
    ("stringize_stray", "c11",
     utf8("#define S(x) #x\nchar t[sizeof S(\u20ac) == 4 ? 1 : -1];\nchar u[sizeof S(1\u00e9) == 4 ? 1 : -1];\n"
          "char v[sizeof S(\\u00e1gua) == 6 ? 1 : -1];\n#define D(x)\nD(\u20ac @ \u2212)\n"), True, [],
     {"clang": "rejects a character it reads as no token even in a macro argument it drops"}),
    ("stringize_ucn_suffix", "c11",
     utf8("#define S(x) #x\nchar t[sizeof S(1\\u00e9) == 4 ? 1 : -1];\nchar u[sizeof S(1.5\\u00e9) == 6 ? 1 : -1];\n"), True, [], {}),
    ("paste_stray", "c11", utf8("#define P(a, b) a##b\nint P(x, @) = 1;\n"), False,
     ["2:7: error: pasting \"x\" and \"@\" does not give a valid preprocessing token"], {}),
    ("paste_extended_c89", "c89", utf8("#define P(a, b) a##b\nint P(x, \u00e9) = 7;\n"), False,
     ["2:7: error: pasting \"x\" and \"\u00e9\" does not give a valid preprocessing token"],
     {"clang": "accepts extended characters as an extension in C89"}),
    ("paste_ill_formed", "c11", utf8("#define P(a, b) a##b\nint P(x, ") + b"\xff" + utf8(") = 7;\n"), False,
     ["2:7: error: pasting \"x\" and \"\\xff\" does not give a valid preprocessing token"], {}),
    ("elif_after_skipped_group", "c11", utf8("#if 0\n#elif '\\u12'\nint x;\n#endif\n"), False,
     ["2:8: error: incomplete universal character name (2 of its 4 hexadecimal digits)"], {}),
    ("line_operands", "c11", utf8("#line 5 @\nint x;\n"), False, ["1:9: error: unexpected character '@' (U+0040)"], {}),
    ("quote_homoglyph_unclosed", "c11", utf8("#define S(x) #x\nconst char *s = S(\u201c);\n"), True, [],
     {"clang": "rejects a character it reads as no token even where it is stringized"}),
    ("backslash_u_not_ucn", "c11", utf8("#define D(x)\nD(\\users)\nint x;\n"), True, [], {}),
    ("column_after_overlong", "c11", b"int x\xe0\x80\xaf@;\n", False,
     ["1:6: error: invalid UTF-8: an overlong encoding (bytes E0 80 AF)", "1:7: error: unexpected character '@' (U+0040)"], {}),
    ("paste_forms_ucn", "c11", utf8("#define P(a, b) a##b\nint P(\\, u0041) = 1;\n"), False,
     ["2:7: error: pasting \"\\\" and \"u0041\" does not give a valid preprocessing token"], {}),
    ("paste_pp_number", "c11",
     utf8("#define CAT(a, b) a##b\n#define STR(x) #x\n#define XSTR(x) STR(x)\nchar t[sizeof XSTR(CAT(1, _a)) == 4 ? 1 : -1];\n"
          "char u[sizeof XSTR(CAT(1.2, .3)) == 6 ? 1 : -1];\nchar v[sizeof XSTR(CAT(0x1e, +1)) == 7 ? 1 : -1];\n"), True, [], {}),
    ("pp_number_suffix", "c11", utf8("int a = 1abc;\nint b = 0x1e+1;\n"), False,
     ["1:10: error: invalid suffix 'abc' on the constant '1'", "2:13: error: invalid suffix '+1' on the constant '0x1e'"], {}),
    ("elif_like_directive_skipped", "c11", utf8("#if 0\n#elifx \\u0041\n#endif\nint x;\n"), True, [],
     {"gcc": "diagnoses a universal character name in a skipped group", "clang": "diagnoses a universal character name in a skipped group"}),
    ("elif_after_taken_group", "c11", utf8("#if 1\n#elif \\u0041\n#endif\nint x;\n"), False, None, {}),
    ("line_not_decimal", "c11", utf8("#line 0x10\nint x;\n"), False,
     ["1:7: error: '#line' takes a digit sequence from 1 to 2147483647, not '0x10'"], {}),
    ("stringize_quote_homoglyphs", "c11",
     utf8("#define S(x) #x\nchar t[sizeof S(\u201ca   /* c */  b\u201d) == 10 ? 1 : -1];\n"), True, [],
     {"clang": "rejects a character it reads as no token even where it is stringized"}),
    ("quote_homoglyph_before_ascii_quote", "c11", utf8("const char *s = \u201cx, \"y\";\n"), False,
     ["1:17: error: unexpected character U+201C LEFT DOUBLE QUOTATION MARK", "1:17: note: U+201C looks like '\"' (U+0022)"], {}),
    ("quote_homoglyph_closing_alone", "c11", utf8("#define D(x)\nD(\u201c)\nint q = \u201d;\n"), False,
     ["3:9: error: unexpected character U+201D RIGHT DOUBLE QUOTATION MARK", "3:9: note: U+201D looks like '\"' (U+0022)"], {}),
    ("stray_reported_once", "c11", utf8("#define TWICE(x) x x\nTWICE(@)\n"), False, ["2:7: error: unexpected character '@' (U+0040)"], {}),
    ("diagnostics_in_source_order", "c11", utf8("@\n#error two\n"), False,
     ["1:1: error: unexpected character '@' (U+0040)", "2:2: error: #error two"], {}),
    ("ucn_not_identifier_stringized_c23", "c23", utf8("#define S(x) #x\nconst char *s = S(\\U0001F600);\n"), True, [], {}),
    ("ucn_not_identifier_c23", "c23", utf8("int \\U0001F600;\n"), False, ["1:5: error: U+1F600 is not allowed in an identifier"],
     {"gcc": C11_RANGES_IN_C23}),
    ("c11_character_c99", "c99", utf8("int \u01f6;\n"), False,
     ["1:5: error: unexpected character U+01F6", "1:5: note: C11 identifiers take this character"], {"gcc": C99_OTHER_CHARACTERS}),
    ("backslash_u_note_c11", "c11", utf8("int x = 1 \\u;\n"), False, ["1:11: error: unexpected character '\\' (U+005C)"], {}),
    ("line_decimal_leading_zero", "c11", utf8("#line 010\nint x = @;\n"), False, ["10:9: error: unexpected character '@' (U+0040)"], {}),
    ("line_not_integer", "c11", utf8("#line foo\n#line\nint x;\n"), False,
     ["1:7: error: '#line' takes a digit sequence from 1 to 2147483647, not 'foo'",
      "2:6: error: '#line' takes a digit sequence from 1 to 2147483647"], {}),
    ("line_macro_operand", "c11", utf8("#define L 20\n#line L\nint x = @;\n"), False, ["20:9: error: unexpected character '@' (U+0040)"], {}),
    ("pp_number_spliced_sign", "c11", utf8("int b = 0x1e\\\n+1;\n"), False, ["2:1: error: invalid suffix '+1' on the constant '0x1e'"], {}),
    ("pp_number_two_periods", "c11", utf8("double a = 1..2;\ndouble b = 1.2.3;\n"), False,
     ["1:14: error: invalid suffix '.2' on the constant '1.'", "2:15: error: invalid suffix '.3' on the constant '1.2'"], {}),
    ("pp_number_digit_separator_c23", "c23",
     utf8("#define S(x) #x\nchar t[sizeof S(1'a) == 4 ? 1 : -1];\ndouble y = 1e1'0 + 0x1.8'0p1 + 0x1p1'0;\n"), True, [], {}),
    ("hex_float_without_period_in_if", "c11", utf8("#if 0x1p-3\n#endif\nint x;\n"), False, None, {}),
    ("ucn_later_standard_note_c99", "c99", utf8("int a\\u01f6 = 1;\n"), False,
     ["1:6: error: U+01F6 is not allowed in an identifier", "1:6: note: C11 identifiers take this character"],
     {"gcc": C99_OTHER_CHARACTERS}),
    ("exponent_without_digits", "c11", utf8("double a = 0x1p;\ndouble b = 0xp1;\ndouble c = 0x1p+;\ndouble d = 1e;\n"), False,
     ["1:15: error: invalid suffix 'p' on the constant '0x1'", "2:14: error: invalid suffix 'p1' on the constant '0x'",
      "3:15: error: invalid suffix 'p+' on the constant '0x1'", "4:13: error: invalid suffix 'e' on the constant '1'"], {}),
    ("digit_separator_starts_sequence_c23", "c23", utf8("double a = 1.'5;\ndouble b = 1e'5;\nint c = 0x'1;\n"), False,
     ["1:14: error: invalid suffix ''5' on the constant '1.'", "2:13: error: invalid suffix 'e'5' on the constant '1'",
      "3:11: error: invalid suffix ''1' on the constant '0x'"], {}),
    ("leading_zero_float", "c11", utf8("double a = 01.5 + 09e1 + 07e+1;\n"), True, [], {}),
    ("line_leading_zeros", "c11", utf8("#line 00000000007\nint x = @;\n"), False, ["7:9: error: unexpected character '@' (U+0040)"], {}),
    ("line_prefixed_name", "c11", utf8("#line 5 L\"w.c\"\nint x;\n"), True, ["1:9: warning: extra tokens at the end of '#line'"],
     {"gcc": "rejects a file name with an encoding prefix", "clang": "rejects a file name with an encoding prefix"}),
    ("line_unterminated_name", "c11", utf8("#line 5 \"a\nint x = @;\n"), False,
     ["1:11: error: Unterminated string literal", "2:9: error: unexpected character '@' (U+0040)"], {}),
    ("line_macro_operand_not_decimal", "c11", utf8("#define L foo\n#line L\nint x;\n"), False,
     ["2:7: error: '#line' takes a digit sequence from 1 to 2147483647, not 'foo'"], {}),
    ("line_operand_expansion_error", "c11", utf8("#define L(x) x\n#line L(\n40)\nint x;\n"), False,
     [], {}),
    ("stringize_prefixed_literals", "c11",
     utf8("#define S(x) #x\nchar t[sizeof S(L\"a\") == 5 ? 1 : -1];\nchar u[sizeof S(u8\"b\" u'c') == 11 ? 1 : -1];\n"), True, [], {}),
    ("splices_in_constants_c23", "c23",
     utf8("double a = 1e\\\n5;\ndouble b = 1e+\\\n5;\ndouble c = 0x1p\\\n3;\nint d = 1\\\n'000;\n"), True, [], {}),
    ("binary_digit", "c23", utf8("int e = 0b12;\n"), False, ["1:12: error: invalid suffix '2' on the constant '0b1'"], {}),
    ("line_digit_separator_c23", "c23", utf8("#line 1'0\nint f = @;\n"), False, ["10:9: error: unexpected character '@' (U+0040)"], {}),
    ("continuing_character_c99", "c99", utf8("int a\u0301;\n"), False,
     ["1:6: error: unexpected character U+0301", "1:6: note: C11 identifiers take this character"], {"gcc": C99_OTHER_CHARACTERS}),
    ("continuing_character_crlf_splice_c99", "c99", utf8("int a\\\r\n\u0301;\n"), False,
     ["2:1: error: unexpected character U+0301", "2:1: note: C11 identifiers take this character"], {"gcc": C99_OTHER_CHARACTERS}),
    ("crlf_splice_in_exponent", "c11", utf8("char t[(int)(1e\\\r\n5) == 100000 ? 1 : -1];\n"), True, [], {}),
    ("line_count_stays_at_maximum", "c11", utf8("#line 2147483646\nint a;\nint b;\nint c = @;\n"), False,
     ["2147483647:9: error: unexpected character '@' (U+0040)"], {}),
    ("continuing_character_initial_c99", "c99", utf8("int \u0301a;\n"), False, ["1:5: error: unexpected character U+0301"], {}),
    ("splice_after_period", "c11", utf8("char t[(int)(.\\\n5 * 10) == 5 ? 1 : -1];\n"), True, [], {}),
    ("splice_in_comment_marks", "c11", utf8("int a = 1 /\\\n* c */ + 2;\nint b = 1 /\\\n/ c\n;\n/* c *\\\n/ int y;\n"), True, [], {}),
    ("splice_in_ucn", "c11", utf8("int \\u\\\n00e1 = 1;\nint *p = &\u00e1;\n"), True, [], {}),
    ("splice_in_punctuators_c23", "c23",
     utf8("void f(int, .\\\n.\\\n.);\n#define P(a, b) a %:%\\\n: b\nint P(x, y) = 1;\nenum { Z = 1'\\\n000 };\nchar t[Z == 1000 ? 1 : -1];\n"), True, [], {}),
    ("stringize_digraphs_c11", "c11", utf8("#define S(x) #x\nchar t[sizeof S(<: %:%: %>) == 11 ? 1 : -1];\n"), True, [], {}),
    ("redefinition_ucn_and_character", "c11", utf8("#define A \\u00e1\n#define A \u00e1\nint A;\n"), True, [], {}),
    ("invalid_suffix_in_if", "c11", utf8("#if 1\u00e9\n#endif\n"), False, ["1:6: error: invalid suffix '\u00e9' on the constant '1'"], {}),
    ("ill_formed_char_constant", "c11", b"char c = '\xc0\xaf';\n", True,
     ["1:11: warning: invalid UTF-8 in a literal: an overlong encoding (bytes C0 AF)"], {}),
    ("splice_in_identifier", "c11", utf8("int j\\\n\u00e1 = 1;\nint *p = &j\u00e1;\n"), True, [], {}),
    ("backslash_before_extended", "c11", utf8("const char *s = \"\\\u00e9\";\n"), True,
     ["1:18: warning: Unknown escape sequence: a backslash before U+00E9"], {}),
    ("stringize_backslash", "c11",
     utf8("#define S(x) #x\nchar a[sizeof S(\\n) == 2 ? 1 : -1];\nchar b[sizeof S(a\\x41) == 3 ? 1 : -1];\n"
          "char c[sizeof S(\\) == 1 ? 1 : -1];\nchar d[sizeof S(\\q \\u00e1) == 5 ? 1 : -1];\nchar e[sizeof S(x\n\\z) == 4 ? 1 : -1];\n"), True,
     ["4:17: warning: invalid string literal, ignoring final '\\'", "5:17: warning: Unknown escape sequence '\\q'",
      "6:17: warning: Unknown escape sequence '\\z'"], {}),
    ("zero_width_joiners_c23", "c23", utf8("int a\u200db = 1;\nint c\u200cd = 2;\nint *p = &a\u200db, *q = &c\\u200cd;\n"), True,
     ["1:6: warning: identifier contains U+200D ZERO WIDTH JOINER", "1:6: note: U+200D is invisible",
      "2:6: warning: identifier contains U+200C ZERO WIDTH NON-JOINER", "2:6: note: U+200C is invisible",
      "3:12: warning: identifier contains U+200D ZERO WIDTH JOINER", "3:12: note: U+200D is invisible"], {}),
    ("ill_formed_in_comment", "c11", b"/* \xff\xc0 */ int x;\n// \xed\xa0\x80\nint y;\n", True, [], {}),
]


def mcc_diagnostics(mcc, path, standard):
    result = subprocess.run([str(mcc), "-std=" + standard, "-fsyntax-only", path.name], cwd=path.parent, capture_output=True)
    lines = []
    prefix = path.name + ":"
    for line in result.stderr.decode("utf-8", "backslashreplace").splitlines():
        if line.startswith(prefix) and any(kind in line for kind in (": error: ", ": warning: ", ": note: ")):
            lines.append(line[len(prefix):])
    return result.returncode == 0, lines


def reference_accepts(compiler, path, standard):
    # A compiler cache would answer from an earlier run of a case of the same name.
    environment = dict(os.environ, CCACHE_DISABLE="1")
    result = subprocess.run([compiler, "-std=" + standard, "-fsyntax-only", str(path)], capture_output=True, env=environment)
    return result.returncode == 0


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--mcc", type=Path, required=True)
    parser.add_argument("--out", type=Path, default=None, help="Directory for the generated sources (default: a temporary one)")
    parser.add_argument("--compare", action="store_true", help="Also check clang's and gcc's verdicts")
    parser.add_argument("--show", action="store_true", help="Print MCC's diagnostics of every case")
    args = parser.parse_args()
    mcc = args.mcc.resolve()
    out = args.out or Path(tempfile.mkdtemp(prefix="mcc-unicode-"))
    out.mkdir(parents=True, exist_ok=True)
    failed = 0
    for name, standard, source, accepted, expected, references in CASES:
        path = out / (name + ".c")
        path.write_bytes(source)
        ok, lines = mcc_diagnostics(mcc, path, standard)
        problems = []
        if ok != accepted:
            problems.append("MCC %s it" % ("accepts" if ok else "rejects"))
        if expected is not None and lines != expected:
            problems.append("diagnostics differ")
        if args.compare:
            for compiler in ("clang", "gcc"):
                verdict = reference_accepts(compiler, path, standard)
                differs = compiler in references and references[compiler]
                if (verdict != accepted) != bool(differs):
                    problems.append("%s %s it" % (compiler, "accepts" if verdict else "rejects"))
        status = "OK" if not problems else "MISMATCH (" + "; ".join(problems) + ")"
        print("  %-36s %s" % (name, status))
        if problems or args.show:
            for line in lines:
                print("      " + line)
            if expected is not None and lines != expected:
                print("    expected:")
                for line in expected:
                    print("      " + line)
        failed += bool(problems)
    if not args.out:
        shutil.rmtree(out)
    print("  Unicode: %d matched, %d mismatched" % (len(CASES) - failed, failed))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
