// clang-format off
/* be_shared.h — SPLIT-CC SPLIT-2c 2c-0：共享基础类型与 GROW 宏的唯一真实定义。
 *
 * 从 cc/cc.c（AST/Node/SymState/Global 等类型块、GROW 宏）逐字迁出，原位 include（cc.c:44），
 * 保持匿名结构体序号/解析序与迁前一致。CgState/LinkState 类型因匿名 typedef 序号约束，
 * 分别由 be_cg_types.h（cc.c:5972 原位）与 be_link_types.h（be_asm.c 原位）持有；
 * 三者共同构成单一共享声明源，独立 lint 的 extern 在 be_standalone.h。 */
#ifndef TRV_BE_SHARED_H
#define TRV_BE_SHARED_H
#include <stddef.h>
#include <stdint.h>
#include "wide.h"
#include "arena.h"
#include "type.h"

/* 动态表扩容：n 为即将写入的下标 */
#define GROW(arr, cap, n, type) do{                                 \
        if((n)>=(cap)){                                             \
            (cap)=(cap)?(cap):8;                                    \
            while((n)>=(cap))(cap)*=2;                              \
            (arr)=realloc((arr),(size_t)(cap)*sizeof(type));        \
            if(!(arr)){ fprintf(stderr,"oom\n"); exit(1); }         \
        }                                                           \
    }while(0)

/* ===================== AST ===================== */
typedef enum {
    N_NUM,N_STR,N_VAR,N_BIN,N_UN,N_ASSIGN,N_CALL,N_INDEX,N_MEMBER,N_SIZEOF,
    N_PREINC,N_POSTINC,N_DEREF,N_ADDR,
    N_BLOCK,N_DECL,N_IF,N_WHILE,N_FOR,N_RETURN,N_EXPR,N_BREAK,N_CONT,
    N_FUNC,N_INITLIST,N_VASTART,N_VAARG,N_VAEND,N_DOWHILE,N_CAST,N_LABEL,N_GOTO,N_SWITCH,N_CASE,N_DEFAULT,N_COMPOUND,
    N_ERR,   /* S4：毒化表达式——出错处的占位；所在语句由语句循环丢弃，不进代码生成 */
    /* 不是语法种类：ast_release 的释放标记，借 k 保存（节点进了释放队列，种类就不会再被读）。
       此前借 sret_off 的 -2/-3；M2-1 起 sret_off 只在调用负载里，不是每个节点都有 */
    N_REL_QUEUED,N_REL_KEEP
} NodeKind;
typedef struct Node Node;
typedef struct HirlRec HirlRec;   /* RFC-M4-04：--hir 模块记录（定义在下方） */
/* M2-1（ADR-46）：Node 低频字段外移。自举输入上创建的 59,122 个节点里约 86% 是表达式
   （N_VAR 26.7% / N_NUM 10.4% / N_CALL 8.7%…），而声明、函数定义、列表、调用四类负载
   占 42 字中的 22 字——每个节点都背着用不到的字段。负载拆进按需挂载的辅助结构后，
   负载按种类在 nnew 里挂载；通用遍历器
   以负载指针是否为空来判断，不再依赖「calloc 清零、计数为 0」的巧合。
   M2-3b N0-b（2026-12-07）：数值槽 num 并入 numw，主 Node 为 22 字（guest 198 tryte）——
   自举输入上 72,608 个节点，省一个字就是 653,472 tryte。 */
