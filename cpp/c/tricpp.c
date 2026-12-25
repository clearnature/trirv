/* tricpp.c —— C++ 前端 C 移植 driver（0.1.2 骨架→0.1.3 lex）。
 * 子命令形态：selftest-* 为各层自检/差分入口（TDD）；
 * input.cpp output(.c|.hir) 为转译主形态（0.1.12 集成）；W3.7a 起默认 X2 直出 Typed-HIR，
 * TRV_CPP_IR=0（host）或 --text（guest）走 C 文本逃生舱。
 * L8：产物落套件 tmp/，无 bin 缓存。 */
#include "cpp_types.h"
#include "cpp_lexer.h"
#include "cpp_parser.h"
#include "cpp_sema.h"
#include "cpp_lower.h"
#include "cpp_lower_legacy.h"
#include "cpp_constants.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *read_file(const char *path, int *len_out) {
    FILE *fp = fopen(path, "rb");
    if (!fp) { perror(path); exit(2); }
    fseek(fp, 0, SEEK_END);
    long n = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    char *buf = malloc((size_t)n + 1);
    if (fread(buf, 1, (size_t)n, fp) != (size_t)n) {
        fprintf(stderr, "short read: %s\n", path);
        exit(2);
    }
    buf[n] = 0;
    fclose(fp);
    *len_out = (int)n;
    return buf;
}

static void usage(FILE *fp) {
    fprintf(fp,
            "usage: tricpp --version | --help | selftest-types | "
            "selftest-lex file.cpp | selftest-check[-dump] file.cpp | "
            "tricpp [--text] input.cpp output(.c|.hir)\n");
}

int main(int argc, char **argv) {
    int force_c = 0;
    {
        const char *dc = getenv("TRV_DIAG_COL");
        cpp_lex_set_col((dc != NULL && dc[0] == '1' && dc[1] == 0) ? 1 : 0);
    }
    if (argc == 2 && (!strcmp(argv[1], "--version") ||
                      !strcmp(argv[1], "-v"))) {
        printf("tricpp %s\n", TRICPP_VERSION);
        return 0;
    }
    if (argc == 2 && (!strcmp(argv[1], "--help") ||
                      !strcmp(argv[1], "-h"))) {
        usage(stdout);
        return 0;
    }
    if (argc == 4 && !strcmp(argv[1], "--text")) {
        /* W3.7a 逃生舱的 guest 可用形态：自举 port_rt 的 getenv 恒 NULL，
         * VM 自译/自举测试用 --text 显式走 C 文本路径（host 仍可用 TRV_CPP_IR=0）。 */
        force_c = 1;
        argc--;
        argv++;
    }
    if (argc == 2 && !strcmp(argv[1], "selftest-units")) {
        extern int cpp_selftest_units(void);
        return cpp_selftest_units();
    }
    if (argc >= 2 && !strcmp(argv[1], "selftest-types"))
        return ctype_selftest();
    if (argc == 3 && !strcmp(argv[1], "selftest-build")) {
        extern Node *cpp_parse_tu(const char *, int, int *);

        int len;
        FILE *fp = fopen(argv[2], "rb");
        if (!fp) { perror(argv[2]); return 2; }
        fseek(fp, 0, SEEK_END);
        len = (int)ftell(fp);
        fseek(fp, 0, SEEK_SET);
        char *buf = malloc((size_t)len + 1);
        if (fread(buf, 1, (size_t)len, fp) != (size_t)len) return 2;
        buf[len] = 0;
        fclose(fp);
        int hm = 0;
        Node *tu = cpp_parse_tu(buf, len, &hm);
        (void)hm;
        Sema S;
        sema_init(&S);
        int hm2 = 0;
        Node *tu2 = cpp_parse_tu(buf, len, &hm2);
        (void)hm2;
        sema_build_classes(&S, tu2->a);
        sema_build_funcs(&S, tu2->b);
        int nc = S.nclasses, nf = S.nfuncs;
        printf("build OK (classes=%d funcs=%d)\n", nc, nf);
        return 0;
    }
    if (argc == 3 && !strcmp(argv[1], "selftest-parse")) {
        extern Node *cpp_parse_tu(const char *, int, int *);
        int len;
        FILE *fp = fopen(argv[2], "rb");
        if (!fp) { perror(argv[2]); return 2; }
        fseek(fp, 0, SEEK_END);
        len = (int)ftell(fp);
        fseek(fp, 0, SEEK_SET);
        char *buf = malloc((size_t)len + 1);
        if (fread(buf, 1, (size_t)len, fp) != (size_t)len) return 2;
        buf[len] = 0;
        fclose(fp);
        int hm = 0;
        cpp_parse_tu(buf, len, &hm);
        printf("parse OK (main=%d)\n", hm);
        return 0;
    }
    if (argc == 3 && !strcmp(argv[1], "selftest-lex")) {
        int len;
        char *src = read_file(argv[2], &len);
        int n;
        Tok *toks = cpp_lex(src, len, &n);
        for (int i = 0; i < n; i++)
            printf("%s\x1f%s\x1f%d\n", toks[i].kind, toks[i].val, toks[i].line);
        free_tokens(toks, n);
        free(src);
        return 0;
    }
    if (argc == 3 && !strcmp(argv[1], "selftest-check-dump")) {
        extern Node *cpp_parse_tu(const char *, int, int *);
        extern void sema_dump_all(Sema *, Node *);
        int len;
        char *src = read_file(argv[2], &len);
        int hm = 0;
        Node *tu = cpp_parse_tu(src, len, &hm);
        (void)hm;
        Sema S;
        sema_init(&S);
        sema_dump_all(&S, tu);
        return 0;
    }
    if (argc == 3 && !strcmp(argv[1], "selftest-check")) {
        extern Node *cpp_parse_tu(const char *, int, int *);
        int len;
        char *src = read_file(argv[2], &len);
        int hm = 0;
        Node *tu = cpp_parse_tu(src, len, &hm);
        (void)hm;
        Sema S;
        sema_init(&S);
        sema_check_all(&S, tu);
        printf("check OK (classes=%d funcs=%d)\n", S.nclasses, S.nfuncs);
        return 0;
    }
    if (argc == 3 && strncmp(argv[1], "selftest-", 9)) {
        /* 0.1.6 P2 主形态：input.cpp output.c */
        int len;
        char *src = read_file(argv[1], &len);
        int hm = 0;
        Node *tu = cpp_parse_tu(src, len, &hm);
        (void)hm;
        Sema S;
        sema_init(&S);
        sema_check_all(&S, tu);
        /* G3 T1.1：默认路径只走 Typed-HIR；mode0 仅 --text / TRV_CPP_IR=0 显式 legacy 入口。 */
        { int legacy_text = force_c || (getenv("TRV_CPP_IR") && !strcmp(getenv("TRV_CPP_IR"), "0"));
          if (!legacy_text)
              return cpp_ir_emit(&S, tu, argv[2]); }
        return trirv_cpp_legacy_text_run(&S, tu, argv[2]);
    }
    usage(stderr);
    return 2;
}
