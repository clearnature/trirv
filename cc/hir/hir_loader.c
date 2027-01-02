// clang-format off
/* hir_loader.c — SPLIT-CC SPLIT-3：--hir 模块装载与校验段（原 cc/cc.c 逐字迁出）。 */
#ifndef TRV_HIR_LOADER_UNITY
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <ctype.h>
#include <stdarg.h>
#include "hir_loader.h"
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-variable"
#include "../cg/be_shared.h"
#include "../cg/be_cg_types.h"
#include "ctx.h"
#include "../type.c"
#include "../hir.c"
extern int HIR_INPUT_MODE, HIR_STR_BASE, HIR_TOTAL_NODES;
extern HirlRec *HIR_RECS;
extern int HIR_NREC, HIR_CAPREC;
extern HirlStr *HIR_STRS;
extern int HIR_NSTR, HIR_CAPSTR;
extern HirlStructEnt *HIR_STRUCTS;
extern int HIR_NSTRUCT, HIR_CAPSTRUCT;
extern SymState SYM;
extern CompileCtx CX;
extern CgState CG;
extern char *symfn_name(int i);
extern int symfn_add_hir(HirlRec *hr, int hr_ix);
extern void *grow(void *p, int *cap, int need, int sz);
extern Global *global_find(const char *name);
extern Global *global_add(const char *name, char *ty, int size, void *init, Type *adt);
#endif
static int hirl_flag_strip(int *argc, char **argv, const char *flag){
    int i, k, found = 0;
    for(i = 1; i < *argc; i++){
        if(!strcmp(argv[i], flag)){
            found = 1;
            for(k = i; k < *argc - 1; k++) argv[k] = argv[k + 1];
            (*argc)--;
            i--;
        }
    }
    return found;
}

