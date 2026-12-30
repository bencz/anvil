/*
 * MCC - Micro C Compiler
 * Main entry point
 */

#include "mcc.h"
#include <anvil/anvil_opt.h>
#include "platform/host.h"
#include "target.h"

/* mcc_options_t.disabled_passes keeps one bit per built-in pass (a negative array size fails the C99 build otherwise). */
typedef char mcc_disabled_passes_fit[ANVIL_PASS_COUNT <= 64 ? 1 : -1];

static void print_version(void)
{
    printf("MCC - Micro C Compiler version %s\n", MCC_VERSION_STRING);
    printf("Using ANVIL for code generation\n");
}

/* Prints the relocation model MCC's code for the options' target has, as
 * code generation sets it: 0, or 1 when the target refuses the model. */
static int print_target_reloc_model(const mcc_options_t *opts)
{
    static const char *const names[] = {
        [ANVIL_RELOC_STATIC] = "static",
        [ANVIL_RELOC_PIE] = "pie",
        [ANVIL_RELOC_PIC] = "pic",
    };
    anvil_ctx_t *anvil = anvil_ctx_create_for_target(mcc_arch_to_anvil(opts->arch), NULL);
    bool ready = anvil && anvil_ctx_set_abi(anvil, mcc_target_model(opts->arch)->abi) == ANVIL_OK;
    if (!ready || !mcc_codegen_apply_reloc_model(anvil, opts)) {
        fprintf(stderr, "Error: %s: %s\n", mcc_arch_name(opts->arch), anvil ? anvil_ctx_get_error(anvil) : "no ANVIL context");
        anvil_ctx_destroy(anvil);
        return 1;
    }
    anvil_reloc_model_t model = anvil_ctx_get_reloc_model(anvil);
    anvil_ctx_destroy(anvil);
    if (model >= sizeof names / sizeof names[0] || !names[model]) {
        fprintf(stderr, "Error: %s: relocation model %d has no name\n", mcc_arch_name(opts->arch), (int)model);
        return 1;
    }
    printf("%s\n", names[model]);
    return 0;
}

static void print_usage(const char *prog)
{
    printf("Usage: %s [options] <input.c> [input2.c ...]\n", prog);
    printf("\nOptions:\n");
    printf("  -o <file>         Output file (default: stdout)\n");
    printf("  -std=<standard>   C language standard:\n");
    printf("                      c89, c90, c99, c11, c17, c23 (ISO standards)\n");
    printf("                      gnu89, gnu99, gnu11 (GNU extensions)\n");
    printf("  -arch=<arch>, --target=<arch>  Target architecture:\n");
    printf("                      x86, x86_64, s370, s370_xa, s390, zarch, s390x\n");
    printf("                      ppc32, ppc64, ppc64le, arm64, arm64_macos\n");
    printf("                      x86_64_windows (Windows x64, LLP64), m68k\n");
    printf("                    or architecture, system and linkage:\n");
    printf("                      s370-mvs, s370xa-mvs, s390-mvs, zarch-zos (the OS linkage of MVS and z/OS)\n");
    printf("                      s370-arena, s370xa-arena, s390-arena, zarch-arena (ANVIL's arena linkage, the default)\n");
    printf("                      s390x-linux (as s390x)\n");
    printf("                      (default: the host MCC was built for)\n");
    printf("  -O<level>         Optimization level (0, g, 1, 2, 3)\n");
    printf("  -fno-fp-vectorize Keep FP code scalar (FP lane packing is the default: same results, exception order may change)\n");
    printf("  -fassociative-math  Allow reordering FP additions (vectorized FP sums)\n");
    printf("  -ffp-contract=fast  Allow fusing a*b+c into one multiply-add (one rounding)\n");
    printf("  -frounding-math, -ffp-model=strict  Code reads the FP environment (as #pragma STDC FENV_ACCESS ON):\n");
    printf("                      FP operations run only where written; -fno-rounding-math, -ffp-model=precise undo it\n");
    printf("  -fno-builtin, -ffreestanding  Treat standard library names as ordinary functions; keep memory loops as loops\n");
    printf("  -fexec-charset=<name>  Character set of strings and character constants: %s\n", mcc_charset_names());
    printf("                      (default: IBM-1047 on the MVS and z/OS targets, UTF-8 elsewhere)\n");
    printf("  -fschedule-insns  Schedule instructions by the CPU model on every model (default: in-order models from -O2)\n");
    printf("  -fno-schedule-insns  Keep the instructions in their generated order\n");
    printf("  -fno-math-errno   Math routines need not set errno (sqrt becomes one instruction)\n");
    printf("  -fwrapv           Signed integer overflow wraps (otherwise undefined, as in ISO C)\n");
    printf("  -g, -g0           Source-level debug information (DWARF lines, functions, types, variables), or none\n");
    printf("  -fno-strict-aliasing  Objects of different types may overlap (otherwise ISO C's effective-type rules hold)\n");
    printf("  -fPIC, -fPIE      Position-independent code for a shared object / executable\n");
    printf("  -fno-pic          Static code (absolute or PC-relative addresses)\n");
    printf("  -E                Preprocess only\n");
    printf("  -fsyntax-only     Parse and check syntax only\n");
    printf("  -dump-ast         Print AST\n");
    printf("  -dump-sema        Print semantic analysis info (symbol table)\n");
    printf("  -dump-sema-verbose Print detailed semantic analysis (all info)\n");
    printf("  -dump-ir          Dump ANVIL IR (for debugging)\n");
    printf("  -dump-ir-opt      Dump ANVIL IR after optimization\n");
    printf("  -dump-mir         Write each function's MachineIR after register allocation to stderr\n");
    printf("  -mcpu=<cpu>[+<feature>|+no<feature>...]\n");
    printf("                    CPU model and feature changes (e.g. i486, haswell+avx512vl, power9+nohtm); default per architecture\n");
    printf("  -mprefer-vector-width=<bits|none>  Widest vectors the vectorizers form (a power of two, at least 8)\n");
    printf("  -fdisable-pass=<name>  Skip one optimization pass (e.g. gvn, licm), to isolate a pass's effect\n");
    printf("  -I<path>          Add include path\n");
    printf("  -D<name>[=value]  Define macro\n");
    printf("  -Wall             Enable all warnings\n");
    printf("  -Wextra           Enable extra warnings\n");
    printf("  -Werror           Treat warnings as errors\n");
    printf("  -v                Verbose output\n");
    printf("  -print-arch       Print the target's -arch name (without -arch: the host's) and exit\n");
    printf("  -print-reloc-model  Print the relocation model of the code (static, pie or pic) and exit\n");
    printf("  --version         Print version\n");
    printf("  --help            Print this help\n");
    printf("\nMultiple input files are compiled into a single output.\n");
}

