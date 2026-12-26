/* cpp_lexer.c —— 词法层实现（0.1.3）。逐条镜像 cpp_lexer.py 语义：
 * - 显式长度遍历（NUL 字节=普通非法字符，非终止符——Python len(src) 同口径）
 * - PUNCT 最长前缀（&& 先于 &，<<= / >>= 先于 << / >>）
 * - 块注释跨行计 line；未终止=lex_error
 * - 字符串保引号，\ 跳下一字符；未终止=lex_error
 * - bytes>=0x80 视作字母（unicode alpha 近似——已文档化边界） */
#include "cpp_lexer.h"
#include "lex_kernel.h"
#include "diag_kernel.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

/* W5.2-4 / B4：关键字表、运算符表、字符类与字符字面量转义解码统一走共享内核
 * cc/lex_kernel.h；本文件只保留 C++ raw-lex 载体、位置/错误与 num 形态。 */

static int lex_diag_col;

void cpp_lex_set_col(int on) {
    lex_diag_col = on;
}

static void lex_error(int line, int col, const char *what) {
    if (lex_diag_col) {
        diag_emit(NULL, DIAG_SEVERITY_ERROR, DIAG_CODE_LEX, "[LexError] L%d:%d: %s\n", line, col, what);
    } else {
        diag_emit(NULL, DIAG_SEVERITY_ERROR, DIAG_CODE_LEX, "[LexError] L%d: %s\n", line, what);
    }
    exit(2);
}

static int is_id_start(unsigned char c) {
    return lex_id_start(c, LEX_DIALECT_CPP);
}

static int is_id_cont(unsigned char c) {
    return lex_id_cont(c, LEX_DIALECT_CPP);
}

static int is_kw(const char *w) {
    return lex_is_keyword(w, LEX_DIALECT_CPP);
}

static char *substr_dup(const char *s, int i, int j) {
    char *b = malloc((size_t)(j - i) + 1);
    memcpy(b, s + i, (size_t)(j - i));
    b[j - i] = 0;
    return b;
}

