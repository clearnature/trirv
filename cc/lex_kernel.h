/* lex_kernel.h —— W5.2-4 / B4 C 与 C++ 共享词法内核（2026-12-24）。
 *
 * 只收两种前端都必须一致、又与具体 token 载体无关的规则：
 *   - 字符类（ASCII 字母/数字/下划线；C++ 方言另认 bytes>=0x80 作标识符字符）；
 *   - 关键字集合（按方言分别判定，单一表）；
 *   - 多字符运算符表与最长前缀匹配（按各自方言保持既有顺序，冻结 C++ 快照）；
 *   - 转义序列解码（简单转义 / 八进制至多 3 位 / \x 全部十六进制位；
 *     返回模 256 值、饱和原值、状态与消耗字符数，由适配层决定拒绝或取字符本身）。
 *
 * 边界：令牌载体、列号、诊断文案、空白/注释/数字扫描形态留在各自前端适配层；
 * C++ raw-lex 与 144 例冻结快照、C 45-tryte Token 段不因本头文件改变规则。
 * 样式/自举约束：无位运算、无移位、无浮点、无新增 char 缓冲。 */
#ifndef CC_LEX_KERNEL_H
#define CC_LEX_KERNEL_H

#include <string.h>

enum { LEX_DIALECT_C = 0,
    LEX_DIALECT_CPP = 1 };

enum {
    LEX_ESCAPE_OK = 0,
    LEX_ESCAPE_UNKNOWN = 1,
    LEX_ESCAPE_NO_HEX = 2
};

enum {
    LEX_HEX_VALUE_NONE = -1,
    LEX_HEX_LETTER_BASE = 10,
    LEX_HEX_BASE = 16,
    LEX_OCTAL_BASE = 8,
    LEX_OCTAL_MAX_DIGITS = 3,
    LEX_ESCAPE_MOD = 256,
    LEX_ESCAPE_SAT = 256,
    LEX_HIGH_BYTE_MIN = 128,
    LEX_PUNCT_UNBOUNDED = -1
};

typedef struct {
    const char *word;
    int in_c;
    int in_cpp;
} LexKeyword;

typedef struct {
    int val_mod; /* 总字节值 mod 256（C 词法层口径） */
    int val_raw; /* 原值（>256 饱和到 256；C++ 字符字面量按 >242 拒绝） */
    int consumed; /* 从反斜杠后首字符起消耗的字符数（含 'x' 与其十六进制位） */
    int kind; /* LEX_ESCAPE_OK / LEX_ESCAPE_UNKNOWN / LEX_ESCAPE_NO_HEX */
    int escaped; /* 反斜杠后的原始字符 */
} LexEscape;

static const LexKeyword LEX_KEYWORDS[] = {
    {"_Alignas", 1, 0},
    {"_Alignof", 1, 0},
    {"_Atomic", 1, 0},
    {"_BitInt", 1, 0},
    {"_Bool", 1, 0},
    {"_Complex", 1, 0},
    {"_Generic", 1, 0},
    {"_Noreturn", 1, 0},
    {"_Static_assert", 1, 0},
    {"_Thread_local", 1, 0},
    {"__attribute__", 1, 0},
    {"__imag__", 1, 0},     /* M6 第三刀：_Complex 分量（P5 ABI；strcmp 序插表） */
    {"__noreturn__", 1, 0},
    {"__real__", 1, 0},
    {"__restrict", 1, 0},
    {"__restrict__", 1, 0},
    {"__tbool", 1, 0},
    {"__tint", 1, 0},
    {"__tint2", 1, 0},
    {"__typeof", 1, 0},
    {"__typeof__", 1, 0},
    {"auto", 1, 0},
    {"bool", 1, 1},
    {"break", 1, 1},
    {"case", 1, 1},
    {"catch", 0, 1},
    {"char", 1, 1},
    {"class", 0, 1},
    {"const", 1, 1},
    {"const_cast", 0, 1},
    {"constexpr", 1, 0},
    {"continue", 1, 1},
    {"default", 1, 1},
    {"delete", 0, 1},
    {"do", 1, 0},
    {"double", 1, 0},
    {"dynamic_cast", 0, 1},
    {"else", 1, 1},
    {"enum", 1, 1},
    {"explicit", 0, 1},
    {"extern", 1, 1},
    {"false", 0, 1},
    {"float", 1, 0},
    {"for", 1, 1},
    {"friend", 0, 1},
    {"goto", 1, 0},
    {"if", 1, 1},
    {"inline", 1, 0},
    {"int", 1, 1},
    {"long", 1, 0},
    {"namespace", 0, 1},
    {"new", 0, 1},
    {"nullptr", 0, 1},
    {"operator", 0, 1},
    {"private", 0, 1},
    {"protected", 0, 1},
    {"public", 0, 1},
    {"register", 1, 0},
    {"reinterpret_cast", 0, 1},
    {"restrict", 1, 0},
    {"return", 1, 1},
    {"short", 1, 0},
    {"signed", 1, 0},
    {"sizeof", 1, 0},
    {"static", 1, 1},
    {"static_cast", 0, 1},
    {"struct", 1, 1},
    {"switch", 1, 1},
    {"template", 0, 1},
    {"this", 0, 1},
    {"throw", 0, 1},
    {"true", 0, 1},
    {"try", 0, 1},
    {"typedef", 1, 0},
    {"typename", 0, 1},
    {"typeof", 1, 0},
    {"typeof_unqual", 1, 0},
    {"union", 1, 0},
    {"unsigned", 1, 1},
    {"va_list", 1, 0},
    {"virtual", 0, 1},
    {"void", 1, 1},
    {"volatile", 1, 0},
    {"while", 1, 1},
    {NULL, 0, 0}};

