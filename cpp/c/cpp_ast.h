/* cpp_ast.h —— C 移植 AST（0.1.4）。通用槽 tagged union（cfront 式）：
 * k 决定各槽语义。对齐 cpp_parser.py 30+ 节点类的字段映射：
 *   Bin:s=op a=l b=r      Un:s=op a=e          Assign:a=lhs b=rhs
 *   If:a=cond b=then c=els  While:a=cond b=body  For:a=init b=cond c=step d=body
 *   Member:a=obj s=name f1=arrow   MethodCall:a=obj s=name items=args
 *   FreeCall:s=name items=args targs=types/ntargs(-1=无)
 *   New:s=cls items=args   CopyInit:s=cls s2=var a=init
 *   VarDecl:s=name ty a=init   CtorStmt:s=cls s2=var items=args
 *   Return/Throw:a=expr(NULL=缺)  ExprStmt:a  Block:items=stmts
 *   NamedCast:s=kind ty a=expr  DeleteStmt:a=expr
 *   Try:a=try_body items=N_CATCHARM(ty,s=cvar,a=block;catch(...)=ty NULL)
 *   N_DECL(局部):s=name ty a=init | N_CTORSTMT | N_EXPRSTMT
 *   FuncDecl:s=name ty=ret items=N_PARAM(ty,s) c=defaults b=body
 *            f1=c_link s2=ns
 *   Method:s=name ty=ret items=params c=defaults b=body
 *           f1=ACC|F_CONST|F_STATIC|F_VIRTUAL|F_PURE s2=is_special
 *   Ctor:items=params c=inits(N_INIT:s=tgt,items=args) b=body f1=explicit
 *   Dtor:b=body
 *   ClassDecl:s=name s2=base_child? bases=child 链(N_BASE:s)
 *             members=child 链（N_MEMBERDECL/N_STATDECL/NK_METHOD/
 *             NK_CTOR/NK_DTOR）ns/nested_in 记 f 槽外字串 s_ns
 *   TypeSeq:targs=types/ntargs（模板实参） */
#ifndef CPP_AST_H
#define CPP_AST_H

#include "cpp_types.h"

typedef enum {
    NK_NUM, NK_STRLIT, NK_ID, NK_THIS, NK_MEMBER, NK_METHODCALL,
    NK_FREECALL, NK_NEW, NK_DELETESTMT, NK_COPYINIT, NK_NAMEDCAST,
    NK_THROW, NK_TRY, NK_BIN, NK_UN, NK_ASSIGN, NK_VARDECL,
    NK_CTORSTMT, NK_EXPRSTMT, NK_BLOCK, NK_RETURN, NK_IF, NK_WHILE,
    NK_FOR, NK_CLASSDECL, NK_FUNCDECL, NK_METHOD, NK_CTOR, NK_DTOR,
    NK_TFUNC, NK_TCLASS, NK_PARAM, NK_INIT, NK_CATCHARM, NK_BASE,
    NK_MEMBERDECL, NK_STATDECL,
    /* 2026-12-05 第一档（追加在末尾：sema dump 按 (int)k 编号，旧值不动）
     *   Cond:a=cond b=then c=els        IncDec:a=e s=op f1=后缀
     *   Switch:a=expr items=CaseArm 链  CaseArm:a=label(NULL=default) items=stmts
     *   Break/Continue:叶              Assign:s=复合算子(NULL=纯赋值)
     *   Num:f1=1 bool 字面量(true/false) f1=2 char 字面量 */
    NK_COND, NK_INCDEC, NK_SWITCH, NK_CASEARM, NK_BREAK, NK_CONT
} NKind;

/* sema 引用类别 / 实参绑定 */
enum { RK_NONE = 0, RK_VAR, RK_MEMBER, RK_STATIC, RK_CLASS };
enum { BIND_NONE = 0, BIND_REF, BIND_ADDR, BIND_DEREF, BIND_VALUE, BIND_MAT };

/* 基路径深度上限（T2-b-0：派生→基子对象调整 = 基槽位下标序列；超限 E0，不静默丢） */
#define S_MAX_BASEPATH 8

/* 访问级（Method/MemberDecl f1 低 2 位） */
enum { ACC_PUBLIC = 0, ACC_PRIVATE = 1, ACC_PROTECTED = 2 };
/* 方法/构造标志位（f1 高位） */
enum { F_CONST = 4, F_STATIC = 8, F_VIRTUAL = 16, F_PURE = 32,
       F_EXPLICIT = 64 };