/* 行切词：按空格/制表符切成 token（返回个数，最多 maxt）。 */
static int hirl_split(char *line, char *tok[], int maxt){
    int n = 0;
    char *p = line;
    while(*p && n < maxt){
        while(*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
        if(!*p) break;
        tok[n++] = p;
        while(*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') p++;
        if(*p) *p++ = 0;
    }
    return n;
}

/* 十进制有符号整数解析（自举链接单元没有 strtoll/strtol；T0b 数值小）。 */
static int hirl_num(const char *s, long long *out){
    int neg = 0, any = 0;
    long long v = 0;
    if(!s || !*s) return 0;
    if(*s == '-'){ neg = 1; s++; }
    for(; *s; s++){
        int d;
        if(*s < '0' || *s > '9') return 0;
        d = *s - '0';
        /* D-19c（D-19b 选 A）：原 (2^63-1-d)/10 的阈值仅 d<=7 时为
         * 922337203685477580、d>=8 时为 922337203685477579；两常量 < 2^62。 */
        if(v > 922337203685477580LL ||
           (v == 922337203685477580LL && d > 7)) return 0;
        v = v * 10 + d;
        any = 1;
    }
    if(!any) return 0;
    *out = neg ? -v : v;
    return 1;
}

static int hirl_hexval(int c){
    if(c >= '0' && c <= '9') return c - '0';
    if(c >= 'a' && c <= 'f') return c - 'a' + 10;
    if(c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int hirl_hex_ok(const char *h, int len){
    int k;
    for(k = 0; k < len * 2; k++)
        if(hirl_hexval((unsigned char)h[k]) < 0) return 0;
    return h[k] == 0;
}

static void hirl_verify_sink(void *sink, const char *msg){
    (void)sink;
    fprintf(stderr, "trirv_cc: --hir 校验：%s\n", msg);
}

/* ---- 类型 token 解析（递归）---- */
static Type *hirl_struct_type(const char *tag, int is_union){
    int i;
    Type *t;
    for(i = 0; i < HIR_NSTRUCT; i++)
        if(!strcmp(HIR_STRUCTS[i].tag, tag)) return HIR_STRUCTS[i].ty;
    t = type_struct_incomplete(CX.types, tag, is_union);
    if(!t) return NULL;
    GROW(HIR_STRUCTS, HIR_CAPSTRUCT, HIR_NSTRUCT, HirlStructEnt);
    HIR_STRUCTS[HIR_NSTRUCT].tag = strdup(tag);
    HIR_STRUCTS[HIR_NSTRUCT].ty = t;
    HIR_STRUCTS[HIR_NSTRUCT].is_union = is_union;
    HIR_STRUCTS[HIR_NSTRUCT].complete = 0;
    HIR_NSTRUCT++;
    return t;
}

static int hirl_ty_name(const char *s, int *pos, char *buf, int cap){
    int k = 0;
    while(s[*pos]){
        int c = s[*pos];
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
              || (c >= '0' && c <= '9') || c == '_';
        if(!ok) break;
        if(k >= cap - 1) return 0;
        buf[k++] = (char)c;
        (*pos)++;
    }
    if(k == 0) return 0;
    buf[k] = 0;
    return 1;
}

static int hirl_ty_parse(const char *s, int *pos, Type **out){
    char name[128];
    if(!hirl_ty_name(s, pos, name, (int)sizeof name)) return 0;
    if(!strcmp(name, "void")){ *out = type_basic(CX.types, TY_VOID); return *out != NULL; }
    if(!strcmp(name, "int")){ *out = type_basic(CX.types, TY_INT); return *out != NULL; }
    if(!strcmp(name, "char")){ *out = type_basic(CX.types, TY_CHAR); return *out != NULL; }
    if(!strcmp(name, "schar")){ *out = type_basic(CX.types, TY_SCHAR); return *out != NULL; }
    if(!strcmp(name, "uchar")){ *out = type_basic(CX.types, TY_UCHAR); return *out != NULL; }
    if(!strcmp(name, "bool")){ *out = type_basic(CX.types, TY_BOOL); return *out != NULL; }
    if(!strcmp(name, "ptr")){
        if(s[*pos] == '('){
            Type *inner = NULL;
            (*pos)++;
            if(!hirl_ty_parse(s, pos, &inner)) return 0;
            if(s[*pos] != ')') return 0;
            (*pos)++;
            *out = type_ptr(CX.types, inner, 0);
            return *out != NULL;
        }
        *out = type_ptr(CX.types, type_basic(CX.types, TY_INT), 0);
        return *out != NULL;
    }
    if(!strcmp(name, "const")){
        Type *inner = NULL;
        if(s[*pos] != '(') return 0;
        (*pos)++;
        if(!hirl_ty_parse(s, pos, &inner)) return 0;
        if(s[*pos] != ')') return 0;
        (*pos)++;
        *out = type_qualified(CX.types, inner, TQ_CONST);
        return *out != NULL;
    }
    if(!strcmp(name, "struct") || !strcmp(name, "union")){
        char tag[128];
        int k = 0;
        int isu = (name[0] == 'u');
        if(s[*pos] != '(') return 0;
        (*pos)++;
        while(s[*pos] && s[*pos] != ')' && k < (int)sizeof tag - 1)
            tag[k++] = s[(*pos)++];
        tag[k] = 0;
        if(s[*pos] != ')' || k == 0) return 0;
        (*pos)++;
        *out = hirl_struct_type(tag, isu);
        return *out != NULL;
    }
    if(!strcmp(name, "array")){
        long long len = 0;
        int any = 0;
        Type *inner = NULL;
        if(s[*pos] != '(') return 0;
        (*pos)++;
        while(s[*pos] >= '0' && s[*pos] <= '9'){
            len = len * 10 + (s[*pos] - '0');
            any = 1;
            (*pos)++;
        }
        if(!any || s[*pos] != ',') return 0;
        (*pos)++;
        if(!hirl_ty_parse(s, pos, &inner)) return 0;
        if(s[*pos] != ')') return 0;
        (*pos)++;
        *out = type_array(CX.types, inner, len, 0);
        return *out != NULL;
    }
    return 0;
}

static int hirl_tytok(const char *s, Type **out){
    int pos = 0;
    Type *t = NULL;
    if(!strcmp(s, "-")){ *out = NULL; return 1; }
    if(!hirl_ty_parse(s, &pos, &t)) return 0;
    if(s[pos] != 0) return 0;
    *out = t;
    return 1;
}

/* ---- 模块级行：STRUCT / STR / GLOB ---- */
/* 完整的对象类型（可作字段/槽/返回值）：非 void、非函数。结构体/联合看 complete 标志——空结构体
 * （`struct X {}`）尺寸是 0 但完整，C 路径照样给它开槽（2026-12-18 X1-T0b-2 全语料扫描：test55 的
 * 模板特化类是空类，按「尺寸非 0」判会误拒）；其余种类未完成的尺寸为 0。 */
static int hirl_obj_ty_ok(Type *t){
    TypeKind k;
    TypeStruct *sd;
    if(!t) return 0;
    k = type_kind(t);
    if(k == TY_VOID || k == TY_FUNC || k == TY_ERROR) return 0;
    if(k == TY_STRUCT || k == TY_UNION){ sd = type_struct_info(t); return sd && sd->complete; }
    return type_size(t) != 0;
}

static int hirl_struct_line(char *tok[], int n){
    long long nu = 0, nf = 0;
    int i, j, is_union;
    Type *st = NULL;
    TypeStruct *sd;
    TypeField *fs;
    if(n < 4 || !hirl_num(tok[2], &nu) || !hirl_num(tok[3], &nf)) return 0;
    if(nf < 0 || nf > 256 || n != 4 + (int)nf) return 0;
    is_union = nu != 0;
    st = hirl_struct_type(tok[1], is_union);
    if(!st) return 0;
    for(i = 0; i < HIR_NSTRUCT; i++)
        if(HIR_STRUCTS[i].ty == st){
            if(HIR_STRUCTS[i].complete) return 0;
            break;
        }
    fs = calloc((size_t)(nf ? nf : 1), sizeof(TypeField));
    if(!fs) return 0;
    for(i = 0; i < (int)nf; i++){
        char *p = tok[4 + i];
        char *c1 = strchr(p, ':');
        char *c2 = c1 ? strchr(c1 + 1, ':') : NULL;
        long long off = 0;
        Type *ft = NULL;
        if(!c1 || !c2){ free(fs); return 0; }
        *c1 = 0; *c2 = 0;
        if(!hirl_tytok(c1 + 1, &ft) || !hirl_obj_ty_ok(ft)){ free(fs); return 0; }
        if(!hirl_num(c2 + 1, &off) || off < 0){ free(fs); return 0; }
        for(j = 0; j < i; j++)
            if(!strcmp(fs[j].name, p)){ free(fs); return 0; }
        fs[i].name = strdup(p);
        fs[i].type = ft;
        fs[i].offset = (unsigned)off;
        fs[i].bit_pos = 0;
        fs[i].bit_size = 0;
    }
    if(!type_struct_complete(CX.types, st, fs, (int)nf)){ free(fs); return 0; }
    /* 补全会按自然对齐重排偏移：文本给的偏移必须与之一致，否则文本与内存布局说的是两回事 */
    sd = type_struct_info(st);
    for(i = 0; i < (int)nf; i++)
        if(!sd || sd->fields[i].offset != fs[i].offset){ free(fs); return 0; }
    for(i = 0; i < HIR_NSTRUCT; i++)
        if(HIR_STRUCTS[i].ty == st) HIR_STRUCTS[i].complete = 1;
    free(fs);
    return 1;
}

static int hirl_str_line(char *tok[], int n){
    long long len = 0;
    if(n != 3 || !hirl_num(tok[1], &len) || len < 0 || len > 1000000) return 0;
    if(!hirl_hex_ok(tok[2], (int)len)) return 0;
    GROW(HIR_STRS, HIR_CAPSTR, HIR_NSTR, HirlStr);
    HIR_STRS[HIR_NSTR].len = (int)len;
    HIR_STRS[HIR_NSTR].hex = strdup(tok[2]);
    HIR_NSTR++;
    return 1;
}

static int hirl_glob_line(char *tok[], int n){
    long long sz = 0, al = 0;
    Type *adt = NULL;
    Global *g;
    if(n != 6 || !hirl_num(tok[3], &sz) || !hirl_num(tok[4], &al)) return 0;
    if(sz < 0 || al < 0) return 0;
    if(!hirl_tytok(tok[2], &adt) || !adt) return 0;
    if(global_find(tok[1])) return 0;
    if(sz == 0){ if(strcmp(tok[5], "-")) return 0; }
    else if(!hirl_hex_ok(tok[5], (int)sz)) return 0;
    g = global_add(tok[1], NULL, (int)sz, NULL, adt);   /* 只带语义类型；类型串留空 */
    if(!g) return 0;
    g->ext_size = (int)sz;
    if(al > 0) g->align = (int)al;
    GROW(CG.TVO_GNAME, CG.CAPTGN, CG.NTG, sizeof(char*));
    GROW(CG.TVO_GHEX, CG.CAPTGH, CG.NTG, sizeof(char*));
    CG.TVO_GNAME[CG.NTG] = strdup(tok[1]);
    CG.TVO_GHEX[CG.NTG] = strdup(tok[5]);
    CG.NTG++;
    return 1;
}

/* ---- 函数体记录：FUNC / PARAM / SLOT / NODE / ROOT / ENDFUNC ---- */
static int hirl_func_line(HirlRec *rec, char *tok[], int n){
    long long np = 0, va = 0, st = 0;
    Type *rt = NULL;
    if(n != 6 || !hirl_num(tok[3], &np) || !hirl_num(tok[4], &va) || !hirl_num(tok[5], &st)) return 0;
    if(np < 0 || np > 32 || va != 0) return 0;
    if(!hirl_tytok(tok[2], &rt) || !rt) return 0;
    if(type_kind(rt) != TY_VOID && (type_kind(rt) == TY_ARRAY || !hirl_obj_ty_ok(rt))) return 0;
    memset(rec, 0, sizeof *rec);
    rec->name = strdup(tok[1]);
    rec->ret_adt = rt;
    rec->nparams = (int)np;
    rec->variadic = (int)va;
    rec->is_static = st != 0;
    rec->hfn.name = rec->name;
    rec->hfn.fty = NULL;
    rec->hfn.is_static = rec->is_static;
    rec->hc = hir_ctx_new(CX.types);
    if(!rec->hc) return 0;
    rec->pnames = calloc((size_t)(np ? np : 1), sizeof(char*));
    rec->ptys = calloc((size_t)(np ? np : 1), sizeof(Type*));
    rec->ptypes = calloc((size_t)(np ? np : 1), sizeof(char*));
    if(!rec->pnames || !rec->ptys || !rec->ptypes) return 0;
    return 1;
}

static int hirl_param_line(HirlRec *rec, char *tok[], int n){
    long long idx = 0;
    int i;
    if(!rec || n != 3 || !hirl_num(tok[1], &idx)) return 0;
    if(idx < 0 || idx >= rec->nparams) return 0;
    if(rec->pnames[idx]) return 0;
    for(i = 0; i < rec->nparams; i++)
        if(rec->pnames[i] && !strcmp(rec->pnames[i], tok[2])) return 0;
    rec->pnames[idx] = strdup(tok[2]);
    return 1;
}

static int hirl_slot_line(HirlRec *rec, char *tok[], int n){
    long long idx = 0, al = 0;
    Type *st = NULL;
    int kind;
    if(!rec || n != 6 || !hirl_num(tok[1], &idx) || !hirl_num(tok[4], &al)) return 0;
    if(idx != rec->hfn.nslots) return 0;
    if(!strcmp(tok[2], "param")) kind = H_SLOT_PARAM;
    else if(!strcmp(tok[2], "local")) kind = H_SLOT_LOCAL;
    else return 0;
    if(!hirl_tytok(tok[3], &st) || !hirl_obj_ty_ok(st)) return 0;
    if(al <= 0 || al % (long long)type_align(st) != 0) return 0;
    if(kind == H_SLOT_PARAM){
        if(idx >= rec->nparams) return 0;
        rec->ptys[idx] = st;
        if(!rec->pnames[idx]) rec->pnames[idx] = strdup(tok[5]);
    } else {
        if(idx < rec->nparams) return 0;
    }
    if(hir_slot_new(&rec->hfn, st, kind, (int)al) < 0) return 0;
    rec->slot_names = realloc(rec->slot_names, sizeof(char*) * (size_t)(idx + 1));
    if(!rec->slot_names) return 0;
    rec->slot_names[idx] = strdup(tok[5]);
    return 1;
}

static int hirl_opcode(const char *s){
    if(!strcmp(s, "CONST")) return H_CONST;
    if(!strcmp(s, "SYM")) return H_SYM;
    if(!strcmp(s, "FRAME")) return H_FRAME;
    if(!strcmp(s, "LOCAL")) return H_LOCAL;
    if(!strcmp(s, "LOAD")) return H_LOAD;
    if(!strcmp(s, "INDEX")) return H_INDEX;
    if(!strcmp(s, "MEMBER")) return H_MEMBER;
    if(!strcmp(s, "BIN")) return H_BIN;
    if(!strcmp(s, "CADD") || !strcmp(s, "CSUB")) return H_BIN;   /* test66 小批：值位置复合赋值 */
    if(!strcmp(s, "UN")) return H_UN;
    if(!strcmp(s, "ICMP")) return H_ICMP;
    if(!strcmp(s, "CONV")) return H_CONV;
    if(!strcmp(s, "CALL")) return H_CALL;
    if(!strcmp(s, "SEQ")) return H_S_SEQ;
    if(!strcmp(s, "IF")) return H_S_IF;
    if(!strcmp(s, "LOOP")) return H_S_LOOP;
    if(!strcmp(s, "SWITCH")) return H_S_SWITCH;
    if(!strcmp(s, "CASE")) return H_S_CASE;
    if(!strcmp(s, "DEFAULT")) return H_S_DEFAULT;
    if(!strcmp(s, "BREAK")) return H_S_BREAK;
    if(!strcmp(s, "CONT")) return H_S_CONTINUE;
    if(!strcmp(s, "RETURN")) return H_S_RETURN;
    if(!strcmp(s, "STORE")) return H_S_STORE;
    if(!strcmp(s, "COPY")) return H_S_COPY;
    if(!strcmp(s, "INCDEC")) return H_INCDEC;
    if(!strcmp(s, "EVAL")) return H_S_EVAL;
    return -1;
}

static int hirl_cmp_sub(const char *s, int *ok){
    *ok = 1;
    if(!strcmp(s, "EQ")) return H_CMP_EQ;
    if(!strcmp(s, "NE")) return H_CMP_NE;
    if(!strcmp(s, "LT")) return H_CMP_LT;
    if(!strcmp(s, "LE")) return H_CMP_LE;
    if(!strcmp(s, "GT")) return H_CMP_GT;
    if(!strcmp(s, "GE")) return H_CMP_GE;
    *ok = 0;
    return 0;
}

static int hirl_un_sub(const char *s, int *ok){
    *ok = 1;
    if(!strcmp(s, "NEG")) return H_OP_NEG;
    if(!strcmp(s, "NOT")) return H_OP_NOT;
    if(!strcmp(s, "LNOT")) return H_OP_LNOT;
    *ok = 0;
    return 0;
}

static int hirl_conv_sub(const char *s, int *ok){
    *ok = 1;
    if(!strcmp(s, "NONE")) return H_CONV_NONE;
    if(!strcmp(s, "EXT")) return H_CONV_EXT;
    if(!strcmp(s, "TRUNC")) return H_CONV_TRUNC;
    if(!strcmp(s, "I2F")) return H_CONV_I2F;
    if(!strcmp(s, "F2I")) return H_CONV_F2I;
    if(!strcmp(s, "TRUTH")) return H_CONV_TRUTH;
    if(!strcmp(s, "PTRINT")) return H_CONV_PTRINT;
    *ok = 0;
    return 0;
}

static int hirl_node_sub(int op, const char *s, int *out){
    int ok = 0;
    long long v = 0;
    if(!strcmp(s, "-")){ *out = 0; return 1; }
    if(op == H_BIN){
        if(!strcmp(s, "-1")){ *out = -1; return 1; }
        if(!strcmp(s, "-2")){ *out = -2; return 1; }
        if(!strcmp(s, "CADD") || !strcmp(s, "-3")){ *out = -3; return 1; }   /* test66 小批：值位置复合赋值 */
        if(!strcmp(s, "CSUB") || !strcmp(s, "-4")){ *out = -4; return 1; }
        /* W2.2-S9：位运算表达式私有码（-5 与 / -6 或）与复合赋值 / 值位置普通赋值子码 */
        if(!strcmp(s, "TAND") || !strcmp(s, "-5")){ *out = -5; return 1; }
        if(!strcmp(s, "TOR") || !strcmp(s, "-6")){ *out = -6; return 1; }
        if(!strcmp(s, "ASSIGN") || !strcmp(s, "-7")){ *out = -7; return 1; }
        if(!strcmp(s, "XOR")){ *out = H_OP_XOR; return 1; }
        if(!strcmp(s, "SHL")){ *out = H_OP_SHL; return 1; }
        if(!strcmp(s, "SHR")){ *out = H_OP_SHR; return 1; }
        if(hirl_num(s, &v) && ((v <= -105 && v >= -112))){ *out = (int)v; return 1; }
        if(!strcmp(s, "ADD")){ *out = H_OP_ADD; return 1; }
        if(!strcmp(s, "SUB")){ *out = H_OP_SUB; return 1; }
        if(!strcmp(s, "MUL")){ *out = H_OP_MUL; return 1; }
        if(!strcmp(s, "DIV")){ *out = H_OP_DIV; return 1; }
        if(!strcmp(s, "REM")){ *out = H_OP_MOD; return 1; }
        if(!strcmp(s, "AND")){ *out = H_OP_AND; return 1; }
        if(!strcmp(s, "OR")){ *out = H_OP_OR; return 1; }
        return 0;
    }
    if(op == H_ICMP){ int r = hirl_cmp_sub(s, &ok); if(ok){ *out = r; return 1; } return 0; }
    if(op == H_UN){ int r = hirl_un_sub(s, &ok); if(ok){ *out = r; return 1; } return 0; }
    if(op == H_CONV){ int r = hirl_conv_sub(s, &ok); if(ok){ *out = r; return 1; } return 0; }
    if(op == H_S_LOOP){
        if(!strcmp(s, "WHILE")){ *out = H_LOOP_WHILE; return 1; }
        if(!strcmp(s, "DO")){ *out = H_LOOP_DO_WHILE; return 1; }
        return 0;
    }
    if(hirl_num(s, &v)){ *out = (int)v; return 1; }
    return 0;
}

/* 装载侧的形态检查：语句节点的子节点有无、私有编码的取值域。hir_verify 只管类型（T0a 最小集），
 * 结构在这里把关——越域的 sub、多余的子节点以前被静默接受（EVAL sub=3、DEFAULT 带常量都能编出产物；
 * 2026-12-18 X1-T0b-2 的畸形负例抓到）。取值域见 cc/hir.h「X1 HIR 1 模块文本契约」。 */
/* W2.2-S9：H_BIN 复合赋值私有子码（-3 += / -4 -= / -105..-112 其余算符）。 */
static int hirl_cbin_sub(int sub){
    return sub==-3||sub==-4||(sub<=-105&&sub>=-112);
}
static int hirl_shape_ok(const HirNode *n){
    int op = n->op, sub = n->sub;
    if(op < H_STMT_BASE){
        /* RFC-M4-03：H_INCDEC 的结构在装载面把关（sub=1 前置/2 后置、u.slot=±1） */
        if(op == H_INCDEC)
            return n->a != NULL && n->b == NULL && n->c == NULL
                && (sub == 1 || sub == 2) && (n->u.slot == 1 || n->u.slot == -1);
        /* test66 小批 + W2.2-S9：复合赋值（a/b 必有、u.slot=__cmpd 槽 ≥0）；值位置普通赋值
         * （sub=-7：a=左值地址节点、b=右值、ty=左值类型） */
        if(op == H_BIN && hirl_cbin_sub(sub))
            return n->a != NULL && n->b != NULL && n->c == NULL && n->u.slot >= 0
                && n->ty != NULL;
        if(op == H_BIN && sub == -2)
            return n->a != NULL && n->b == NULL && n->c == NULL;  /* rwcopy：a=源指针，b/c 空 */
        if(op == H_BIN && sub == -7)
            return n->a != NULL && n->b != NULL && n->c == NULL && n->ty != NULL;
        return 1;                                    /* 其余值节点由构造器保证 */
    }
    switch(op){
    case H_S_SEQ: return 1;                          /* 空链 = SEQ(NULL, NULL) */
    case H_S_IF: return n->a != NULL && n->b != NULL;
    case H_S_LOOP:                                   /* 条件恒非空（没有条件时写常量 1）；sub 只有两种循环形态 */
        return n->a != NULL && n->b != NULL && (sub == H_LOOP_WHILE || sub == H_LOOP_DO_WHILE);
    case H_S_SWITCH: return n->a != NULL && n->b != NULL;
    case H_S_CASE: return n->a != NULL && n->a->op == H_CONST && n->b != NULL && n->c == NULL;
    case H_S_DEFAULT: return n->a == NULL && n->b != NULL && n->c == NULL;
    case H_S_BREAK:
    case H_S_CONTINUE: return n->a == NULL && n->b == NULL && n->c == NULL;
    case H_S_RETURN: return n->b == NULL && n->c == NULL;
    case H_S_STORE: return n->a != NULL && n->b != NULL && (sub == 0 || sub == 1);
    case H_S_COPY: return n->a != NULL && n->b != NULL && sub == 0;   /* 整块拷贝：sub 恒 0（聚合体 ABI 批 C 改形） */
    case H_S_EVAL:                                    /* 弃值：sub=0、无步长；++/--：sub=1 前置 / 2 后置，u.slot=±1 */
        if(n->a == NULL) return 0;
        if(sub == 0) return n->u.slot == -1;
        return (sub == 1 || sub == 2) && (n->u.slot == 1 || n->u.slot == -1);
    default: return 1;
    }
}

/* 带符号 64 位十进制 → HirWord（符号单列、lo 为绝对值）。-(v+1)+1 的写法避开 LLONG_MIN 取负溢出；
 * 超出 64 位由 hirl_num 拒绝（T0b 数值小）。 */
static void hirl_word(long long v, HirWord *w){
    memset(w, 0, sizeof *w);
    if(v < 0){
        w->neg = 1;
        w->lo = (unsigned long long)(-(v + 1)) + 1;
    } else w->lo = (unsigned long long)v;
}

static int hirl_edges_add(HirlRec *rec, int id, const int *to, int n);   /* 定义在 hirl_unreached 前 */

/* MEMBER：a 是指向完整 struct/union 的指针；u.slot 处得有一个字段，其类型与 ty（指向成员的指针）
 * 的基类型相容。C 前端只从字段表里查偏移，查不到就不建节点——文本里的越界/错配同理拒收。 */
static int hirl_member_ok(HirNode *base, Type *nty, long long off){
    Type *pt, *mt;
    TypeStruct *sd;
    int i;
    if(!base || !base->ty || type_kind(base->ty) != TY_PTR) return 0;
    if(!nty || type_kind(nty) != TY_PTR) return 0;
    pt = type_base(base->ty);
    mt = type_base(nty);
    if(!pt || (type_kind(pt) != TY_STRUCT && type_kind(pt) != TY_UNION)) return 0;
    sd = type_struct_info(pt);
    if(!sd || !sd->complete) return 0;
    for(i = 0; i < sd->nfields; i++)
        if(sd->fields[i].offset == (unsigned)off && type_compatible(sd->fields[i].type, mt)) return 1;
    return 0;
}

static int hirl_node_line(HirlRec *rec, char *tok[], int n){
    long long id = 0, sl = -1, lo = 0, ai = -1, bi = -1, ci = -1, na = -1;
    int op, sub = 0, k, nt = 0;
    int to[67], avids[64];
    Type *ty0 = NULL;
    HirNode *hx = NULL, *ka = NULL, *kb = NULL, *kc = NULL;
    char *name = NULL;
    if(!rec || n < 10) return 0;
    if(!hirl_num(tok[1], &id) || !hirl_num(tok[5], &sl) || !hirl_num(tok[6], &lo)
       || !hirl_num(tok[7], &ai) || !hirl_num(tok[8], &bi) || !hirl_num(tok[9], &ci)) return 0;
    if(id != rec->nnode) return 0;
    op = hirl_opcode(tok[2]);
    if(op < 0) return 0;
    if(!hirl_node_sub(op, tok[3], &sub)) return 0;
    if(!hirl_tytok(tok[4], &ty0)) return 0;
    if(ai < -1 || ai >= id || bi < -1 || bi >= id || ci < -1 || ci >= id) return 0;
    if(ai >= 0) ka = rec->nodes[ai];
    if(bi >= 0) kb = rec->nodes[bi];
    if(ci >= 0) kc = rec->nodes[ci];
    if(n >= 11 && strcmp(tok[10], "-")) name = tok[10];
    if(n >= 12 && !hirl_num(tok[11], &na)) return 0;
    if(op == H_CONST){
        HirWord w;
        hirl_word(lo, &w);
        hx = hir_const(rec->hc, ty0, w);
        if(hx) hx->sub = sub;
    } else if(op == H_SYM){
        HirWord w;
        if(!name) return 0;
        hirl_word(lo, &w);
        hx = hir_sym(rec->hc, strdup(name), w);
        if(hx) hx->ty = ty0;
    } else if(op == H_FRAME || op == H_LOCAL){
        if(sl < 0 || sl >= rec->hfn.nslots) return 0;
        hx = hir_stmt(rec->hc, op, NULL, NULL, NULL);
        if(hx){ hx->ty = ty0; hx->u.slot = (int)sl; }
    } else if(op == H_MEMBER){
        if(sl < 0 || !hirl_member_ok(ka, ty0, sl)) return 0;
        hx = hir_stmt(rec->hc, op, ka, NULL, NULL);
        if(hx){ hx->ty = ty0; hx->u.slot = (int)sl; }
    } else if(op == H_BIN){
        if(!ka || (!kb && sub != -2)) return 0;
        if(sub == -1 && !kc) return 0;
        if(hirl_cbin_sub(sub) && sl < 0) return 0;   /* test66 小批 + W2.2-S9：__cmpd 槽（0=var 左值） */
        hx = hir_bin(rec->hc, sub, ka, kb);
        if(hx){ hx->ty = ty0; if(sub == -1) hx->c = kc;
                if(hirl_cbin_sub(sub)) hx->u.slot = (int)sl;
}
    } else if(op == H_UN){
        if(!ka) return 0;
        hx = hir_un(rec->hc, sub, ka);
        if(hx) hx->ty = ty0;
    } else if(op == H_ICMP){
        if(!ka || !kb) return 0;
        hx = hir_cmp(rec->hc, 0, sub, ka, kb);
        if(hx) hx->ty = ty0;
    } else if(op == H_CONV){
        if(!ka || !ty0) return 0;
        hx = hir_conv(rec->hc, sub, ty0, ka);
    } else if(op == H_LOAD){
        if(!ka) return 0;
        hx = hir_load(rec->hc, ty0, 0, ka);
    } else if(op == H_INDEX){
        if(!ka || !kb) return 0;
        hx = hir_stmt(rec->hc, H_INDEX, ka, kb, NULL);
        if(hx) hx->ty = ty0;
    } else if(op == H_CALL){
        HirNode *args[64];
        if(n < 12 || na < 0 || na > 64) return 0;
        if(n < 12 + (int)na) return 0;
        if(!ka) return 0;
        for(k = 0; k < (int)na; k++){
            long long avid = -1;
            if(!hirl_num(tok[12 + k], &avid) || avid < 0 || avid >= id) return 0;
            args[k] = rec->nodes[avid];
            avids[k] = (int)avid;
        }
        /* 聚合体 ABI 批 C 改形：sret 缓冲由消费端统一暂存（hirl_sret_walk），不再从
           NODE b 字段读——字节恒等目标（C 文本路径）对聚合返回调用是两步（专用暂存
           缓冲 + copy_words），直写偏离该序。 */
        hx = hir_call(rec->hc, NULL, ka, NULL, args, (int)na);
        if(hx){ hx->ty = ty0; hx->sub = sub; }
    } else if(op == H_INCDEC){
        /* RFC-M4-03：值位置 ++/--（sub=1 前置/2 后置、val=±1 步长、a=左值地址） */
        if(!ka) return 0;
        hx = hir_stmt(rec->hc, op, ka, NULL, NULL);
        if(hx){ hx->ty = ty0; hx->sub = sub; hx->u.slot = (int)sl; }
    } else if(op == H_S_EVAL){
        if(!ka) return 0;
        hx = hir_stmt(rec->hc, op, ka, NULL, NULL);
        if(hx){ hx->ty = ty0; hx->sub = sub; hx->u.slot = (int)sl; }
    } else if(op == H_S_STORE){
        if(!ka || !kb) return 0;
        hx = hir_stmt(rec->hc, op, ka, kb, kc);
        if(hx){ hx->ty = ty0; hx->sub = sub; }
    } else {
        hx = hir_stmt(rec->hc, op, ka, kb, kc);
        if(hx){ hx->ty = ty0; hx->sub = sub; }
    }
    if(!hx) return 0;
    if(!hirl_shape_ok(hx)) return 0;                 /* 子节点有无、私有编码的取值域 */
    if(ai >= 0) to[nt++] = (int)ai;
    if(bi >= 0) to[nt++] = (int)bi;
    if(ci >= 0) to[nt++] = (int)ci;
    if(op == H_CALL) for(k = 0; k < na; k++) to[nt++] = avids[k];
    if(!hirl_edges_add(rec, (int)id, to, nt)) return 0;
    if(rec->nnode >= rec->capnode){
        int nc = rec->capnode ? rec->capnode * 2 : 64;
        HirNode **nv = realloc(rec->nodes, sizeof(HirNode*) * (size_t)nc);
        if(!nv) return 0;
        rec->nodes = nv;
        rec->capnode = nc;
    }
    rec->nodes[rec->nnode++] = hx;
    return 1;
}

static int hirl_root_line(HirlRec *rec, char *tok[], int n){
    long long rid = -1;
    if(!rec || n != 2 || !hirl_num(tok[1], &rid)) return 0;
    if(rid < 0 || rid >= rec->nnode) return 0;
    if(rec->got_root) return 0;
    if(rec->nodes[rid]->op < H_STMT_BASE) return 0;
    rec->hfn.body = rec->nodes[rid];
    rec->got_root = 1;
    return 1;
}

/* NODE 表里的节点必须全部从 ROOT 可达（CALL 连实参一起走）。不可达节点是生产者多建的——
 * 不影响产物，却会混进 HIRCONS 计数、掩盖两轨 HIR 不同形，所以一概拒收。
 * 子节点号在装载时记进邻接表（edge_from/child），这里只按下标走；显式栈，SEQ 链可以很长；
 * 不用 qsort/bsearch——guest libc 没有它们（自举链接会断）。 */
static int hirl_edges_add(HirlRec *rec, int id, const int *to, int n){
    int k, nc;
    int *nf;
    if(id + 1 >= rec->capfrom){
        nc = rec->capfrom ? rec->capfrom * 2 : 64;
        while(nc <= id + 1) nc *= 2;
        nf = realloc(rec->edge_from, sizeof(int) * (size_t)nc);
        if(!nf) return 0;
        rec->edge_from = nf;
        rec->capfrom = nc;
    }
    if(rec->nchild + n > rec->capchild){
        nc = rec->capchild ? rec->capchild * 2 : 256;
        while(nc < rec->nchild + n) nc *= 2;
        nf = realloc(rec->child, sizeof(int) * (size_t)nc);
        if(!nf) return 0;
        rec->child = nf;
        rec->capchild = nc;
    }
    rec->edge_from[id] = rec->nchild;
    for(k = 0; k < n; k++) rec->child[rec->nchild + k] = to[k];
    rec->nchild += n;
    return 1;
}

/* 返回 0 = 全可达；>0 = 第一个不可达节点的序号 + 1；-1 = 表不全或内存不足。 */
static int hirl_unreached(HirlRec *rec){
    char *mark = NULL;
    int *stk = NULL;
    int sp = 0, i, k, n = rec->nnode, first = -1;
    if(n <= 0 || !rec->edge_from || (!rec->child && rec->nchild > 0)) return -1;   /* 全无子节点的函数：child 表未分配，正常 */
    mark = calloc((size_t)n, 1);
    stk = malloc(sizeof(int) * (size_t)n);
    if(mark && stk){
        int root = -1;                            /* ROOT 节点下标；找不到 = 表不全，按 -1 处理 */
        rec->edge_from[n] = rec->nchild;          /* 末尾哨兵 */
        for(i = 0; i < n; i++)
            if(rec->nodes[i] == rec->hfn.body){ root = i; break; }
        if(root >= 0){                            /* ADR-57 R-2：清理汇合不用 goto 目标标签，嵌套等价改写 */
            mark[root] = 1;
            stk[sp++] = root;
            while(sp > 0){
                i = stk[--sp];
                for(k = rec->edge_from[i]; k < rec->edge_from[i + 1]; k++){
                    int c = rec->child[k];
                    if(mark[c]) continue;
                    mark[c] = 1;
                    stk[sp++] = c;
                }
            }
            first = 0;
            for(i = 0; i < n; i++)
                if(!mark[i]){ first = i + 1; break; }
        }
    }
    free(mark);
    free(stk);
    return first;
}

static int hirl_endfunc(HirlRec *rec, int hr_ix){
    HirDiag dg;
    int i, fi, bad, isvoid;
    if(!rec || !rec->got_root || !rec->hfn.body) return 0;
    fi = hirl_unreached(rec);
    if(fi != 0){
        fprintf(stderr, "trirv_cc: --hir %s 的 NODE 表有从 ROOT 不可达的节点（%d 号）\n", rec->name, fi - 1);
        return 0;
    }
    /* RETURN 与 FUNC 的返回类型须自洽：void 函数的 return 不带回值，非 void 函数的 return 必须带值 */
    isvoid = rec->ret_adt && type_kind(rec->ret_adt) == TY_VOID;
    for(i = 0; i < rec->nnode; i++)
        if(rec->nodes[i]->op == H_S_RETURN && isvoid != (rec->nodes[i]->a == NULL)){
            fprintf(stderr, "trirv_cc: --hir %s 的 RETURN 与返回类型不自洽（%d 号）\n", rec->name, i);
            return 0;
        }
    for(i = 0; i < rec->nparams; i++){
        if(!rec->pnames[i]) return 0;
        if(!rec->ptys[i]) return 0;
    }
    hir_diag_init(&dg, hirl_verify_sink, NULL);
    bad = hir_verify(&rec->hfn, &dg);
    if(bad != 0){
        fprintf(stderr, "trirv_cc: --hir hir_verify 拒绝 %s（%d 条违规）\n", rec->name, bad);
        return 0;
    }
    for(i = 0; i < SYM.NFN; i++)
        if(!strcmp(symfn_name(i), rec->name)) return 0;
    /* RFC-M4-04：直接登记 HIR 条目，不造 N_FUNC/N_BLOCK/fx 假 AST。 */
    fi = symfn_add_hir(rec, hr_ix);
    GROW(SYM.DEFER_FNS, SYM.CAPDEFER, SYM.NDEFER, int);
    SYM.DEFER_FNS[SYM.NDEFER++] = fi;
    HIR_TOTAL_NODES += rec->nnode;
    return 1;
}

/* 读 HIR 1 模块文本 → 类型/全局/字符串/函数表 → 逐函数校验并挂进 FNS/DEFER_FNS。
 * 返回 0 = 成功；非 0 = 失败（调用方在 main 里直接 return 1，不写产物）。 */
static int hirl_boot(const char *path){
    FILE *fp;
    char line[4096];
    char *tok[256];
    int n, got_hdr = 0, got_end = 0;
    HirlRec *cur = NULL;
    int cur_ix = -1;
    fp = fopen(path, "r");
    if(!fp){ fprintf(stderr, "trirv_cc: --hir 打不开 '%s'\n", path); return 1; }
    while(fgets(line, sizeof line, fp)){
        n = hirl_split(line, tok, 256);
        if(n == 0) continue;
        if(!got_hdr){
            if(n != 2 || strcmp(tok[0], "HIR") || strcmp(tok[1], "1")){
                fprintf(stderr, "trirv_cc: --hir 首行须为 'HIR 1'\n");
                fclose(fp); return 1;
            }
            got_hdr = 1;
            continue;
        }
        if(got_end){
            fprintf(stderr, "trirv_cc: --hir END 之后有多余内容\n");
            fclose(fp); return 1;
        }
        if(!strcmp(tok[0], "STRUCT")){
            if(cur){ fprintf(stderr, "trirv_cc: --hir STRUCT 不得在 FUNC 内\n"); fclose(fp); return 1; }
            if(!hirl_struct_line(tok, n)){
                fprintf(stderr, "trirv_cc: --hir 坏的 STRUCT 行\n");
                fclose(fp); return 1;
            }
        } else if(!strcmp(tok[0], "STR")){
            if(cur){ fprintf(stderr, "trirv_cc: --hir STR 不得在 FUNC 内\n"); fclose(fp); return 1; }
            if(!hirl_str_line(tok, n)){
                fprintf(stderr, "trirv_cc: --hir 坏的 STR 行\n");
                fclose(fp); return 1;
            }
        } else if(!strcmp(tok[0], "GLOB")){
            if(cur){ fprintf(stderr, "trirv_cc: --hir GLOB 不得在 FUNC 内\n"); fclose(fp); return 1; }
            if(!hirl_glob_line(tok, n)){
                fprintf(stderr, "trirv_cc: --hir 坏的 GLOB 行\n");
                fclose(fp); return 1;
            }
        } else if(!strcmp(tok[0], "FUNC")){
            if(cur){ fprintf(stderr, "trirv_cc: --hir FUNC 未以 ENDFUNC 收尾\n"); fclose(fp); return 1; }
            GROW(HIR_RECS, HIR_CAPREC, HIR_NREC, HirlRec);
            memset(&HIR_RECS[HIR_NREC], 0, sizeof(HirlRec));
            if(!hirl_func_line(&HIR_RECS[HIR_NREC], tok, n)){
                fprintf(stderr, "trirv_cc: --hir 坏的 FUNC 行\n");
                fclose(fp); return 1;
            }
            cur = &HIR_RECS[HIR_NREC];
            cur_ix = HIR_NREC;
            HIR_NREC++;
        } else if(!strcmp(tok[0], "PARAM")){
            if(!hirl_param_line(cur, tok, n)){
                fprintf(stderr, "trirv_cc: --hir 坏的 PARAM 行\n");
                fclose(fp); return 1;
            }
        } else if(!strcmp(tok[0], "SLOT")){
            if(!hirl_slot_line(cur, tok, n)){
                fprintf(stderr, "trirv_cc: --hir 坏的 SLOT 行\n");
                fclose(fp); return 1;
            }
        } else if(!strcmp(tok[0], "NODE")){
            if(!hirl_node_line(cur, tok, n)){
                /* 诊断号只走装载器自己的 hirl_num——atoll 不在自举链接单元里，
                 * 引用进符号表后 guest 链接必断（L3 实证）。 */
                long long _dn;
                int _di;
                fprintf(stderr, "trirv_cc: --hir 坏的 NODE 行（第 %d 号）:",
                    hirl_num(tok[1], &_dn) ? (int)_dn : -1);
                for(_di = 0; _di < n; _di++) fprintf(stderr, " %s", tok[_di]);
                fprintf(stderr, "\n");
                fclose(fp); return 1;
            }
        } else if(!strcmp(tok[0], "ROOT")){
            if(!hirl_root_line(cur, tok, n)){
                fprintf(stderr, "trirv_cc: --hir 坏的 ROOT 行\n");
                fclose(fp); return 1;
            }
        } else if(!strcmp(tok[0], "ENDFUNC")){
            if(!cur){
                fprintf(stderr, "trirv_cc: --hir 多余的 ENDFUNC\n");
                fclose(fp); return 1;
            }
            if(!hirl_endfunc(&HIR_RECS[cur_ix], cur_ix)){
                fclose(fp); return 1;
            }
            cur = NULL;
            cur_ix = -1;
        } else if(!strcmp(tok[0], "END")){
            if(cur){ fprintf(stderr, "trirv_cc: --hir END 前缺 ENDFUNC\n"); fclose(fp); return 1; }
            got_end = 1;
        } else {
            fprintf(stderr, "trirv_cc: --hir 未知行 '%s'\n", tok[0]);
            fclose(fp); return 1;
        }
    }
    fclose(fp);
    if(!got_hdr || cur || HIR_NREC == 0){
        fprintf(stderr, "trirv_cc: --hir 内容不完整（hdr=%d cur=%d fns=%d）\n", got_hdr, cur != NULL, HIR_NREC);
        return 1;
    }
    fprintf(stderr, "HIRCONS fns=%d nodes=%d\n", HIR_NREC, HIR_TOTAL_NODES);
    HIR_INPUT_MODE = 1;
    return 0;
}

/* --hir 入口：收集 -l、拒 .trvo 产出、装载模块。返回非 0 = 失败（main 原样返回，不写产物）。
 * 待导入库表是 main 的函数内 static，经出参写入。 */
static int hirl_main(int argc, char **argv, char ***paths, int *npaths, int *cappaths){
    for(int ai=2;ai<argc;ai++){
        if(!strcmp(argv[ai],"-l")){
            if(ai+1>=argc){ fprintf(stderr,"-l needs file\n"); return 1; }
            ai++;
            { size_t L=strlen(argv[ai]);
              if(L>5&&!strcmp(argv[ai]+L-5,".trvo")){
                  *paths=grow(*paths,cappaths,*npaths,sizeof(char*));
                  (*paths)[(*npaths)++]=strdup(argv[ai]);
              } else {
                  fprintf(stderr,"--hir: -l 仅支持 .trvo 库文件（got '%s'）\n",argv[ai]);
                  return 1;
              } }
        } else if(!strcmp(argv[ai],"-I")){ ai++;
        } else if(argv[ai][0]=='-'&&argv[ai][1]=='I'){ continue; }
    }
    if(strlen(argv[2])>5 && !strcmp(argv[2]+strlen(argv[2])-5,".trvo")){
        fprintf(stderr,"trirv_cc: --hir 只产出 .trv 可执行文件（.trvo 导出要写类型串，直出路径不建类型串通道）\n");
        return 1;
    }
    if(hirl_boot(argv[1])) return 1;
    CG.IS_TRVO = 0;
    return 0;
}

/* 模块 STR 表 → STRSEG/STRBASE（在 assign_glob_addrs 之后、字符串段起点已定之后调用）。 */
static void hirl_strings_layout(void){
    int i, k;
    HIR_STR_BASE = CG.NSTR;
    for(i = 0; i < HIR_NSTR; i++){
        int len = HIR_STRS[i].len;
        char *buf = malloc((size_t)len + 1);
        const char *h = HIR_STRS[i].hex;
        if(!buf){ fprintf(stderr, "trirv_cc: out of memory（HIR 字符串）\n"); exit(125); }
        for(k = 0; k < len; k++){
            int hi = hirl_hexval((unsigned char)h[2 * k]);
            int lo = hirl_hexval((unsigned char)h[2 * k + 1]);
            buf[k] = (char)(hi * 16 + lo);
        }
        buf[len] = 0;
        GROW(CG.STRSEG, CG.CAPSTR, CG.NSTR, char*);
        GROW(CG.STRLEN, CG.CAPSTRLEN, CG.NSTR, int);
        CG.STRSEG[CG.NSTR] = buf;
        CG.STRLEN[CG.NSTR] = len;
        CG.NSTR++;
        CG.STRBASE += len;
    }
}


// clang-format on