/* C 方言顺序：原 cc/cc.c lex_more 多字符运算符表（最长前缀优先）。 */
static const char *const LEX_PUNCT_C[] = {
    "...", "<<=", ">>=", "==", "!=", "<=", ">=", "&&", "||", "<<", ">>",
    "++", "--", "->", "*=", "/=", "%=", "+=", "-=", "&=", "^=", "|=", NULL};

/* C++ 方言：最长前缀优先（<<= / >>= 先于 << / >>；W5.3/S1.2 修正冻结快照 quirk）。 */
static const char *const LEX_PUNCT_CPP[] = {
    "...", "::", "->", "++", "--", "<<=", ">>=", "<<", ">>", "<=", ">=", "==", "!=",
    "&&", "||", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=",
    NULL};

static int lex_digit_val(unsigned char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + LEX_HEX_LETTER_BASE;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + LEX_HEX_LETTER_BASE;
    }
    return LEX_HEX_VALUE_NONE;
}

static int lex_hex_val(unsigned char c) {
    return lex_digit_val(c);
}

static int lex_is_digit(unsigned char c) {
    return c >= '0' && c <= '9';
}

static int lex_id_start(unsigned char c, int dialect) {
    if (c >= 'A' && c <= 'Z') {
        return 1;
    }
    if (c >= 'a' && c <= 'z') {
        return 1;
    }
    if (c == '_') {
        return 1;
    }
    return dialect == LEX_DIALECT_CPP && c >= LEX_HIGH_BYTE_MIN;
}

static int lex_id_cont(unsigned char c, int dialect) {
    if (lex_id_start(c, dialect) != 0) {
        return 1;
    }
    return c >= '0' && c <= '9';
}

static int lex_keyword_hit(int idx, int dialect) {
    if (dialect == LEX_DIALECT_C) {
        return LEX_KEYWORDS[idx].in_c;
    }
    return LEX_KEYWORDS[idx].in_cpp;
}

static int lex_is_keyword(const char *s, int dialect) {
    int i;
    int end;
    /* A2 快赢：82 词按 strcmp 排序，首字符分 19 桶（桶内连续），
     * 只对首字符命中的桶做 strcmp；语义与全表线性查相同。 */
    switch (s[0]) {
    case '_': i = 0; end = 21; break;
    case 'a': i = 21; end = 22; break;
    case 'b': i = 22; end = 24; break;
    case 'c': i = 24; end = 32; break;
    case 'd': i = 32; end = 37; break;
    case 'e': i = 37; end = 41; break;
    case 'f': i = 41; end = 45; break;
    case 'g': i = 45; end = 46; break;
    case 'i': i = 46; end = 49; break;
    case 'l': i = 49; end = 50; break;
    case 'n': i = 50; end = 53; break;
    case 'o': i = 53; end = 54; break;
    case 'p': i = 54; end = 57; break;
    case 'r': i = 57; end = 61; break;
    case 's': i = 61; end = 68; break;
    case 't': i = 68; end = 77; break;
    case 'u': i = 77; end = 79; break;
    case 'v': i = 79; end = 83; break;
    case 'w': i = 83; end = 84; break;
    default: return 0;
    }
    for (; i < end; i++) {
        if (strcmp(s, LEX_KEYWORDS[i].word) == 0) {
            return lex_keyword_hit(i, dialect);
        }
    }
    return 0;
}