typedef struct NodePreSlim NodePreSlim;
/* 瘦身前的 42 字布局：只作下面 _Static_assert 的参照，不实例化 */
struct NodePreSlim {
    NodeKind k;
    long long num;
    tri_wide numw;
    char *s;
    int slen;
    int straddr;
    int strsym;
    Node *l,*r,*e;
    Node *cond,*then,*els,*init,*step,*expr;
    Node *stmt;
    Node *fbody;
    Node **body;
    Node **args; int nargs;
    Node **items; int nitems;
    char **dnames; char **dtypes; Node **dinit; int ndecls;
    Type **dtypes_adt;
    Node ***dvla_dims; int *dvla_ndims;
    char **params; char **ptypes; int nparams;
    char *rettype; int variadic;
    int arrow;
    int deref;
    int sret_off;
    int argblk;
    int scope;
    int is_static;
    char **dgnames;
};
/* 四类负载：只挂在声明 / 函数定义 / 列表 / 调用节点上（见 Node 的 dx/fx/lx/cx） */
typedef struct NodeDeclExt {
    char **dnames; char **dtypes; Node **dinit; int ndecls;  /* decl（平行数组） */
    Type **dtypes_adt;                                  /* P1.5 */
    Node ***dvla_dims; int *dvla_ndims;                 /* P3 */
    char **dgnames;     /* 0.1.20：static 局部提升后的全局名（与 dnames 平行） */
    int is_static;      /* 0.1.20：局部声明带 static */
} NodeDeclExt;
typedef struct NodeFuncExt {
    char **params; char **ptypes; int nparams;  /* func */
    char *rettype; int variadic;
    Node *fbody;        /* 函数体(block) */
    int is_static;
    Type **ptypes_adt;  /* 各形参的语义类型（C1-2：按构造给出，按形参个数分配）；取不到的槽位为空 */
    Type *ret_adt;      /* M2-3a B2：返回类型的语义类型；返回函数指针且签名已知时是「指向函数的指针」 */
    Arena *ext_arena;   /* M3-04-3a-2：本函数体的 Node 负载专属 Arena（deferred 函数随之活到最终
                           lower）；lower_function_now 末尾 destroy 并置空。fx 本体在持久 EXT_POOL，
                           故这个指针本身跨函数存活。 */
} NodeFuncExt;
typedef struct NodeListExt {
    Node **items; int nitems;   /* 块语句数组 / initlist / switch 的 case 表 */
} NodeListExt;
typedef struct NodeCallExt {
    Node **args; int nargs;
    int sret_off;       /* 本调用点的 sret 返回缓冲在帧内的偏移；-1 = 不需要 */
    int argblk;         /* 0.1.18：调用嵌套深度→实参暂存块号（防嵌套调用互踩 ARG_OFF） */
    Type *fty;          /* M2-3a B2：被调的函数类型（带签名），sret_slot_walk 定下后缓存；NULL = 直接调用或未知 */
} NodeCallExt;
struct Node {
    NodeKind k;
    tri_wide numw;      /* 数值槽：N_NUM 的全精度字面量；其余种类借放行号 / 小整数（原 num 并入） */
    char *s;            /* 名称/运算符/成员名 */
    int slen;           /* TK_STR 字节长度 */
    int straddr;
    int strsym;         /* TK_STR 字符串符号序号 = STRSEG 下标（跨单元符号化）*/
    Node *l,*r,*e;      /* 二元左右 / 一元子 */
    Node *cond,*then,*els,*init,*step,*expr;
    Node *stmt;         /* while/for 单语句体 */
    int arrow;          /* member -> */
    int synth;          /* M3-3c：节点由编译器合成、不在源码语法树里（TEMP 的依据） */
    int scope;          /* 0.1.20：块作用域 id（collect_decls 分配；0=未分配/根） */
    /* 按需挂载的负载（M2-1）：N_DECL→dx、N_FUNC→fx、N_BLOCK/N_INITLIST/N_SWITCH→lx、
       N_CALL→cx（另有复合字面量借 cx 存匿名缓冲偏移）；其余种类恒为 NULL */
    NodeDeclExt *dx;
    NodeFuncExt *fx;
    NodeListExt *lx;
    NodeCallExt *cx;
    Type *ty;           /* B6 探针：AST 的权威类型 */
};
/* 相对大小锁（规则 F：只用 sizeof 与 0，不写平台绝对尺寸） */
_Static_assert(sizeof(NodeDeclExt) <= sizeof(Node), "声明负载不得大于主 Node");
_Static_assert(sizeof(NodeFuncExt) <= sizeof(Node), "函数负载不得大于主 Node");
_Static_assert(sizeof(NodeListExt) <= sizeof(Node), "列表负载不得大于主 Node");
_Static_assert(sizeof(NodeCallExt) <= sizeof(Node), "调用负载不得大于主 Node");
_Static_assert(sizeof(Node) < sizeof(NodePreSlim), "主 Node 必须小于瘦身前布局");
_Static_assert(sizeof(Node) + sizeof(NodeDeclExt) <= sizeof(NodePreSlim),
               "最重的一种节点（声明：主+负载）不得超过瘦身前的单个节点");