/* TriRV C 方言的 & | ~ 是逐 trit 本征（TAND/TOR/TNOT），不是位运算。
 * 方法标志=互斥 2 的幂的**和**；用除法取位/置位宏（等价二进制 bit 操作）。 */
#define FBIT(x,f)  (((x) / (f)) % 2)
#define FSET(x,f)  ((x) + (1 - FBIT(x,f)) * (f))
#define FCLR(x,f)  ((x) - FBIT(x,f) * (f))

typedef struct Node Node;
struct Node {
    NKind k;
    int line;
    long num;
    int f1, f2;
    char *s, *s2;
    CType *ty;
    CType **targs;
    int ntargs;               /* -1=无显式模板实参 */
    Node *a, *b, *c, *d;
    Node *items;              /* 子链（next 链接） */
    int nitems;
    Node *next;               /* 兄弟链 */
    char *ns;                 /* 类/函数命名空间（0.0.13） */
    char *nested_in;          /* 外层类键（0.0.22） */
    int forward;              /* 前向声明 */
    int recv_base;            /* 0.1.1a 多继承接收者子对象序（位 0 不标） */
    /* ---- sema 期字段（0.1.5 S2）---- */
    CType *sty;               /* check_expr 解析类型（e.ty） */
    int lval;
    int ref_kind;             /* RK_NONE/RK_VAR/RK_MEMBER/RK_STATIC/RK_CLASS */
    int bind;                 /* BIND_REF/ADDR/DEREF/VALUE/MAT */
    char *owner;              /* 成员/静态归属类键 */
    char *cname;              /* 类名引用键（typeid 面） */
    Node *sig;                /* 解析 callee（NK_METHOD/NK_FUNCDECL） */
    char *sig_owner;          /* callee 声明类键 */
    Node *call;               /* operator=/conv 包装调用 */
    Node *conv;               /* 拷贝初始化转换 ctor */
    int user_copy;
    char *throw_cls;          /* 0.0.38 类对象抛出 */
    int ti_kind;              /* 0=static 1=dyn（typeid） */
    char *ti_class;
    char *dtor_key, *op_del;  /* delete 面 */
    char *mname;              /* mangling 结果（lower 用） */
    Node *fn_dtors;           /* RAII 对链（NK_INIT: s=var s2=ckey） */
    Node *defaults;           /* 方法/函数默认实参链（d 槽复用） */
    char *base_key;           /* Phase B 位 0 基类键（parse 层 base 字串） */
    Node *bases_keys;         /* 多基键链（NK_BASE） */
    /* ---- lower 输入面（0.1.6 P0/P1）---- */
    Node *hoists;             /* 物化清单链（NK_INIT: s=临时名, a=源表达式） */
    int dc_kind;              /* dynamic_cast：0=非 1=up/same 2=down */
    int up_base;              /* 上转型首跳槽位序（0=无/位 0；=up_path[0]，旧读者与 dump 兼容） */
    int up_path[S_MAX_BASEPATH]; /* 上转型基路径（T2-b-0：声明序槽位下标序列；仅含非零跳时注记） */
    int up_n;                 /* up_path 长度（0=无注记；全零路径=零调整，不注记） */
    Node *main_body;          /* TU 根专用：main 语句链 */
    /* ---- 2026-12-05 子对象生命周期契约（sema 侧，cpp_sema_special.c）---- */
    Node *init_plan;          /* Ctor：规范化初始化清单（NK_INIT 步骤链，见 cpp_sema_special.c） */
    int implicit, deleted;    /* Ctor/Dtor：合成特殊成员 / 删除的隐式默认 ctor */
    int mat_throw;            /* Throw：类右值抛出（物化通道标记） */
    char *raii_flag;          /* CtorStmt/CopyInit：守卫区构造标志名（lower 用） */
};

Node *ast_new(NKind k, int line);
Node *cpp_ast_num(long long v, int line);
Node *ast_deep_copy(Node *n);
Node *ast_chain(Node *head, Node *item);   /* items 链追加，返回新头计数无效 */
int ast_count(Node *chain);
const char *acc_name(int f1);              /* ACC_* → "public"/... */

/* 解析器（cpp_parser_*.c） */
Node *cpp_parse_tu(const char *src, int srclen, int *has_main);
                                           /* 失败=stderr+exit(2)；
                                              返回 TU 根（NK_BLOCK 形态：
                                              a=classes 链 b=funcs 链
                                              c=globals 链 d=sdefs 链
                                              child=templates 链，
                                              num=has_main 恒 1） */
Node *cpp_parse_stmt_pub(void);            /* stmt 入口（内部包装用） */
extern int PP_ERR;                          /* 解析错误标志（exit 前=1） */

#endif /* CPP_AST_H */