/* Target names of architecture, system and linkage. */
static const struct {
    const char *name;
    mcc_arch_t arch;
    anvil_abi_t abi;
} target_names[] = {
    {"s370-mvs", MCC_ARCH_S370, ANVIL_ABI_MVS_OS},
    {"s370xa-mvs", MCC_ARCH_S370_XA, ANVIL_ABI_MVS_OS},
    {"s390-mvs", MCC_ARCH_S390, ANVIL_ABI_MVS_OS},
    {"zarch-zos", MCC_ARCH_ZARCH, ANVIL_ABI_MVS_OS},
    {"s370-arena", MCC_ARCH_S370, ANVIL_ABI_MVS},
    {"s370xa-arena", MCC_ARCH_S370_XA, ANVIL_ABI_MVS},
    {"s390-arena", MCC_ARCH_S390, ANVIL_ABI_MVS},
    {"zarch-arena", MCC_ARCH_ZARCH, ANVIL_ABI_MVS},
    {"s390x-linux", MCC_ARCH_S390X, ANVIL_ABI_DEFAULT},
};

static mcc_arch_t parse_arch(const char *name, anvil_abi_t *abi)
{
    *abi = ANVIL_ABI_DEFAULT;
    for (size_t t = 0; t < sizeof(target_names) / sizeof(target_names[0]); t++) {
        if (strcmp(name, target_names[t].name) == 0) {
            *abi = target_names[t].abi;
            return target_names[t].arch;
        }
    }
    if (strcmp(name, "x86") == 0) return MCC_ARCH_X86;
    if (strcmp(name, "x86_64") == 0 || strcmp(name, "x64") == 0) return MCC_ARCH_X86_64;
    if (strcmp(name, "x86_64_windows") == 0 || strcmp(name, "win64") == 0)
        return MCC_ARCH_X86_64_WINDOWS;
    if (strcmp(name, "s370") == 0) return MCC_ARCH_S370;
    if (strcmp(name, "s370_xa") == 0 || strcmp(name, "s370xa") == 0) return MCC_ARCH_S370_XA;
    if (strcmp(name, "s390") == 0) return MCC_ARCH_S390;
    if (strcmp(name, "zarch") == 0 || strcmp(name, "z") == 0) return MCC_ARCH_ZARCH;
    if (strcmp(name, "s390x") == 0) return MCC_ARCH_S390X;
    if (strcmp(name, "ppc32") == 0 || strcmp(name, "ppc") == 0) return MCC_ARCH_PPC32;
    if (strcmp(name, "ppc64") == 0) return MCC_ARCH_PPC64;
    if (strcmp(name, "ppc64le") == 0) return MCC_ARCH_PPC64LE;
    if (strcmp(name, "arm64") == 0 || strcmp(name, "aarch64") == 0) return MCC_ARCH_ARM64;
    if (strcmp(name, "arm64_macos") == 0 || strcmp(name, "macos") == 0) return MCC_ARCH_ARM64_MACOS;
    if (strcmp(name, "m68k") == 0) return MCC_ARCH_M68K;
    return MCC_ARCH_COUNT; /* Invalid */
}

static bool append_cli_value(const char ***values, size_t *count,
                             size_t *capacity, const char *value)
{
    if (!values || !count || !capacity || !value) return false;
    if (*count == SIZE_MAX) return false;
    if (*count == *capacity) {
        size_t new_capacity;
        if (*capacity == 0) {
            new_capacity = 8;
        } else {
            if (*capacity > SIZE_MAX / 2) return false;
            new_capacity = *capacity * 2;
        }
        if (new_capacity > SIZE_MAX / sizeof(**values)) return false;
        void *new_values = realloc((void *)*values,
                                   new_capacity * sizeof(**values));
        if (!new_values) return false;
        *values = new_values;
        *capacity = new_capacity;
    }
    (*values)[(*count)++] = value;
    return true;
}