/* Node 负载的全文件持久池：负载随节点创建、整次编译存活、不单独释放；
   ast_release 回收的是节点本体与负载里的动态数组。 */
#define VMT_MAXD 8
typedef struct { Node *fn; int idx; int ndims; int elem;
                 Node *dim[VMT_MAXD]; long long stat[VMT_MAXD]; } VmtEntry;
/* 类型：返回 malloc 的字符串, 如 "int","char*","int[3]","struct Foo" */
/* typedef 名 -> 原类型字符串。C 子集：typedef 只做纯别名（无指针/数组组合声明）。
 * adt（M2-3a B1）：别名登记的函数类型（typedef int F(int);）——此时 real 只能给布局（返回类型的串），
 * 语义类型必须是 TY_FUNC，`F *p` 才知道 p 指向的是函数。其余别名为 NULL（用到时经桥接按 real 取）。 */
/* ladt（M2-3b C1）：别名的布局类型——real 由它打印（函数指针别名记 "int*"、函数类型别名记返回类型），
 * 别名说明符的类型串从它来，不再拼串。
 * B7-d：块级（B7-c）与文件级 typedef 全部走统一表 SK_TYPEDEF——块级条目 depth≥0（sym_close 截断），
 * 文件级条目 depth<0（永不截断）；查找两段式保序：块级反向（最内层先）→ 文件级正序（先来者先命中）。 */
/* 解析期类型可见性表（2026-12-05，C11 _Generic / typeof 的正确性前提）：
 * 局部变量与形参的类型要到 gen 期 collect_decls 才进 LOC 表——解析期 expr_type_adt
 * 对它们查不到类型而回落成 int，`_Generic(c, char: 1, int: 2)` 会静默选错支。
 * 本表按块深度栈式登记 {名字, 类型串}；expr_type_adt 的 N_VAR 分支在 findloc/global
 * 都未命中时查这里。类型串指向声明处的 dtypes/dnames（AST 存活期内有效）。 */

/* ---- B7：统一作用域符号表（六张解析期平表逐张迁入；每迁一张跑差分恒等，全迁完删旧表）----
 * 条目（SymEnt）单数组按时间序追加；查找按种类过滤（反向扫描 = 各原平表的同序）。
 * 作用域栈记每层进层时的 NSE 基线，sym_close 截断——与原 depth+pop 弹出等价，
 * 堆上无每层分配、无零散小块。条目负载未用字段恒 NULL/0。 */
#define SK_VAR     1   /* 变量/形参（原 PTYPES） */
#define SK_TYPEDEF 2   /* typedef 别名（原 LTDEFS + TYPEDEFS） */
#define SK_TAG     3   /* struct/union/enum 标签（原 TAGS） */
#define SK_CEXPR   4   /* constexpr 对象值（原 CEX） */
#define SK_ENUMC   5   /* 枚举常量（原 LEX.ENUMC；迁入起获得块作用域） */
typedef struct SymEnt {
    const char *name; int kind; int depth;
    Type *adt; Type *ladt;                      /* VAR / TYPEDEF 负载（M3-3b B3-c：类型串负载退役，别名与形参只存语义类型） */
    const char *uname; int ukind; int udef;     /* TAG 负载：类型串名 / 种类 / 已见定义体 */
    tri_wide val;                               /* CEXPR / ENUMC 负载 */
} SymEnt;
/* 标签命名空间（C11 6.7.2.3；2026-12-05）：struct/union/enum 的标签**共用**一个命名空间，
 * 类型的身份 = （作用域, 标签）。此前只有无作用域的 STRUCTS 平表：struct X 与 union X 被
 * 当成两个类型静默接受、同一标签重复定义无诊断、块内同名标签遮蔽外层时按名查布局会拿错
 * （clang 与 tri-tcc 均对前者报错；三列差分同源探针挖出）。
 * B7-d 迁入统一表（SK_TAG）：负载挂 SymEnt（uname/ukind/udef），depth = NSCOPE−1，
 * 出块由 sym_close 截断。kind：0=struct 1=union 2=enum；udef=已见到定义体。
 * uname = 类型串里用的名字（"struct <uname>"）：文件作用域就是标签本身；块作用域加 "@序号"
 * 后缀保证唯一——类型串不带作用域，gen 期按名查布局/成员，必须能区分遮蔽的同名标签。
 * '@' 不可能出现在源码标识符里，不会与真名冲突。tag_* 的下标 API 保持：SE 只追加、
 * 截断只砍尾部，活条目的下标在扩容（搬移内容）后不变。 */
