/* SystemZ instruction lengths (systemz_instruction_bytes, which places the
 * branches past a short branch's reach): every mnemonic the printers emit
 * by name, and a sample of those they compose (a branch's condition
 * suffix, a vector element size), with the length GNU as 2.47 encodes it
 * in (s390x-linux-gnu-as, then objdump: 2 bytes for an opcode starting 00,
 * 4 for 01 and 10, 6 for 11).  The long branches (BRCL, JG, JLU) are
 * counted where they are printed. */
#include <stdio.h>
#include <stddef.h>

#include "../src/backend/systemz/systemz_internal.h"

static const char *const bytes2[] = {
    "ADR", "AER", "ALR", "AR", "BALR", "BASR", "BCR", "BCTR", "BR", "CDR", "CER", "CLR", "CR", "DDR", "DER", "DR", "HDR", "HER", "LCDR", "LCER",
    "LCR", "LDR", "LEDR", "LER", "LNDR", "LNER", "LNR", "LPDR", "LPER", "LPR", "LR", "LRER", "LTDR", "LTER", "LTR", "MDR", "MER", "MR", "NR", "OR",
    "SDR", "SER", "SLR", "SPM", "SR", "XR",
};
static const char *const bytes4[] = {
    "A", "AD", "ADBR", "AE", "AEBR", "AGFR", "AGHI", "AGR", "AHI", "AL", "ALCGR", "ALCR", "ALGFR", "ALGR", "ALGRK", "ALRK", "B", "BAL", "BC", "BCT",
    "BCTGR", "BE", "BNE", "BRAS", "BRC", "BRCT", "BRCTG", "C", "CDBR", "CDFBR", "CDFR", "CDGBR", "CDGR", "CE", "CEBR", "CEFBR", "CEFR", "CEGBR",
    "CEGR", "CFDBR", "CFDR", "CFEBR", "CFER", "CGDBR", "CGDR", "CGEBR", "CGER", "CGHI", "CGR", "CH", "CHI", "CL", "CLGR", "CLI", "CLM", "CS", "CVB", "D",
    "DD", "DDBR", "DE", "DEBR", "DLGR", "DLR", "DSGR", "FLOGR", "IC", "J", "JE", "JH", "JL", "JNE", "L", "LA", "LCDBR", "LCEBR", "LCGR", "LD",
    "LDEBR", "LDER", "LDGR", "LE", "LEDBR", "LGBR", "LGDR", "LGFR", "LGHI", "LGHR", "LGR", "LH", "LHI", "LLGCR", "LLGFR", "LLGHR", "LM", "LOCGR",
    "LOCR", "LPDBR", "LPEBR", "LPGR", "LRVGR", "LRVR", "LTGR", "M", "MADBR", "MAEBR", "MD", "MDBR", "ME", "MEEBR", "MGHI", "MGRK", "MHI", "MLGR",
    "MLR", "MSGFR", "MSGR", "MSR", "MVI", "N", "NCGRK", "NCRK", "NGR", "NGRK", "NI", "NIHH", "NILL", "NNGRK", "NNRK", "NOGRK", "NORK", "NRK", "NXGRK",
    "NXRK", "O", "OCGRK", "OCRK", "OGR", "OGRK", "OI", "OIHH", "ORK", "POPCNT", "S", "SD", "SDBR", "SE", "SEBR", "SGFR", "SGR", "SL", "SLBGR", "SLBR",
    "SLDL", "SLGFR", "SLGR", "SLGRK", "SLL", "SLRK", "SQDBR", "SQEBR", "SRA", "SRDA", "SRL", "ST", "STC", "STD", "STE", "STH", "STM", "TM", "TMHH",
    "TMLH", "TMLL", "X", "XGR", "XGRK", "XI", "XRK",
};
static const char *const bytes6[] = {
    "ADB", "AEB", "AFI", "AGFI", "AGHIK", "AHIK", "ALFI", "ALG", "ALGFI", "ALGHSIK", "ALGSI", "ALHSIK", "ALSI", "ALY", "AP", "BCTG", "BRASL", "BRCL",
    "CDB", "CEB", "CFI", "CG", "CGFI", "CGHSI", "CGIJ", "CGRJ", "CGRJNH", "CHHSI", "CHSI", "CIJ", "CIJL", "CLC", "CLFHSI", "CLFI", "CLG", "CLGFI",
    "CLGHSI", "CLGIJ", "CLGIJH", "CLGRJ", "CLHHSI", "CLIJ", "CLIJE", "CLIY", "CLRJ", "CLY", "CP", "CRJ", "CRJE", "CSG", "CVBG", "CVDG", "CY", "DDB",
    "DEB", "DP", "ED", "EDMK", "ICY", "IILF", "LAA", "LAAG", "LAAL", "LAALG", "LAN", "LANG", "LAO", "LAOG", "LARL", "LAX", "LAXG", "LAY",
    "LDY", "LEY", "LG", "LGB", "LGF", "LGFI", "LGFRL", "LGH", "LGHRL", "LGRL", "LHRL", "LHY",
    "LLGC", "LLGF", "LLGFRL", "LLGH", "LLGHRL", "LLH", "LLHRL", "LLILF", "LMG", "LOCGHI", "LOCHI", "LRL", "LRV", "LRVG", "LT", "LTG", "LY", "MDB",
    "MEEB", "MP", "MSFI", "MSG", "MSGFI", "MVC", "MVGHI", "MVHHI", "MVHI", "MVIY", "MVN", "MVO", "MVZ", "NC", "NG", "NILF", "NIY", "NY", "OC", "OG",
    "OILF", "OIY", "OY", "PACK", "RISBG", "RLL", "RLLG", "SDB", "SEB", "SLFI", "SLG", "SLGFI", "SLLG", "SLLK", "SLY", "SP", "SRAG", "SRAK", "SRLG",
    "SRLK", "SRP", "STCY", "STDY", "STEY", "STG", "STGRL", "STHRL", "STHY", "STMG", "STRL", "STRV", "STRVG", "STY", "TR", "TRT", "UNPK", "VAB", "VAF",
    "VAG", "VAH", "VCEQB", "VCEQF", "VCEQG", "VCEQH", "VCHB", "VCHF", "VCHG", "VCHH", "VCHLB", "VCHLF", "VCHLG", "VCHLH", "VCLZB", "VCLZF", "VCLZG",
    "VCLZH", "VCTZB", "VCTZF", "VCTZG", "VCTZH", "VERLLB", "VERLLF", "VERLLG", "VERLLH", "VERLLVB", "VERLLVF", "VERLLVG", "VERLLVH", "VESLB", "VESLF",
    "VESLG", "VESLH", "VESLVB", "VESLVF", "VESLVG", "VESLVH", "VESRAB", "VESRAF", "VESRAG", "VESRAH", "VESRAVB", "VESRAVF", "VESRAVG", "VESRAVH",
    "VESRLB", "VESRLF", "VESRLG", "VESRLH", "VESRLVB", "VESRLVF", "VESRLVG", "VESRLVH", "VFADB", "VFASB", "VFCEDB", "VFCHEDB", "VFCHSB", "VFDDB",
    "VFDSB", "VFLCDB", "VFLCSB", "VFLPDB", "VFLPSB", "VFMADB", "VFMASB", "VFMDB", "VFMSB", "VFSDB", "VFSQDB", "VFSQSB", "VFSSB", "VGBM", "VL", "VLCB",
    "VLCF", "VLCG", "VLCH", "VLGVB", "VLGVG", "VLR", "VLVGF", "VLVGP", "VMAEB", "VMAEF", "VMAEH", "VMALEB", "VMEB", "VMEH", "VMHB", "VMHF", "VMHH",
    "VMLB", "VMLF", "VMLHB", "VMLHF", "VMLHH", "VMLHW", "VMNB", "VMNF", "VMNG", "VMNH", "VMNLB", "VMNLF", "VMNLG", "VMNLH", "VMXB", "VMXF", "VMXG",
    "VMXH", "VMXLB", "VMXLF", "VMXLG", "VMXLH", "VN", "VNO", "VO", "VREPB", "VREPF", "VREPG", "VREPH", "VREPIB", "VSB", "VSEL", "VSF", "VSG", "VSH",
    "VSLDB", "VST", "VSUMB", "VSUMGF", "VSUMGH", "VSUMH", "VX", "WFMAXDB", "WFMAXSB", "WFMINDB", "WFMINSB", "XC", "XG", "XILF", "XIY", "XY", "ZAP",
};

static int check(const char *const *names, size_t count, size_t bytes)
{
    int failures = 0;
    for (size_t i = 0; i < count; i++) {
        size_t measured = systemz_instruction_bytes(names[i]);
        if (measured != bytes) {
            fprintf(stderr, "[FAIL] %s counts %zu bytes, encodes in %zu\n", names[i], measured, bytes);
            failures++;
        }
    }
    return failures;
}

int main(void)
{
    int failures = check(bytes2, sizeof(bytes2) / sizeof(bytes2[0]), 2) + check(bytes4, sizeof(bytes4) / sizeof(bytes4[0]), 4) +
                   check(bytes6, sizeof(bytes6) / sizeof(bytes6[0]), 6);
    if (failures)
        return 1;
    printf("systemz_length_regression: all passed\n");
    return 0;
}