/* Parse a single file and return AST (used for multi-file compilation) */
static mcc_ast_node_t *parse_file(mcc_context_t *ctx, const char *filename, unsigned unit, mcc_preprocessor_t **out_pp, mcc_parser_t **out_parser)
{
    /* Create preprocessor */
    mcc_preprocessor_t *pp = mcc_preprocessor_create(ctx);
    if (!pp) {
        mcc_fatal(ctx, "Failed to create preprocessor");
        return NULL;
    }
    
    /* Add include paths */
    for (size_t i = 0; i < ctx->options.num_include_paths; i++) {
        mcc_preprocessor_add_include_path(pp, ctx->options.include_paths[i]);
    }
    
    /* Add defines */
    for (size_t i = 0; i < ctx->options.num_defines; i++) {
        const char *def = ctx->options.defines[i];
        const char *eq = strchr(def, '=');
        if (eq) {
            char *name = mcc_alloc(ctx, eq - def + 1);
            memcpy(name, def, eq - def);
            name[eq - def] = '\0';
            mcc_preprocessor_define(pp, name, eq + 1);
        } else {
            mcc_preprocessor_define(pp, def, "1");
        }
    }
    
    /* Define built-in macros */
    mcc_preprocessor_define_builtins(pp);
    
    /* Run preprocessor */
    mcc_token_t *tokens = mcc_preprocessor_run(pp, filename);
    if (mcc_has_errors(ctx)) {
        mcc_preprocessor_destroy(pp);
        return NULL;
    }
    
    /* Preprocess only? */
    if (ctx->options.preprocess_only) {
        /* Output preprocessed tokens */
        FILE *out = stdout;
        if (ctx->options.output_file) {
            out = fopen(ctx->options.output_file, "a"); /* Append for multi-file */
            if (!out) {
                mcc_fatal(ctx, "Cannot open output file: %s", ctx->options.output_file);
                mcc_preprocessor_destroy(pp);
                return NULL;
            }
        }
        
        fprintf(out, "/* File: %s */\n", filename);
        for (mcc_token_t *tok = tokens; tok && tok->type != TOK_EOF; tok = tok->next) {
            /* A line break separates tokens as a space does: without it, "int\nx" would print "intx". */
            if (tok->at_bol && tok != tokens) fputc('\n', out);
            else if (tok->has_space) fputc(' ', out);
            fprintf(out, "%s", mcc_token_to_string(tok));
        }
        fputc('\n', out);
        
        if (ctx->options.output_file) fclose(out);
        mcc_preprocessor_destroy(pp);
        return NULL; /* Signal preprocess-only mode */
    }
    
    /* Create parser */
    mcc_parser_t *parser = mcc_parser_create(ctx, pp);
    if (!parser) {
        mcc_fatal(ctx, "Failed to create parser");
        mcc_preprocessor_destroy(pp);
        return NULL;
    }
    parser->unit = unit;
    
    /* Parse */
    mcc_ast_node_t *ast = mcc_parser_parse(parser);
    if (mcc_has_errors(ctx)) {
        mcc_parser_destroy(parser);
        mcc_preprocessor_destroy(pp);
        return NULL;
    }
    
    /* Return preprocessor and parser for later cleanup */
    *out_pp = pp;
    *out_parser = parser;

    return ast;
}

/* Extract Anvil IR from the codegen and write it to `<output>.ir` (or
 * `output.ir` if no -o was given). Called by both compile_file and
 * compile_files. */
static void dump_ir_if_requested(mcc_context_t *ctx, mcc_codegen_t *cg)
{
    if ((!ctx->options.dump_ir && !ctx->options.dump_ir_optimized) || !cg->anvil_mod) return;

    /* The same passes code generation runs; it finds them at a fixpoint. */
    if (ctx->options.dump_ir_optimized && anvil_module_optimize(cg->anvil_mod) != ANVIL_OK)
        fprintf(stderr, "Warning: optimizer failed before the IR dump\n");

    char ir_filename[512];
    if (ctx->options.output_file) {
        snprintf(ir_filename, sizeof(ir_filename), "%s.ir", ctx->options.output_file);
    } else {
        snprintf(ir_filename, sizeof(ir_filename), "output.ir");
    }
    FILE *ir_file = fopen(ir_filename, "w");
    if (ir_file) {
        fprintf(ir_file, "; ANVIL IR Dump\n\n");
        anvil_dump_module(ir_file, cg->anvil_mod);
        fclose(ir_file);
        fprintf(stderr, "IR dump written to: %s\n", ir_filename);
    } else {
        fprintf(stderr, "Warning: Could not write IR dump to %s\n", ir_filename);
    }
}