/* Member / StructDef（2026-12-05 定义前移：指定初始化器脱糖在解析期就要按成员定位） */
typedef struct { char*name; char*ty; int off; Type *adt; int anon; } Member;
/* aln：聚合体的对齐要求（= 成员最大槽对齐；_Alignas 可抬高，2026-12-05）；
 * is_union：union 布局（全体成员偏移 0，尺寸=最大成员按 aln 圆整）。 */
typedef struct { char*name; int size; Member*m; int nm, cap; int aln; int packed; int aln_ovr; int is_union; int layout_fix;
                  int *anon_off; int nanon; Type *adt;
                  Type **anon_adt; const char*ikey; } StructDef;   /* adt（C2-a）：登记进
    Type ADT 的那份语义类型（struct_type_of 置位）——struct_of 按指针恒等反查布局；手工登记的
    哨兵（__trv_complex）与导入不透明聚合体恒 NULL。
    ikey（M3-3b B1）：布局表的整数键——规范类型串（"struct <uname>" / "union <uname>"）在
    驻留池里的那份指针，登记时置位；struct_find 只比指针，不解析、不比较类型串。
    anon_adt（M3-3b B2）：各匿名成员组的语义类型，与 anon_off 平行——初始化按槽展开时，匿名槽的
    类型是匿名聚合体本身，不是被注入外层表的首成员（此前只有类型串知道这件事）。 */
/* ---- 指定初始化器（C99 6.7.9；2026-12-05）----
 * `.成员 = v` / `[下标] = v` 及链式 `.a.b[2] = v`。解析期**脱糖成位置列表**
 * （空洞补 0），四个消费方（局部声明 / 全局初值编码 / 复合字面量 / 数组尺寸推断）
 * 保持不动。链式设计器从内向外包成"单元素带标记列表"：
 *   .a.b[2] = e  ≡  { .a = { .b = { [2] = e } } }
 * 每层包装在 DESG 侧表登记其设计器（不给 Node 加字段）。类型上下文 INIT_TY
 * 自上而下传递——`struct Q q = { .p = { .y = 1 } }` 的内层列表按成员 p 的类型脱糖。
 * C 语义：带设计器的项把"游标"移到设计位置，其后的位置项从下一位置顺延。 */
typedef struct { Node *item; int is_member; const char *name; int index; int line; int used; } Desg;
/* volatile 形参侧表：不给 Node 加字段（自举 stage1 对结构布局/帧形状敏感）。 */
typedef struct { Node *fn; int idx; } VolParam;
/* 局部声明的 _Alignas 侧表（2026-12-05；与 VOLP 同法——不给 Node 加字段）：
 * 声明节点 + 声明符下标 → 原始对齐值。局部 static 提升为全局时由此取回。 */
typedef struct { Node *decl; int idx; int align; } AlignDecl;
/* ===================== 全局变量 =====================
 * 布局：全局区从 GBASE=200 起，按地址升序依次分配；字符串段（STRBASE）在
 * 全局扫描完成后从全局区末尾起分配 —— 所以顺序必须是：
 *   1) parse_program 收集全局声明（只记类型/初始化表达式，不编数据）
 *   2) main 里 assign_glob_addrs()：给每个全局分配地址 -> 得出全局区末尾
 *   3) STRBASE = 全局区末尾；assign_strings/register_strings 照常分配字符串
 *   4) gen_glob_data()：此时字符串地址已定，char* g="..." 的指针值可回填
 * 未初始化的全局也占地址（bss 语义），但不写 TRV1 段（内存镜像天然为 0）。
 */