static const char *lex_match_punct(const char *p, int avail, int dialect) {
    const char *const *tab = LEX_PUNCT_C;
    int i;
    if (dialect == LEX_DIALECT_CPP) {
        tab = LEX_PUNCT_CPP;
    }
    for (i = 0; tab[i] != NULL; i++) {
        int len = (int)strlen(tab[i]);
        if (avail < 0) {
            if (strncmp(p, tab[i], (size_t)len) == 0) {
                return tab[i];
            }
        } else if (len <= avail && strncmp(p, tab[i], (size_t)len) == 0) {
            return tab[i];
        }
    }
    return NULL;
}

static LexEscape lex_parse_escape(const char *p) {
    LexEscape r;
    int c = (unsigned char)p[0];
    int v = 0;
    int d;
    int n;
    r.val_mod = 0;
    r.val_raw = 0;
    r.consumed = 1;
    r.kind = LEX_ESCAPE_OK;
    r.escaped = c;
    switch (c) {
    case 'a':
        r.val_mod = '\a';
        r.val_raw = '\a';
        return r;
    case 'b':
        r.val_mod = '\b';
        r.val_raw = '\b';
        return r;
    case 'f':
        r.val_mod = '\f';
        r.val_raw = '\f';
        return r;
    case 'n':
        r.val_mod = '\n';
        r.val_raw = '\n';
        return r;
    case 'r':
        r.val_mod = '\r';
        r.val_raw = '\r';
        return r;
    case 't':
        r.val_mod = '\t';
        r.val_raw = '\t';
        return r;
    case 'v':
        r.val_mod = '\v';
        r.val_raw = '\v';
        return r;
    case '?':
        r.val_mod = '?';
        r.val_raw = '?';
        return r;
    case '"':
        r.val_mod = '"';
        r.val_raw = '"';
        return r;
    case '\'':
        r.val_mod = '\'';
        r.val_raw = '\'';
        return r;
    case '\\':
        r.val_mod = '\\';
        r.val_raw = '\\';
        return r;
    case 'x': {
        const char *q = p + 1;
        int sat = 0;
        n = 0;
        for (;;) {
            d = lex_hex_val((unsigned char)*q);
            if (d == LEX_HEX_VALUE_NONE) {
                break;
            }
            v = (v * LEX_HEX_BASE + d) % LEX_ESCAPE_MOD;
            if (sat < LEX_ESCAPE_SAT) {
                sat = sat * LEX_HEX_BASE + d;
                if (sat > LEX_ESCAPE_SAT) {
                    sat = LEX_ESCAPE_SAT;
                }
            }
            q++;
            n++;
        }
        if (n == 0) {
            r.kind = LEX_ESCAPE_NO_HEX;
            r.val_mod = 'x';
            r.val_raw = 'x';
            return r;
        }
        r.val_mod = v;
        r.val_raw = sat;
        r.consumed = 1 + n;
        return r;
    }
    default:
        if (c >= '0' && c <= '7') {
            const char *q = p;
            n = 0;
            while (n < LEX_OCTAL_MAX_DIGITS && *q >= '0' && *q <= '7') {
                v = v * LEX_OCTAL_BASE + (*q - '0');
                q++;
                n++;
            }
            r.val_mod = v % LEX_ESCAPE_MOD;
            r.val_raw = v;
            r.consumed = n;
            return r;
        }
        r.kind = LEX_ESCAPE_UNKNOWN;
        r.val_mod = c;
        r.val_raw = c;
        return r;
    }
}

#endif /* CC_LEX_KERNEL_H */