/* Compile a single file (legacy function for backward compatibility) */
static int compile_file(mcc_context_t *ctx, const char *filename)
{
    mcc_preprocessor_t *pp = NULL;
    mcc_parser_t *parser = NULL;
    
    mcc_ast_node_t *ast = parse_file(ctx, filename, 0, &pp, &parser);
    
    /* Handle preprocess-only mode */
    if (ctx->options.preprocess_only) {
        return mcc_has_errors(ctx) ? 1 : 0;
    }
    
    if (!ast) {
        return 1;
    }
    
    /* Dump AST? */
    if (ctx->options.emit_ast) {
        FILE *out = stdout;
        if (ctx->options.output_file) {
            out = fopen(ctx->options.output_file, "w");
        }
        mcc_ast_dump(ast, out);
        if (ctx->options.output_file) fclose(out);
        mcc_parser_destroy(parser);
        mcc_preprocessor_destroy(pp);
        return 0;
    }
    
    /* Semantic analysis */
    mcc_sema_t *sema = mcc_sema_create(ctx);
    if (!mcc_sema_analyze(sema, ast)) {
        mcc_sema_destroy(sema);
        mcc_parser_destroy(parser);
        mcc_preprocessor_destroy(pp);
        return 1;
    }

    /* Like conventional -fsyntax-only, validate both grammar and language
     * semantics, but stop before IR/code generation. Parse-only success hid
     * undefined labels, ambiguous promoted members, and type errors. */
    if (ctx->options.syntax_only) {
        printf("Syntax OK\n");
        mcc_sema_destroy(sema);
        mcc_parser_destroy(parser);
        mcc_preprocessor_destroy(pp);
        return 0;
    }
    
    /* Dump sema? */
    if (ctx->options.emit_sema || ctx->options.emit_sema_verbose) {
        FILE *out = stdout;
        if (ctx->options.output_file) {
            out = fopen(ctx->options.output_file, "w");
        }
        if (ctx->options.emit_sema_verbose) {
            mcc_sema_dump_verbose(sema, ast, out);
        } else {
            mcc_sema_dump_full(sema, ast, out);
        }
        if (ctx->options.output_file) fclose(out);
        mcc_sema_destroy(sema);
        mcc_parser_destroy(parser);
        mcc_preprocessor_destroy(pp);
        return 0;
    }
    
    /* Code generation - use symtab and types from sema */
    mcc_codegen_t *cg = mcc_codegen_create(ctx, sema->symtab, sema->types);
    if (!cg || !mcc_codegen_set_target(cg, ctx->options.arch)) {
        mcc_codegen_destroy(cg);
        mcc_sema_destroy(sema);
        mcc_parser_destroy(parser);
        mcc_preprocessor_destroy(pp);
        return 1;
    }
    mcc_codegen_set_opt_level(cg, ctx->options.opt_level);
    
    if (!mcc_codegen_generate(cg, ast)) {
        mcc_codegen_destroy(cg);
        mcc_sema_destroy(sema);
        mcc_parser_destroy(parser);
        mcc_preprocessor_destroy(pp);
        return 1;
    }
    
    /* Dump IR if requested */
    dump_ir_if_requested(ctx, cg);

    /* Get output */
    size_t output_len;
    char *output = mcc_codegen_get_output(cg, &output_len);
    if (!output) {
        mcc_codegen_destroy(cg);
        mcc_sema_destroy(sema);
        mcc_parser_destroy(parser);
        mcc_preprocessor_destroy(pp);
        return 1;
    }

    /* Write output */
    FILE *out = stdout;
    if (ctx->options.output_file) {
        out = fopen(ctx->options.output_file, "w");
        if (!out) {
            mcc_fatal(ctx, "Cannot open output file: %s", ctx->options.output_file);
            free(output);
            mcc_codegen_destroy(cg);
            mcc_sema_destroy(sema);
            mcc_parser_destroy(parser);
            mcc_preprocessor_destroy(pp);
            return 1;
        }
    }
    
    fwrite(output, 1, output_len, out);
    
    if (ctx->options.output_file) fclose(out);
    
    /* Cleanup */
    free(output);
    mcc_codegen_destroy(cg);
    mcc_sema_destroy(sema);
    mcc_parser_destroy(parser);
    mcc_preprocessor_destroy(pp);
    
    return 0;
}