typedef struct {
    char *name;
    char *ty;          /* "int" / "char[4]" / "int*" / "struct P" ... */
    Type *adt;         /* P1.5：同一类型的 Type ADT 视图 */
    int addr;          /* tryte 地址（数据段） */
    int size;          /* tryte 数 */
    Node *init;        /* 初始化表达式（编译期常量 / INITLIST / 字符串），NULL=零 */
    int strinit;       /* 1 = init 是 N_STR 且 ty 是指针：数据=字符串地址，延迟回填 */
    int weak;          /* A6 顺延：弱全局（#pragma weak 无目标）——合并时让位强定义 */
    int align;         /* _Alignas 原始值（0=无）；生效对齐见 assign_glob_addrs */
    unsigned char *data;   /* 最终数据（gen_glob_data 之后有效） */
    int ext_size;     /* TRVO 导入的显式尺寸（>0 时优先于 ty_bytes：struct 类型在导入单元未必可见，
                         按 ty 重新推导会塌成 9，与后续全局重叠——2026-12-05） */
} Global;
typedef struct { Global *sym; tri_wide v; } SVal;
/* 地址初值重定位（2026-12-05）：TRVO 的 GLOB hex 曾把导出时的绝对地址烘焙进数据，
 * 主单元布局一变（全局区更长的 main、或导入序不同）就成了垃圾指针——实测
 * `const char *g="…"` / `int *p=&x` / 成员与数组里的地址跨单元取回全 0。现在
 * init_encode 每写一个地址就记一笔（off = 对象内偏移），导出端写 RELOC 记录，
 * gen_glob_data 末尾（全局地址与 STRSEG_START 均已定）统一回填；主单元与导入单元
 * 走同一条路径。stridx>=0：目标是合并 STRSEG 的第 stridx 条字符串；否则是全局 gsym；
 * addend = 地址常量里的加数（arr+1、"…"+3）。gname/gsym 指向 Global.name（稳定）。
 * 导入来的记录 gname 是 strdup 的副本。 */
typedef struct { const char *gname; int off; int stridx; const char *gsym; long long addend; } TReloc;
/* ---- 初始化列表展开（C11 6.7.9；2026-12-05）----------------------------------------------
 * 把 {…} 展开成「叶子步骤」序列：每步是 (类型, 对象内偏移, 表达式)，表达式是标量、
 * char 数组的字符串，或值类型为聚合体的表达式（整体拷贝）。运行期（gen_init_*）与
 * 静态期（init_encode）共用这一份展开，两条路径不再各写一套而语义漂移。
 * 规则：带花括号的子列表 / 字符串 / 聚合体值整体作用于「下一个」子对象（当前子对象若已被
 * 扁平续填了一部分，先就地收尾、余下叶子保持为 0）；标量项在聚合体子对象上续填下一个
 * 标量叶子，填满才前进到下一个子对象。 */
typedef struct { Type*adt; int off; Node*item; } InitStep;   /* adt（C2-e1）：叶子语义类型——init_encode/gen_init_at 的 kind/尺寸判定走它。
 * M3-3b B2：类型串列退役——展开、静态编码、生成都只按 Type* 走 */
/* RFC-M4-04：符号表函数条目（W2.4-①c）。C AST 定义 / .trvo 导入条目经 ast 携带既有
 * N_FUNC；--hir 模块条目经 hr 直接挂 HirlRec，不再伪造 N_FUNC/N_BLOCK 假 AST。
 * 边界允许表（C 前端 AST 准入/降低 30 函数/42 次 + 6 原型）保留 Node* 输入，理由见
 * docs/rfc/RFC-M4-04-符号表与Typed-HIR的AST边界.md 与每函数头注释；只减不增棘轮锁。
 * 「不改 ABI」是承诺：本表只在 cc/cc.c 内部，cc/hir.h / HIR 1 文本 / ABI 不变。 */