Tok *cpp_lex(const char *src, int srclen, int *n_out) {
    int cap = 64, n = 0, i = 0, line = 1, line_start = 0;
    Tok *toks = malloc(sizeof(Tok) * (size_t)cap);
    while (i < srclen) {
        unsigned char c = (unsigned char)src[i];
        int tcol = i - line_start + 1;
        if (c == '\n') { line++; line_start = i + 1; i++; continue; }
        if (c == ' ' || c == '\t' || c == '\r') { i++; continue; }
        if (c == '/' && i + 1 < srclen && src[i + 1] == '/') {
            while (i < srclen && src[i] != '\n') i++;
            continue;
        }
        if (c == '/' && i + 1 < srclen && src[i + 1] == '*') {
            int j = i + 2;
            while (j + 1 < srclen && !(src[j] == '*' && src[j + 1] == '/')) {
                if (src[j] == '\n') { line++; line_start = j + 1; }
                j++;
            }
            if (j + 1 >= srclen) lex_error(line, j - line_start + 1, "未闭合块注释");
            i = j + 2;
            continue;
        }
        if (c == '"') {
            int j = i + 1;
            while (j < srclen && src[j] != '"') {
                if (src[j] == '\\') j++;
                j++;
            }
            if (j >= srclen) lex_error(line, tcol, "未闭合字符串");
            if (n == cap) { cap *= 2; toks = realloc(toks, sizeof(Tok) * (size_t)cap); }
            toks[n].kind = "STR"; toks[n].val = substr_dup(src, i, j + 1);
            toks[n].line = line; toks[n].col = tcol; n++;
            i = j + 1;
            continue;
        }
        if (c == '\'') {
            /* 2026-12-05 第一档：字符字面量 → CHAR token（VAL=十进制码）。
             * 转义规则走共享内核 cc/lex_kernel.h（W5.2-4/B4）；多字符、
             * 值 >242（char 值域 0..242）=lex_error。 */
            int j = i + 1, val = 0;
            char msg[96];
            if (j >= srclen) lex_error(line, tcol, "未闭合字符字面量");
            if (src[j] == '\\') {
                j++;
                if (j >= srclen) lex_error(line, tcol, "未闭合字符字面量");
                {
                    LexEscape e = lex_parse_escape(src + j);
                    if (e.kind == LEX_ESCAPE_UNKNOWN) {
                        snprintf(msg, sizeof msg, "未知转义 \\%c", (char)e.escaped);
                        lex_error(line, tcol, msg);
                    }
                    if (e.kind == LEX_ESCAPE_NO_HEX) {
                        lex_error(line, tcol, "字符字面量 \\x 无十六进制位");
                    }
                    val = e.val_raw;
                    j += e.consumed;
                }
            } else {
                val = (unsigned char)src[j];
                j++;
            }
            if (j >= srclen || src[j] == '\n' || src[j] == '\r')   /* 行尾未闭合≠多字符 */
                lex_error(line, tcol, "未闭合字符字面量");
            if (src[j] != '\'')
                lex_error(line, tcol, "字符字面量须为单字符（多字符=子集外）");
            if (val > 242) {         /* char 在两后端均 0..242 回绕（2026-12-05 实测） */
                snprintf(msg, sizeof msg,
                         "字符字面量 %d 超出 char 值域（0..242）——子集外", val);
                lex_error(line, tcol, msg);
            }
            if (n == cap) { cap *= 2; toks = realloc(toks, sizeof(Tok) * (size_t)cap); }
            snprintf(msg, sizeof msg, "%d", val);
            toks[n].kind = "CHAR"; toks[n].val = substr_dup(msg, 0, (int)strlen(msg));
            toks[n].line = line; toks[n].col = tcol; n++;
            i = j + 1;
            continue;
        }
        if (lex_is_digit(c)) {
            int j = i;
            while (j < srclen && (is_id_cont((unsigned char)src[j])
                                  || src[j] == '.')) j++;
            if (n == cap) { cap *= 2; toks = realloc(toks, sizeof(Tok) * (size_t)cap); }
            toks[n].kind = "NUM"; toks[n].val = substr_dup(src, i, j);
            toks[n].line = line; toks[n].col = tcol; n++;
            i = j;
            continue;
        }
        if (is_id_start(c)) {
            int j = i;
            while (j < srclen && is_id_cont((unsigned char)src[j])) j++;
            char *w = substr_dup(src, i, j);
            if (n == cap) { cap *= 2; toks = realloc(toks, sizeof(Tok) * (size_t)cap); }
            toks[n].kind = is_kw(w) ? "KW" : "ID";
            toks[n].val = w; toks[n].line = line; toks[n].col = tcol; n++;
            i = j;
            continue;
        }
        {
            const char *pm = lex_match_punct(src + i, srclen - i, LEX_DIALECT_CPP);
            if (pm != NULL) {
                int pl = (int)strlen(pm);
                if (n == cap) { cap *= 2; toks = realloc(toks, sizeof(Tok) * (size_t)cap); }
                toks[n].kind = "PUNCT"; toks[n].val = substr_dup(pm, 0, (int)strlen(pm));
                toks[n].line = line; toks[n].col = tcol; n++;
                i += pl;
                continue;
            }
        }
        if (c != 0 && strchr("+-*/%<>=!&|^~?:.,;()[]{}", c)) {   /* strchr(NUL)=终符陷阱 */
            if (n == cap) { cap *= 2; toks = realloc(toks, sizeof(Tok) * (size_t)cap); }
            toks[n].kind = "PUNCT";
            toks[n].val = malloc(2); toks[n].val[0] = (char)c; toks[n].val[1] = 0;
            toks[n].line = line; toks[n].col = tcol; n++;
            i++;
            continue;
        }
        lex_error(line, tcol, "非法字符");
    }
    if (n == cap) { cap++; toks = realloc(toks, sizeof(Tok) * (size_t)cap); }
    int ecol = i - line_start + 1;
    toks[n].kind = "EOF"; toks[n].val = substr_dup("", 0, 0); toks[n].line = line; toks[n].col = ecol; n++;
    *n_out = n;
    return toks;
}

void free_tokens(Tok *toks, int n) {
    for (int i = 0; i < n; i++) free(toks[i].val);
    free(toks);
}