/* Compile multiple files into a single output */
static int compile_files(mcc_context_t *ctx, const char **files, size_t num_files)
{
    if (num_files == 0) {
        mcc_fatal(ctx, "No input files");
        return 1;
    }
    
    /* For single file, use the simpler path */
    if (num_files == 1) {
        return compile_file(ctx, files[0]);
    }

    if (num_files > SIZE_MAX / sizeof(void *)) {
        mcc_fatal(ctx, "Input file table size overflow");
        return 1;
    }
    
    /* Arrays to hold parsed data from each file */
    mcc_ast_node_t **asts = calloc(num_files, sizeof(mcc_ast_node_t*));
    mcc_preprocessor_t **pps = calloc(num_files, sizeof(mcc_preprocessor_t*));
    mcc_parser_t **parsers = calloc(num_files, sizeof(mcc_parser_t*));
    
    if (!asts || !pps || !parsers) {
        mcc_fatal(ctx, "Out of memory");
        free(asts);
        free(pps);
        free(parsers);
        return 1;
    }
    
    /* Parse all files */
    for (size_t i = 0; i < num_files; i++) {
        if (ctx->options.verbose) {
            fprintf(stderr, "Parsing: %s\n", files[i]);
        }
        
        asts[i] = parse_file(ctx, files[i], (unsigned)i, &pps[i], &parsers[i]);
        
        /* Handle preprocess-only mode */
        if (ctx->options.preprocess_only) {
            continue;
        }
        
        if (!asts[i]) {
            /* Cleanup on error */
            for (size_t j = 0; j < i; j++) {
                if (parsers[j]) mcc_parser_destroy(parsers[j]);
                if (pps[j]) mcc_preprocessor_destroy(pps[j]);
            }
            free(asts);
            free(pps);
            free(parsers);
            return 1;
        }
    }
    
    /* Handle preprocess-only mode */
    if (ctx->options.preprocess_only) {
        free(asts);
        free(pps);
        free(parsers);
        return mcc_has_errors(ctx) ? 1 : 0;
    }
    
    /* Dump AST? */
    if (ctx->options.emit_ast) {
        FILE *out = stdout;
        if (ctx->options.output_file) {
            out = fopen(ctx->options.output_file, "w");
        }
        for (size_t i = 0; i < num_files; i++) {
            fprintf(out, "/* File: %s */\n", files[i]);
            mcc_ast_dump(asts[i], out);
            fprintf(out, "\n");
        }
        if (ctx->options.output_file) fclose(out);
        
        for (size_t i = 0; i < num_files; i++) {
            if (parsers[i]) mcc_parser_destroy(parsers[i]);
            if (pps[i]) mcc_preprocessor_destroy(pps[i]);
        }
        free(asts);
        free(pps);
        free(parsers);
        return 0;
    }
    
    /* Create shared semantic analyzer */
    mcc_sema_t *sema = mcc_sema_create(ctx);
    
    /* Analyze all files with shared symbol table */
    for (size_t i = 0; i < num_files; i++) {
        if (ctx->options.verbose) {
            fprintf(stderr, "Analyzing: %s\n", files[i]);
        }
        
        bool analyzed = mcc_sema_analyze(sema, asts[i]);
        /* Internal-linkage names of this unit must not leak into the next. */
        if (analyzed)
            mcc_symtab_close_unit(sema->symtab, (unsigned)i);
        if (!analyzed) {
            mcc_sema_destroy(sema);
            for (size_t j = 0; j < num_files; j++) {
                if (parsers[j]) mcc_parser_destroy(parsers[j]);
                if (pps[j]) mcc_preprocessor_destroy(pps[j]);
            }
            free(asts);
            free(pps);
            free(parsers);
            return 1;
        }
    }

    if (ctx->options.syntax_only) {
        printf("Syntax OK (%zu files)\n", num_files);
        mcc_sema_destroy(sema);
        for (size_t i = 0; i < num_files; i++) {
            if (parsers[i]) mcc_parser_destroy(parsers[i]);
            if (pps[i]) mcc_preprocessor_destroy(pps[i]);
        }
        free(asts);
        free(pps);
        free(parsers);
        return 0;
    }
    
    /* Dump sema? */
    if (ctx->options.emit_sema || ctx->options.emit_sema_verbose) {
        FILE *out = stdout;
        if (ctx->options.output_file) {
            out = fopen(ctx->options.output_file, "w");
        }
        fprintf(out, "/* Semantic analysis for %zu files */\n\n", num_files);
        /* Dump each AST with full details */
        for (size_t i = 0; i < num_files; i++) {
            fprintf(out, "=== File: %s ===\n\n", files[i]);
            if (ctx->options.emit_sema_verbose) {
                mcc_sema_dump_verbose(sema, asts[i], out);
            } else {
                mcc_sema_dump_full(sema, asts[i], out);
            }
        }
        if (ctx->options.output_file) fclose(out);
        
        mcc_sema_destroy(sema);
        for (size_t i = 0; i < num_files; i++) {
            if (parsers[i]) mcc_parser_destroy(parsers[i]);
            if (pps[i]) mcc_preprocessor_destroy(pps[i]);
        }
        free(asts);
        free(pps);
        free(parsers);
        return 0;
    }
    
    /* Code generation - use shared symtab and types from sema */
    mcc_codegen_t *cg = mcc_codegen_create(ctx, sema->symtab, sema->types);
    if (!cg || !mcc_codegen_set_target(cg, ctx->options.arch)) {
        mcc_codegen_destroy(cg);
        mcc_sema_destroy(sema);
        for (size_t j = 0; j < num_files; j++) {
            if (parsers[j]) mcc_parser_destroy(parsers[j]);
            if (pps[j]) mcc_preprocessor_destroy(pps[j]);
        }
        free(asts);
        free(pps);
        free(parsers);
        return 1;
    }
    mcc_codegen_set_opt_level(cg, ctx->options.opt_level);
    
    /* Every unit's definitions are declared before any body refers to one. */
    bool declared = true;
    for (size_t i = 0; i < num_files; i++)
        declared = mcc_codegen_declare_definitions(cg, asts[i]) && declared;

    /* Add all ASTs to the same module */
    for (size_t i = 0; declared && i < num_files; i++) {
        if (ctx->options.verbose) {
            fprintf(stderr, "Generating code: %s\n", files[i]);
        }
        
        if (!mcc_codegen_add_ast(cg, asts[i])) {
            mcc_codegen_destroy(cg);
            mcc_sema_destroy(sema);
            for (size_t j = 0; j < num_files; j++) {
                if (parsers[j]) mcc_parser_destroy(parsers[j]);
                if (pps[j]) mcc_preprocessor_destroy(pps[j]);
            }
            free(asts);
            free(pps);
            free(parsers);
            return 1;
        }
    }
    
    /* Finalize code generation */
    if (!mcc_codegen_finalize(cg)) {
        mcc_codegen_destroy(cg);
        mcc_sema_destroy(sema);
        for (size_t i = 0; i < num_files; i++) {
            if (parsers[i]) mcc_parser_destroy(parsers[i]);
            if (pps[i]) mcc_preprocessor_destroy(pps[i]);
        }
        free(asts);
        free(pps);
        free(parsers);
        return 1;
    }
    
    /* Dump IR if requested */
    dump_ir_if_requested(ctx, cg);
    
    /* Get output */
    size_t output_len;
    char *output = mcc_codegen_get_output(cg, &output_len);
    if (!output) {
        mcc_codegen_destroy(cg);
        mcc_sema_destroy(sema);
        for (size_t i = 0; i < num_files; i++) {
            if (parsers[i]) mcc_parser_destroy(parsers[i]);
            if (pps[i]) mcc_preprocessor_destroy(pps[i]);
        }
        free(asts);
        free(pps);
        free(parsers);
        return 1;
    }
    
    /* Write output */
    FILE *out = stdout;
    if (ctx->options.output_file) {
        out = fopen(ctx->options.output_file, "w");
        if (!out) {
            mcc_fatal(ctx, "Cannot open output file: %s", ctx->options.output_file);
            free(output);
            mcc_codegen_destroy(cg);
            mcc_sema_destroy(sema);
            for (size_t i = 0; i < num_files; i++) {
                if (parsers[i]) mcc_parser_destroy(parsers[i]);
                if (pps[i]) mcc_preprocessor_destroy(pps[i]);
            }
            free(asts);
            free(pps);
            free(parsers);
            return 1;
        }
    }
    
    fwrite(output, 1, output_len, out);
    
    if (ctx->options.output_file) fclose(out);
    
    /* Cleanup */
    free(output);
    mcc_codegen_destroy(cg);
    mcc_sema_destroy(sema);
    for (size_t i = 0; i < num_files; i++) {
        if (parsers[i]) mcc_parser_destroy(parsers[i]);
        if (pps[i]) mcc_preprocessor_destroy(pps[i]);
    }
    free(asts);
    free(pps);
    free(parsers);
    
    return 0;
}