enum { SYMFN_AST=0, SYMFN_IMPORT=1, SYMFN_HIR=2 };
typedef struct SymFn {
    int kind;
    char *name;
    Node *ast;
    int hr_ix;   /* kind=SYMFN_HIR：HIR_RECS 下标（不能存指针：GROW 会搬移数组） */
} SymFn;
/* ---- 模块状态 SYM（M2-2/S3）----
 * 原文件级 static 迁入，单层实例：成员名不变，引用写作 SYM.<成员>（不写 CX.xxx->）。 */
typedef struct SymState {
    Arena EXT_POOL;
    /* M3-04-3a-2：Node 负载的按函数归属（见 NodeFuncExt.ext_arena）。
     * CUR_EXT 只在 parse_block（函数体）期间非空，指向该函数专属 Arena；文件作用域、
     * 导入与生成期恒为空 → 负载落 EXT_POOL。GINIT_POOL 持久保存 hoisted static 初值
     * AST 的副本负载：hoist 时从函数 arena 重挂过来，函数 arena 销毁后 Global.init
     * 仍可安全引用。两者都是全零合法状态，无需 cx_init 赋值（零初始化即可）。 */
    Arena *CUR_EXT;
    Arena GINIT_POOL;
    /* M3-04-2d：VMT 原为定长 64，超限静默丢弃（多 VLA 形参 TU 会漏建步长表）。
       改为按需扩容；条目在函数下降后由 vmt_drop_fn 清尾。 */
    VmtEntry *VMT;
    int NVMT;
    int CAPVMT;
    /* parse_type 最近一次是否吃到 static。parse_decl 读它决定局部 static
     * 是否走“提升为唯一 BSS 全局”（文件级 static 由全局路径处理，忽略此标志）。 */
    int LAST_TYPE_STATIC;
    int LAST_TYPE_VOLATILE;   /* parse_type 最近一次是否吃到 volatile */
    int LAST_TYPE_ATOMIC;   /* parse_type 最近一次是否吃到 _Atomic（C11，M6 第一刀） */
    int LAST_TYPE_ALIGN;   /* parse_type 最近一次吃到的 _Alignas 值（0=无；C11 6.7.5） */
    int LAST_TYPE_CONSTEXPR;   /* parse_type 最近一次是否吃到 constexpr（C23 7.12） */
    int DEF_IS_UNION;   /* struct_def_semi 的种类：1=union（由调用方置位后复位） */
    /* M6 第二刀（2026-12-29）：布局属性挂起旗标。skip_attr 捕获 [[packed]]/[[aligned(N)]]
       （及 GNU 拼写），struct/union 定义位消费；未消费在下一属性扫描点诚实拒绝（不许静默泄漏）。 */
    int ATTR_PACKED;    /* 已捕获未消费的 packed */
    int ATTR_ALIGN;     /* 已捕获未消费的 aligned(N)（0=无） */
    int DEF_PACKED;     /* struct_def_semi 的 packed（调用方置位后复位，同 DEF_IS_UNION） */
    int DEF_ALIGN;      /* struct_def_semi 的 aligned(N)（0=无） */
    int CX_SCRATCH_DEPTH;   /* M6 尾单：复数值上下文嵌套深度（单槽草稿——嵌套即拒） */
    int LAST_TYPE_TAGGED;   /* parse_type 的说明符是带标签的 struct/union/enum（纯类型声明合法） */
    int PT_NO_ARRAY;   /* 调用 parse_type 前置 1：不吸收紧跟说明符的抽象数组维度 [N]（由调用方自己解析）*/
    /* typeof(_Alignas 对象) 拒绝用：名字是否指向带 _Alignas 的全局/局部 static。
     * ALND 登记的是声明节点+下标（见 parse_decl），这里按声明符名字另存一份。 */
    char *ALGN;
    int NALGN;   /* NALGN 条 × 64 字节的平铺缓冲（自举子集：不支持指向数组的指针声明符） */
    SymEnt *SE;    /* B7：统一作用域符号表条目（时间序；查找按 SK_* 过滤） */
    int NSE;
    int CAPSE;
    int *SCOPE;    /* 作用域栈：每层进层时的 NSE 基线（sym_close 截断用） */
    int NSCOPE;
    int CAPSCOPE;
    int TAG_SEQ;
    int PDEPTH;   /* 语句/表达式解析深度（包装式计数防平级累加） */
    int EDEPTH;
    int GDEPTH;   /* 表达式生成（eval）递归深度 */
    /* 堆上动态表（自举约束：静态数据区上限 262144 tryte，4096 项 × 54 tryte 的静态数组会把
     * 编译器自己的数据区顶过线——"数据区顶 335237 越过栈基址"，2026-12-05 自举实测） */
    Desg *DESG;
    int NDESG;
    int CAPDESG;
    Type *INIT_TY_ADT;     /* 正在解析的初始化列表的目标语义类型（M3-3b B2-b：类型串上下文退役） */
    int DECL_KEEP_SEMI;
    VolParam *VOLP;        /* volatile 形参表：堆上按需翻容（DEF-PARAM-01 同批；原 VOLP[128] 超限静默丢条） */
    int NVOLP;
    int CAPVOLP;
    int VOLP_PEAK;         /* 占用高水位——只给 TRV_TABLE_DEBUG 看（parse-end 时已按函数清尾，NVOLP 恒为 0） */
    int TOP_VOLATILE;
    int MEMB_VOLATILE;
    int PARAM_VOL;
    AlignDecl *ALND;       /* 局部声明的 _Alignas 侧表：堆上按需翻容（DEF-ALND-01；原 ALND[256] 第 257 个起静默丢对齐） */
    int NALND;
    int CAPALND;
    int ALND_PEAK;         /* 占用高水位——只给 TRV_TABLE_DEBUG 看（ALND 每个函数 hoist 后清尾，NALND 恒为 0） */
    /* TRV-TEMP-FLOAT-GUARD: lift when TF45 lands post-M3 */
    /* ===================== 临时浮点拦截·语义层（2026-12-06 用户拍板）=====================
     * 触发条件是「出现浮点值计算或跨类型数值转换」，不是「出现浮点类型名」。放行的是同类型载体搬运：
     * float / double / long double 在本目标是同一种 8-tryte 表示（TF45 raw），声明、原型、指针、sizeof、
     * va_arg、同类型赋值/传参/返回都是原样拷贝，不存在语义失真；一刀切会让 #include <stdlib.h> /
     * <math.h> 的程序死在头文件里，并切断 guest libc 与 tri-tcc 编出的浮点单元之间的 .trvo ABI 衔接。
     * 一律响亮拒绝——编得过就是静默的整数语义错编：
     *   算术 + - * / % 等、复合赋值、++/--、一元负号；
     *   关系/相等比较，以及真值判断（if/while/for/do/三目的条件、!、&&、||、switch、数组下标——
     *   浮点真值即与 0.0 比较）；
     *   整数↔浮点转换：显式强转，与隐式转换（初始化、赋值、传参、返回、三目两臂不合）。
     * 时机：每条语句解析完的那一刻（parse_block 循环逐条调用）——此时块内局部变量还在解析期
     * 可见性表里；嵌套块各自负责自己那条，switch 体与外层同作用域、由 switch 语句自己走一遍。
     * 省时开关 FLOAT_SEEN：本文件没出现过浮点类型名（parse_type 置位）就整体不走查——编译器自身
     * 与绝大多数程序分文不付。
     * 豁免：P5 `_Complex` 的分量——__real__ / __imag__ 生成 struct __trv_complex 的 re/im 成员访问，
     * 既有 P5 套件对分量做整数语义运算；分量记为 -1：不参与运算检查，与任何类型相容。
     * 已知边界：函数指针的签名不进类型系统（一律 int*）——经函数指针的调用，浮点实参一律拒绝；
     * 无原型 `()`、隐式声明与变参尾部的形参类型未知，实参照常放行（va_arg 提取靠它）；
     * 聚合初始化的花括号省略写法只走查表达式、不做整浮对照。 */
    const char *CUR_FN_RET;   /* 正在解析其函数体的返回类型（return 的转换检查） */
    Type *CUR_FN_RET_ADT;     /* 同上：语义返回类型（桥接清零批） */
    const char *CUR_FN_NAME;  /* 正在解析其函数体的函数名（__func__，M2-3a B5）；函数体之外为 NULL */
    /* ===================== 类型系统 =====================
     * 类型用字符串表示：int / char / unsigned / void / va_list /
     * "struct S" / 后缀 * / 后缀 [n]（可多维）。与 cc.py 约定一致：
     *   int 与指针 = 8 tryte（WORD_TRYTES），char = 1 tryte，结构体成员按 8 对齐。
     */
    StructDef *STRUCTS;
    int NSTRUCT;
    int CAPSTRUCT;
    /* P1.4b：Type ADT 生产桥接。TYPE_STRUCT_CACHE 与 STRUCTS 同下标；
     * 先放 incomplete 占位，再 complete，支持自引用 struct 指针。 */
    Type **TYPE_STRUCT_CACHE;
    int TYPE_STRUCT_CAP;
    SymFn *FNS;
    int NFN;
    int CAPFN;
    char **PROTOS;
    int NPROT;
    int CAPPROT;   /* 原型名登记（2026-11-22）：N_CALL 符号直发的判据 */
    int *PROTNP;   /* 原型形参数（-1 = `()` 无原型信息，2026-12-04） */
    char **PROTRETS;
    Type **PROTRET_ADT;  /* M2-3a B2：与 PROTRETS 平行；原型返回函数指针且签名已知时非空 */
    int *PROTVAR;
    int CAPPRET;
    int *PROTSTATIC;   /* 原型带 static = 内部链接；后继不带存储类说明符的定义继承它（C11 6.2.2p4） */
    char ***PROTPT;   /* 原型形参类型表（逐原型指向其形参类型数组；TRV-TEMP-FLOAT-GUARD 传参转换检查） */
    Type ***PROTPT_ADT;   /* 同上：形参的语义类型（桥接清零批） */
    Global *GLOBS;
    int NGLOB;
    int CAPGLOB;
    /* M3-04-β：hoisted 局部 static 暂存（tvo_import 之后按 FNS 顺序合并进 GLOBS） */
    Global *HGLOB;
    int NHGLOB;
    int CAPHGLOB;
    /* M3-04-γ：deferred 函数（FNS 下标）——parse 期预扫不可解析名；δ 后降 */
    int *DEFER_FNS;
    int NDEFER;
    int CAPDEFER;
    char **WEAKG_NAMES;
    int NWEAKG;
    int CAPWEAKG;   /* 弱全局名集合（无目标形态）*/
    const char *current_glob_name;   /* 正在编码初值的全局名（报错用） */
    int SVAL_STRSYM;
    int SVAL_STRADDR;   /* s_static 最近折叠的字符串（-1 = 无） */
    TReloc *RELOC;
    int NRELOC;
    int CAPRELOC;
    const char *RELOC_CUR;   /* 正在编码初值的全局名 */
    unsigned char *RELOC_BASE;   /* 该全局的数据基址（算 off） */
    InitStep *ISTEPS;
    int NISTEP;
    int CAPISTEP;
    int IEXPAND_DEPTH;
    int ICONSUME_DEPTH;
    /* ===================== 局部 static 提升（0.1.20） =====================
     * C 语义：函数内 static 对象是**唯一**的、零初始化/常量初始化在 main 前完成。
     * trirv_cc 没有“函数静态区”，因此把每个声明提升为一个唯一命名的 BSS 全局：
     *   __static_<函数名>_<序号>
     * 声明点不再执行初始化（初值已进全局数据），名字解析仍由块作用域 LocVar
     * 负责（可见性=块；对象=全局）。这样递归/循环/多次调用共享同一对象，
     * 且自编译时不会退化成“每次调用重新初始化的自动变量”。 */
    int STATIC_SEQ;
} SymState;
#endif /* TRV_BE_SHARED_H */
// clang-format on

/* M6 第一刀 a3（2026-12-29）：原子 RMW 的 AMO typed record 发射原语（定义在 be_cg_record_emit.c） */
int emit_amo(const char*op,int rd,int rsrc,int raddr);
