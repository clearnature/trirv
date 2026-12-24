/* cpp_lexer.c —— 词法层实现（0.1.3）。逐条镜像 cpp_lexer.py 语义：
 * - 显式长度遍历（NUL 字节=普通非法字符，非终止符——Python len(src) 同口径）
 * - PUNCTS 最长前缀（&& 先于 &，<<= 先于 <<）
 * - 块注释跨行计 line；未终止=lex_error
 * - 字符串保引号，\ 跳下一字符；未终止=lex_error
 * - bytes>=0x80 视作字母（unicode alpha 近似——已文档化边界） */
#include "cpp_lexer.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <ctype.h>

static const char *KEYWORDS[] = {
    "class", "struct", "public", "private", "protected", "virtual",
    "int", "char", "void", "bool", "const", "unsigned", "static",
    "return", "if", "else", "while", "for", "new", "delete", "this",
    "namespace", "template", "typename", "try", "catch", "throw", "extern",
    "explicit", "static_cast", "dynamic_cast", "reinterpret_cast",
    "const_cast", "true", "false", "nullptr", "enum", "operator", "friend",
    "switch", "case", "default", "break", "continue",
    NULL,
};

static const char *PUNCTS[] = {
    "...", "::", "->", "++", "--", "<<", ">>", "<=", ">=", "==", "!=",
    "&&", "||", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=",
    "<<=", ">>=", NULL,
};

static int diag_col_on(void) {
    const char *e = getenv("TRV_DIAG_COL");
    return e && e[0] == '1' && e[1] == 0;
}
static void lex_error(int line, int col, const char *what) {
    if (diag_col_on()) fprintf(stderr, "[LexError] L%d:%d: %s\n", line, col, what);
    else fprintf(stderr, "[LexError] L%d: %s\n", line, what);
    exit(2);
}

static int is_id_start(unsigned char c) {
    return isalpha(c) || c == '_' || c >= 0x80;
}

static int is_id_cont(unsigned char c) {
    return isalnum(c) || c == '_' || c >= 0x80;
}
/* 十六进制位判定不依赖 libc isxdigit：guest 运行库（cpp/c/port/ctype.h）没有它，
 * VM 自译链接会 unresolved（2026-12-05 全量门禁 L1/L2/L1′ 五套同根因实证）。 */
static int lex_isxdigit(int c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static int is_kw(const char *w) {
    for (int i = 0; KEYWORDS[i]; i++)
        if (!strcmp(w, KEYWORDS[i])) return 1;
    return 0;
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
             * 语义逐条对齐 cpp_lexer.py：单字符；转义 n t r \ ' " a b f v ? /
             * 八进制 ≤3 位 / x 十六进制；多字符、值 >242（char 值域 0..242）=lex_error。 */
            int j = i + 1, val = 0;
            char msg[96];
            if (j >= srclen) lex_error(line, tcol, "未闭合字符字面量");
            if (src[j] == '\\') {
                j++;
                if (j >= srclen) lex_error(line, tcol, "未闭合字符字面量");
                char esc = src[j];
                if      (esc == 'n') { val = 10; j++; }
                else if (esc == 't') { val = 9;  j++; }
                else if (esc == 'r') { val = 13; j++; }
                else if (esc == '\\') { val = 92; j++; }
                else if (esc == '\'') { val = 39; j++; }
                else if (esc == '"')  { val = 34; j++; }
                else if (esc == 'a') { val = 7;  j++; }
                else if (esc == 'b') { val = 8;  j++; }
                else if (esc == 'f') { val = 12; j++; }
                else if (esc == 'v') { val = 11; j++; }
                else if (esc == '?') { val = 63; j++; }
                else if (esc >= '0' && esc <= '7') {
                    int k = j;
                    while (k < srclen && src[k] >= '0' && src[k] <= '7' && k - j < 3)
                        k++;
                    for (int q = j; q < k; q++) val = val * 8 + (src[q] - '0');
                    j = k;
                } else if (esc == 'x') {
                    int k = j + 1;
                    while (k < srclen && lex_isxdigit((unsigned char)src[k])) k++;
                    if (k == j + 1) lex_error(line, tcol, "字符字面量 \\x 无十六进制位");
                    for (int q = j + 1; q < k; q++) {
                        int d = isdigit((unsigned char)src[q])
                                ? src[q] - '0'
                                : tolower((unsigned char)src[q]) - 'a' + 10;
                        val = val * 16 + d;
                    }
                    j = k;
                } else {
                    snprintf(msg, sizeof msg, "未知转义 \\%c", esc);
                    lex_error(line, tcol, msg);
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
            {
                char vb[16];
                snprintf(vb, sizeof vb, "%d", val);
                toks[n].kind = "CHAR"; toks[n].val = strdup(vb);
            }
            toks[n].line = line; toks[n].col = tcol; n++;
            i = j + 1;
            continue;
        }
        if (isdigit(c)) {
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
        int matched = 0;
        for (int pi = 0; PUNCTS[pi]; pi++) {
            size_t pl = strlen(PUNCTS[pi]);
            if (i + (int)pl <= srclen && !strncmp(src + i, PUNCTS[pi], pl)) {
                if (n == cap) { cap *= 2; toks = realloc(toks, sizeof(Tok) * (size_t)cap); }
                toks[n].kind = "PUNCT"; toks[n].val = strdup(PUNCTS[pi]);
                toks[n].line = line; toks[n].col = tcol; n++;
                i += (int)pl;
                matched = 1;
                break;
            }
        }
        if (matched) continue;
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
    toks[n].kind = "EOF"; toks[n].val = strdup(""); toks[n].line = line; toks[n].col = ecol; n++;
    *n_out = n;
    return toks;
}

void free_tokens(Tok *toks, int n) {
    for (int i = 0; i < n; i++) free(toks[i].val);
    free(toks);
}