int main(int argc, char **argv)
{
    mcc_options_t opts = {0};
    opts.arch = mcc_host.default_target;
    opts.opt_level = MCC_OPT_NONE;
    /* ANVIL's default: independent FP lanes may share an instruction
     * (results unchanged); -fno-fp-vectorize keeps scalar FP code. */
    opts.fp_vectorization = true;
    opts.c_std = MCC_STD_DEFAULT; /* Default to C89 */
    
    /* Dynamic arrays for include paths and defines */
    const char **include_paths = NULL;
    size_t num_include_paths = 0;
    size_t cap_include_paths = 0;
    
    const char **defines = NULL;
    size_t num_defines = 0;
    size_t cap_defines = 0;
    
    /* Multiple input files support */
    const char **input_files = NULL;
    size_t num_input_files = 0;
    size_t cap_input_files = 0;

    bool print_arch = false;
    bool print_reloc_model = false;

    /* Parse arguments */
    for (int i = 1; i < argc; i++) {
        const char *arg = argv[i];
        
        if (strcmp(arg, "--help") == 0 || strcmp(arg, "-h") == 0) {
            print_usage(argv[0]);
            return 0;
        }
        
        if (strcmp(arg, "--version") == 0) {
            print_version();
            return 0;
        }
        
        if (strcmp(arg, "-o") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "Error: -o requires an argument\n");
                return 1;
            }
            opts.output_file = argv[++i];
            continue;
        }
        
        if (strcmp(arg, "-fPIC") == 0 || strcmp(arg, "-fpic") == 0 || strcmp(arg, "-fPIE") == 0 || strcmp(arg, "-fpie") == 0 ||
            strcmp(arg, "-fno-pic") == 0 || strcmp(arg, "-fno-pie") == 0)
        {
            opts.reloc_model = strcasecmp(arg, "-fpic") == 0 ? ANVIL_RELOC_PIC : strcasecmp(arg, "-fpie") == 0 ? ANVIL_RELOC_PIE : ANVIL_RELOC_STATIC;
            continue;
        }

        if (strncmp(arg, "-fexec-charset=", strlen("-fexec-charset=")) == 0)
        {
            mcc_charset_t charset;
            if (!mcc_charset_parse(arg + strlen("-fexec-charset="), &charset)) {
                fprintf(stderr, "Error: unknown execution character set '%s' (known: %s)\n", arg + strlen("-fexec-charset="), mcc_charset_names());
                return 1;
            }
            opts.exec_charset = (int)charset;
            continue;
        }

        if (strcmp(arg, "-ffp-vectorize") == 0 || strcmp(arg, "-fno-fp-vectorize") == 0)
        {
            opts.fp_vectorization = strcmp(arg, "-ffp-vectorize") == 0;
            continue;
        }

        if (strcmp(arg, "-fassociative-math") == 0 || strcmp(arg, "-fno-associative-math") == 0)
        {
            opts.fp_reassociation = strcmp(arg, "-fassociative-math") == 0;
            continue;
        }

        if (strcmp(arg, "-frounding-math") == 0 || strcmp(arg, "-fno-rounding-math") == 0 || strcmp(arg, "-ffp-model=strict") == 0 ||
            strcmp(arg, "-ffp-model=precise") == 0)
        {
            opts.fp_environment_access = strcmp(arg, "-frounding-math") == 0 || strcmp(arg, "-ffp-model=strict") == 0;
            continue;
        }

        if (strcmp(arg, "-ffp-contract=fast") == 0 || strcmp(arg, "-ffp-contract=off") == 0)
        {
            opts.fp_contraction = strcmp(arg, "-ffp-contract=fast") == 0;
            continue;
        }

        if (strcmp(arg, "-fno-builtin") == 0 || strcmp(arg, "-ffreestanding") == 0 || strcmp(arg, "-fbuiltin") == 0)
        {
            opts.no_builtin = strcmp(arg, "-fbuiltin") != 0;
            continue;
        }

        if (strcmp(arg, "-g") == 0 || strcmp(arg, "-g0") == 0)
        {
            opts.debug_info = strcmp(arg, "-g") == 0;
            continue;
        }

        if (strcmp(arg, "-fschedule-insns") == 0 || strcmp(arg, "-fno-schedule-insns") == 0)
        {
            opts.scheduling = strcmp(arg, "-fschedule-insns") == 0 ? ANVIL_SCHEDULE_ALWAYS : ANVIL_SCHEDULE_OFF;
            continue;
        }

        if (strcmp(arg, "-fwrapv") == 0 || strcmp(arg, "-fno-wrapv") == 0)
        {
            opts.wrapv = strcmp(arg, "-fwrapv") == 0;
            continue;
        }

        if (strcmp(arg, "-fno-strict-aliasing") == 0 || strcmp(arg, "-fstrict-aliasing") == 0)
        {
            opts.no_strict_aliasing = strcmp(arg, "-fno-strict-aliasing") == 0;
            continue;
        }

        if (strcmp(arg, "-fno-math-errno") == 0 || strcmp(arg, "-fmath-errno") == 0)
        {
            opts.no_math_errno = strcmp(arg, "-fno-math-errno") == 0;
            continue;
        }

        if (strncmp(arg, "-std=", 5) == 0) {
            opts.c_std = mcc_c_std_from_name(arg + 5);
            if (opts.c_std == MCC_STD_DEFAULT && strcmp(arg + 5, "default") != 0) {
                fprintf(stderr, "Error: Unknown C standard: %s\n", arg + 5);
                fprintf(stderr, "Valid standards: c89, c90, c99, c11, c17, c23, gnu89, gnu99, gnu11\n");
                return 1;
            }
            continue;
        }
        
        if (strncmp(arg, "-arch=", 6) == 0 || strncmp(arg, "--target=", 9) == 0) {
            const char *name = strchr(arg, '=') + 1;
            opts.arch = parse_arch(name, &opts.abi);
            if (opts.arch == MCC_ARCH_COUNT) {
                fprintf(stderr, "Error: Unknown architecture: %s\n", name);
                return 1;
            }
            continue;
        }
        
        if (strncmp(arg, "-O", 2) == 0) {
            char c = arg[2];
            if (c == 'g') {
                opts.opt_level = MCC_OPT_DEBUG;
            } else if (c >= '0' && c <= '3') {
                /* Map 0->NONE, 1->BASIC, 2->STANDARD, 3->AGGRESSIVE */
                static const mcc_opt_level_t levels[] = {
                    MCC_OPT_NONE, MCC_OPT_BASIC, MCC_OPT_STANDARD, MCC_OPT_AGGRESSIVE
                };
                opts.opt_level = levels[c - '0'];
            } else {
                fprintf(stderr, "Error: Invalid optimization level: %s\n", arg);
                fprintf(stderr, "Valid levels: -O0, -Og, -O1, -O2, -O3\n");
                return 1;
            }
            continue;
        }
        
        if (strcmp(arg, "-E") == 0) {
            opts.preprocess_only = true;
            continue;
        }
        
        if (strcmp(arg, "-fsyntax-only") == 0) {
            opts.syntax_only = true;
            continue;
        }
        
        if (strcmp(arg, "-dump-ast") == 0) {
            opts.emit_ast = true;
            continue;
        }
        
        if (strcmp(arg, "-dump-sema") == 0) {
            opts.emit_sema = true;
            continue;
        }
        
        if (strcmp(arg, "-dump-sema-verbose") == 0) {
            opts.emit_sema_verbose = true;
            continue;
        }
        
        if (strncmp(arg, "-mcpu=", 6) == 0) {
            opts.cpu = arg + 6;
            continue;
        }

        if (strncmp(arg, "-mprefer-vector-width=", 22) == 0) {
            const char *width = arg + 22;
            char *end = NULL;
            unsigned long bits = strcmp(width, "none") == 0 ? 0 : strtoul(width, &end, 10);
            if (end && (*end || bits < 8 || bits % 8 || (bits & (bits - 1)))) {
                fprintf(stderr, "Error: -mprefer-vector-width needs a power of two of 8 bits or more, or none: %s\n", width);
                return 1;
            }
            opts.vector_width_limit = bits / 8;
            continue;
        }

        static const char disable_pass[] = "-fdisable-pass=";
        if (strncmp(arg, disable_pass, sizeof(disable_pass) - 1) == 0) {
            const char *name = arg + sizeof(disable_pass) - 1;
            anvil_pass_id_t pass = anvil_pass_find(name);
            if (pass == ANVIL_PASS_CUSTOM) {
                fprintf(stderr, "Error: unknown optimization pass '%s'; the passes are:", name);
                for (int id = 0; id < ANVIL_PASS_COUNT; id++) {
                    const anvil_pass_info_t *info = anvil_pass_get_info((anvil_pass_id_t)id);
                    if (info) fprintf(stderr, " %s", info->name);
                }
                fputc('\n', stderr);
                return 1;
            }
            opts.disabled_passes |= UINT64_C(1) << pass;
            continue;
        }

        if (strcmp(arg, "-dump-mir") == 0) {
            opts.dump_mir = true;
            continue;
        }

        if (strcmp(arg, "-dump-ir-opt") == 0) {
            opts.dump_ir_optimized = true;
            continue;
        }

        if (strcmp(arg, "-dump-ir") == 0) {
            opts.dump_ir = true;
            continue;
        }
        
        if (strncmp(arg, "-I", 2) == 0) {
            if (!arg[2] && i + 1 >= argc) {
                fprintf(stderr, "Error: -I requires an argument\n");
                free(include_paths); free(defines); free(input_files);
                return 1;
            }
            const char *path = arg[2] ? arg + 2 : argv[++i];
            if (!append_cli_value(&include_paths, &num_include_paths,
                                  &cap_include_paths, path)) {
                fprintf(stderr, "Error: include path list is too large or out of memory\n");
                free(include_paths); free(defines); free(input_files);
                return 1;
            }
            continue;
        }
        
        if (strncmp(arg, "-D", 2) == 0) {
            if (!arg[2] && i + 1 >= argc) {
                fprintf(stderr, "Error: -D requires an argument\n");
                free(include_paths); free(defines); free(input_files);
                return 1;
            }
            const char *def = arg[2] ? arg + 2 : argv[++i];
            if (!append_cli_value(&defines, &num_defines,
                                  &cap_defines, def)) {
                fprintf(stderr, "Error: define list is too large or out of memory\n");
                free(include_paths); free(defines); free(input_files);
                return 1;
            }
            continue;
        }
        
        if (strcmp(arg, "-Wall") == 0) {
            opts.warn_all = true;
            continue;
        }
        
        if (strcmp(arg, "-Wextra") == 0) {
            opts.warn_extra = true;
            continue;
        }
        
        if (strcmp(arg, "-Werror") == 0) {
            opts.warn_error = true;
            continue;
        }
        
        if (strcmp(arg, "-v") == 0) {
            opts.verbose = true;
            continue;
        }

        if (strcmp(arg, "-print-arch") == 0) {
            print_arch = true;
            continue;
        }

        if (strcmp(arg, "-print-reloc-model") == 0) {
            print_reloc_model = true;
            continue;
        }
        
        if (arg[0] == '-') {
            fprintf(stderr, "Error: Unknown option: %s\n", arg);
            return 1;
        }
        
        /* Input file - add to list */
        if (!append_cli_value(&input_files, &num_input_files,
                              &cap_input_files, arg)) {
            fprintf(stderr, "Error: input file list is too large or out of memory\n");
            free(include_paths); free(defines); free(input_files);
            return 1;
        }
    }

    if (opts.arch == MCC_ARCH_COUNT) {
        fprintf(stderr, "Error: no target for this host: name one with -arch=\n");
        free(include_paths);
        free(defines);
        free(input_files);
        return 1;
    }

    if (opts.arch == mcc_host.default_target)
        opts.host_reloc_model = mcc_host.default_reloc_model;

    if (print_arch) {
        printf("%s\n", mcc_arch_name(opts.arch));
        free(include_paths);
        free(defines);
        free(input_files);
        return 0;
    }

    if (print_reloc_model) {
        free(include_paths);
        free(defines);
        free(input_files);
        return print_target_reloc_model(&opts);
    }

    if (num_input_files == 0) {
        fprintf(stderr, "Error: No input file\n");
        print_usage(argv[0]);
        return 1;
    }
    
    opts.include_paths = include_paths;
    opts.num_include_paths = num_include_paths;
    opts.defines = defines;
    opts.num_defines = num_defines;
    opts.input_files = input_files;
    opts.num_input_files = num_input_files;
    
    /* Create context */
    mcc_context_t *ctx = mcc_context_create();
    if (!ctx) {
        fprintf(stderr, "Error: Failed to create compiler context\n");
        return 1;
    }
    
    static char directory[MCC_MAX_STRING_LEN];
    if (opts.debug_info && mcc_host.current_directory && mcc_host.current_directory(directory, sizeof(directory)))
        opts.debug_directory = directory;
    mcc_context_set_options(ctx, &opts);
    
    /* Print configuration in verbose mode */
    if (opts.verbose) {
        const mcc_c_std_info_t *std_info = mcc_c_std_get_info(ctx->effective_std);
        fprintf(stderr, "MCC version %s\n", MCC_VERSION_STRING);
        fprintf(stderr, "C standard: %s", std_info ? std_info->name : "unknown");
        if (std_info && std_info->iso_name) {
            fprintf(stderr, " (%s)", std_info->iso_name);
        }
        fprintf(stderr, "\n");
        fprintf(stderr, "Target: %s\n", mcc_arch_name(opts.arch));
        if (opts.opt_level == MCC_OPT_DEBUG) {
            fprintf(stderr, "Optimization: Og (debug)\n");
        } else {
            static const char *const level_names[] = {
                [MCC_OPT_NONE] = "O0",
                [MCC_OPT_BASIC] = "O1",
                [MCC_OPT_STANDARD] = "O2",
                [MCC_OPT_AGGRESSIVE] = "O3"
            };
            const char *name = opts.opt_level <= MCC_OPT_AGGRESSIVE
                ? level_names[opts.opt_level] : NULL;
            fprintf(stderr, "Optimization: %s\n", name ? name : "invalid");
        }
    }
    
    /* Compile all files */
    int result = compile_files(ctx, input_files, num_input_files);
    
    /* Print diagnostics summary */
    if (ctx->error_count > 0 || ctx->warning_count > 0) {
        fprintf(stderr, "%d error(s), %d warning(s)\n",
                ctx->error_count, ctx->warning_count);
    }
    
    /* Cleanup */
    mcc_context_destroy(ctx);
    free(include_paths);
    free(defines);
    free(input_files);
    
    return result;
}
