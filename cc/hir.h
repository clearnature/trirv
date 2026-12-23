#ifndef TRIRV_HIR_H
#define TRIRV_HIR_H

/* Typed-HIR——前端与后端之间的类型化契约（v1；2026-12-14 用户批准草案，未实现）。
 *
 * 状态：契约文件。没有编译单元包含本文件，下面每个函数都没有实现。
 * 它是 M3 线与 M4 线共同的底座，必须保持稳定：修改只经「已受理的 RFC + M3 侧提交」
 * （docs/rfc/README.md）。节点清单、类型规则、校验规则与现状对照见 docs/arch/typed-hir.md；
 * 两线并行的纪律见 docs/M3-M4-PARALLEL.md；代码风格见 docs/CODING-STYLE.md。
 *
 * 术语：本文件的 Typed-HIR 就是并行讨论里说的 Lowered-IR，是蓝图 §2.1 的第 3 层。
 *
 * 三条设计约束（docs/TRIRV-PLATFORM-AND-BOOTSTRAP.md §3）：
 *   1. 栈式路线。临时值按编译期深度占用 TPOOL，帧槽给取址对象、聚合体、跨调用保存。
 *    这里没有 SSA、没有寄存器分配、没有数据流分析，也不建基本块 CFG。
 *   2. 自举子集。本文件要能被 trirv_cc 自己编译：纯 ISO C，不用变长数组，不用二元 & | ^，
 *    不依赖自举链接单元之外的符号。
 *   3. 后端只读类型。每个产生值的节点带 Type*；后端按节点种类与 ty 选指令，
 *    不从语法树推类型，也不补隐式转换——到这里，转换已经是显式节点。
 *
 * 控制流分两层：前端面对结构化语句（IF / LOOP / SWITCH），控制流降级把这一层改写成
 * 标签与跳转，后端只见后者。降级实现只有一份，C 与 C++ 两个前端共用。
 *
 * 粒度：一个函数一份 IR。建完即校验，校验后交给后端，后端发完即可释放。
 */

#include "type.h"

/* 装得下一个目标字（45 trit）的整数。宿主与目标编同一份源码：
 * 不用宿主专有的 128 位扩展类型（实现标准锁红线③：编译器源码里在册的两行只减不增），
 * 也不用目标宏。表示与字面量内核的 TrvDlOut.hi / lo 同一种：绝对值 = hi × 2^64 + lo，
 * 符号单列。只做无符号的乘、除、取模，不做移位与按位运算。
 * 目标上一个字（45 trit）总是落在 lo 里，hi 为 0。 */
typedef struct {
    int neg; /* 1 = 负数；非负与 TF45 raw 恒为 0 */
    unsigned long long hi; /* 绝对值的高半：宿主 64 位；目标 2 个字 */
    unsigned long long lo; /* 绝对值的低半 */
} HirWord;

/* ---- 值节点种类（15 种） ---- */
typedef enum {
    H_NONE = 0,
    H_CONST, /* 常量：整数、TF45 raw、空指针。w 存值 */
    H_SYM, /* 符号地址：全局对象、函数、字符串字面量。symref 存名字与非负加数 */
    H_FRAME, /* 帧槽地址：形参、局部对象、编译器缓冲。slot 存槽号 */
    H_LOCAL, /* 局部对象的值：slot 是编译器局部表下标（寄存器常驻或帧槽，由发射器决定） */
    H_ADD, /* a + b。ty 是指针时，b 已换算成 tryte 偏移 */
    H_SUB, /* a - b。同上 */
    H_LOAD, /* 取值：*a。a 是指针，结果类型是 ty，宽度由 ty 决定；volatile 记在 quals */
    H_INDEX, /* 数组元素地址：a 基址（指针），b 下标（整数），ty 是指向元素类型的指针 */
    H_MEMBER, /* 成员地址：a 基址（指向聚合体的指针），ty 是指向成员类型的指针，u.slot 是字节偏移 */
    H_BIN, /* 整数二元：sub 取 HirBinOp；私有编码 sub=-1 三目 / -2 rwcopy / -3 值位置复合赋值 +
             * （CADD）/ -4 值位置复合赋值 -（CSUB）/ -5 按位与 TAND / -6 按位或 TOR /
             * -7 值位置普通赋值（a=左值地址节点、b=右值、ty=左值类型）/ -105..-112 复合赋值
             * *= /= %%= &= |= ^= <<= >>=（发射器 hr_compound_bin_sub 还原 bin.sub）：
             * a=左值地址节点（变量左值 = LOCAL 值节点 / SYM 地址节点，u.slot=0；非平凡左值 =
             * 地址表达式，u.slot=__cmpd 槽 1 基）、b=右操作数、ty=左值对象类型（两个生产者同契约：
             * 解引用左值也是对象类型，不是指针）；发射器 hr_emit_compound_raw = 旧路径 eval_store
             * 的决策树镜像。注意 H_OP_AND / H_OP_OR 在 C 前端与 X1 文本（AND/OR）里是逻辑 && / ||
             * 短路；按位 & / | 用 -5 / -6。
             * 常规整数运算 a、b 同为整数，符号性读 ty */
    H_UN, /* 整数一元：负、按位取反、逻辑非。sub 取 HirBinOp，b 不用 */
    H_FBIN, /* 浮点二元：sub 取 HirBinOp。a、b 同为浮点 */
    H_FUN, /* 浮点一元：取负。sub = H_OP_NEG */
    H_ICMP, /* 整数或指针比较：sub 取 HirCmpOp，结果恒为 int */
    H_FCMP, /* 浮点比较：sub 取 HirCmpOp，结果恒为 int */
    H_CONV, /* 显式转换：sub 取 HirConv，结果类型是 ty */
    H_CALL, /* 调用：call 指向 HirCall，结果类型是 ty；返回 void 时结果不使用 */
    H_VAARG, /* va_arg：a 是 va_list 的地址，结果类型是 ty */
    /* RFC-M4-03（2026-12-19）：值位置 ++/--。a = 左值地址（H_LOCAL/H_SYM/H_MEMBER，
     * 与 H_S_EVAL 的左值形态一致）；sub = 1 前置 / 2 后置（复用 H_S_EVAL 编码）；
     * u.slot = ±1 步长；结果 = 后置取旧值 / 前置取新值；副作用 = 左值写回；
     * ty = 左值对象类型。值-副作用复合是 H_S_EVAL 语句流表达不了的形态
     * （T0c-2 片 1 实测差 7 字节的裁决证据）。节点表 41 种。 */
    H_INCDEC
} HirOp;

typedef enum {
    H_OP_NEG,
    H_OP_NOT,
    H_OP_LNOT, /* 一元 */
    H_OP_ADD,
    H_OP_SUB,
    H_OP_MUL,
    H_OP_DIV,
    H_OP_MOD, /* 算术 */
    H_OP_AND,
    H_OP_OR,
    H_OP_XOR,
    H_OP_SHL,
    H_OP_SHR /* 位运算与移位 */
} HirBinOp;

typedef enum { H_CMP_EQ,
    H_CMP_NE,
    H_CMP_LT,
    H_CMP_LE,
    H_CMP_GT,
    H_CMP_GE } HirCmpOp;

/* 显式转换的种类。哪一种合法由 hir_conv_classify 一处判定；运行期发射、常量折叠、
 * 静态初值三条路径对同一种类必须给出同一个值。 */
typedef enum {
    H_CONV_ILLEGAL = -1, /* 这对源类型与目标类型在该上下文里不合法 */
    H_CONV_NONE = 0, /* 表示相同，只换类型：字内整数之间、float 与 double 之间、指针之间 */
    H_CONV_EXT, /* 加宽：char、short、_BitInt 到 int */
    H_CONV_TRUNC, /* 收窄：int 到 char、short、_BitInt；宽整数到窄整数 */
    H_CONV_I2F, /* 整数到浮点 */
    H_CONV_F2I, /* 浮点到整数，向零截断 */
    H_CONV_TRUTH, /* 标量到 _Bool：整数与指针按非零，浮点按不等于 +0.0，复数按两个分量 */
    H_CONV_PTRINT /* 整数与指针之间，只许显式强转，同宽搬运 */
} HirConv;

/* 转换发生在哪种上下文里。合法性因上下文而异：同样一对源类型与目标类型，在强转里合法，
 * 在别的上下文里可能要报警或拒绝。怎么判集中在 hir_conv_classify 一处。 */
typedef enum {
    H_CTX_CAST, /* 显式强转 */
    H_CTX_INIT, /* 声明初始化 */
    H_CTX_ASSIGN, /* 赋值 */
    H_CTX_COMPOUND, /* 复合赋值 */
    H_CTX_RETURN, /* return */
    H_CTX_ARG, /* 调用实参 */
    H_CTX_TERNARY_ARM, /* 条件表达式的臂 */
    H_CTX_COND, /* 条件上下文的真值 */
    H_CTX_STATIC /* 静态存储期初值与常量表达式 */
} HirConvCtx;

/* H_SYM 的符号名与加数要同时存在（union 放不下两样），单独一个池内对象。 */
typedef struct HirSym {
    const char *name;
    HirWord addend;
} HirSym;

typedef struct HirNode HirNode;

typedef struct HirCall {
    Type *fty; /* 被调函数类型。签名未知的间接调用为 NULL，实参按变参规则布置 */
    HirNode *sret_buf; /* 返回聚合体时，调用方帧内缓冲的地址（H_FRAME）；否则 NULL */
    int nargs;
    HirNode **args; /* 已按形参类型转换过的实参 */
} HirCall;

struct HirNode {
    int op; /* 值节点取 HirOp；语句取 HirStmtOp */
    int sub; /* 值节点：HirBinOp / HirCmpOp / HirConv；语句：HirLoopKind 或 0 */
    unsigned quals; /* H_LOAD 的限定（TQ_*）；其余为 0 */
    Type *ty; /* 值类型。语句节点为 NULL */
    HirNode *a;
    HirNode *b;
    HirNode *c;
    union {
        HirWord w; /* H_CONST 的值；H_SYM 的加数 */
        const char *sym; /* H_S_GOTO、H_S_TAG 的名字 */
        HirSym *symref; /* H_SYM：名字 + 加数 */
        int slot; /* H_FRAME、H_S_ALLOCA 的槽号 */
        int label; /* H_S_LABEL、H_S_JUMP、H_S_BRANCH 的标签号 */
        HirCall *call; /* H_CALL */
    } u;
};

/* ---- 语句种类（21 种）。op 字段与值节点共用，所以从 H_STMT_BASE 起编号 ---- */
enum { H_STMT_BASE = 64 };

typedef enum { H_LOOP_WHILE,
    H_LOOP_DO_WHILE } HirLoopKind; /* 先判条件 / 后判条件 */

typedef enum {
    /* 结构化语句（8 种）：前端面对的形态 */
    H_S_SEQ = H_STMT_BASE, /* 语句链：a 是本条语句，b 是下一条（不用数组，发完一条放一条） */
    H_S_IF, /* a 条件（整数），b 则分支，c 否分支（可空） */
    H_S_LOOP, /* a 条件（整数；可空表示无限循环），b 循环体；sub 取 HirLoopKind */
    H_S_SWITCH, /* a 控制表达式（整数），b 语句链（内含 H_S_CASE / H_S_DEFAULT） */
    H_S_CASE, /* switch 体内：a 常量，b 其后的语句链 */
    H_S_DEFAULT, /* switch 体内：b 其后的语句链 */
    H_S_BREAK, /* 跳出最内层循环或 switch */
    H_S_CONTINUE, /* 进入最内层循环的下一轮 */
    /* C 的具名跳转（2 种） */
    H_S_GOTO, /* 跳到具名标签：u.sym */
    H_S_TAG, /* 具名标签：u.sym；b 其后的语句链 */
    /* 叶语句（8 种） */
    H_S_RETURN, /* a 已转换成返回类型；返回 void 时 a 为 NULL */
    H_S_STORE, /* a 是地址，b 已转换成 ty 类型的值 */
    H_S_EVAL, /* 求值弃值：a（调用一类的副作用） */
    H_S_COPY, /* 聚合体整块拷贝：a 目的地址，b 源地址，字节数由 ty 决定 */
    H_S_VASTART, /* a 是 va_list 的地址，b 是最后一个具名形参的地址 */
    H_S_VAEND, /* a 是 va_list 的地址 */
    H_S_ALLOCA, /* 变长数组：按 a 个 tryte 抬高 sp，结果槽号在 u.slot；退出统一经 s0 恢复 */
    H_S_INTRIN, /* ECALL / FENCE / EBREAK：sub 区分，a、b、c 是整数实参 */
    /* 控制流降级之后才出现的三种；后端只见这三种控制转移 */
    H_S_LABEL, /* u.label */
    H_S_JUMP, /* 无条件跳转：u.label */
    H_S_BRANCH /* 条件跳转：a 是整数条件，非零转 u.label，否则落到下一条 */
} HirStmtOp;

/* ---- 帧槽 ---- */
typedef enum {
    H_SLOT_PARAM, /* 形参 */
    H_SLOT_LOCAL, /* 自动存储期的局部对象 */
    H_SLOT_SRET, /* 聚合体返回值的隐藏缓冲 */
    H_SLOT_SPILL, /* 浮点搬运槽：F 寄存器与通用寄存器之间，一个字宽 */
    H_SLOT_ARGSAVE, /* 嵌套调用的实参暂存块 */
    H_SLOT_VLA /* 变长数组 */
} HirSlotKind;

typedef struct {
    Type *ty; /* 槽里对象的类型；H_SLOT_SPILL 为一个字宽的搬运位，ty 是浮点 */
    int kind; /* HirSlotKind */
    int align; /* 对齐（tryte）；0 = 取类型的自然对齐 */
} HirSlot;

typedef struct {
    const char *name;
    Type *fty; /* 函数类型 */
    int is_static; /* 文件内链接 */
    int nslots;
    HirSlot *slots; /* 帧槽表：下标即 H_FRAME 的槽号 */
    HirNode *body; /* H_S_SEQ 链 */
} HirFunction;

/* ---- 对象与静态初值 ---- */
typedef struct {
    long offset; /* 对象内偏移（tryte） */
    Type *ty; /* 叶子的目标类型 */
    HirWord w; /* 常量值：整数或 TF45 raw */
    const char *sym; /* 地址初值的符号名，w 作加数；常量叶子为 NULL */
} HirInit;

typedef struct {
    const char *name;
    Type *ty;
    int is_static; /* 文件内链接 */
    int is_extern; /* 只有声明 */
    int ninit;
    HirInit *init; /* 叶子清单，由转换判据的常量路径求得 */
} HirObject;

typedef struct {
    HirFunction **fns;
    int nfns;
    HirObject **objs;
    int nobjs;
} HirModule;

/* ---- 构造、判据、校验（均未实现） ---- */
typedef struct HirCtx HirCtx;
typedef struct HirDiag HirDiag;

HirCtx *hir_ctx_new(TypeCtx *types);
void hir_ctx_free(HirCtx *hc);

HirNode *hir_const(HirCtx *hc, Type *ty, HirWord w);
HirNode *hir_sym(HirCtx *hc, const char *name, HirWord addend);
HirNode *hir_frame(HirCtx *hc, int slot);
HirNode *hir_bin(HirCtx *hc, int op, HirNode *a, HirNode *b); /* 调用前两操作数须已对齐 */
HirNode *hir_un(HirCtx *hc, int op, HirNode *a); /* 一元：H_OP_NEG / H_OP_NOT / H_OP_LNOT */
HirNode *hir_fbin(HirCtx *hc, int op, HirNode *a, HirNode *b);
HirNode *hir_cmp(HirCtx *hc, int is_float, int op, HirNode *a, HirNode *b);
HirNode *hir_conv(HirCtx *hc, int conv, Type *to, HirNode *a);
HirNode *hir_load(HirCtx *hc, Type *obj_ty, unsigned quals, HirNode *addr);
HirNode *hir_call(HirCtx *hc, Type *fty, HirNode *callee, HirNode *sret_buf, HirNode **args, int nargs);
HirNode *hir_stmt(HirCtx *hc, int op, HirNode *a, HirNode *b, HirNode *c);

int hir_slot_new(HirFunction *fn, Type *ty, int kind, int align);

/* 转换判据的唯一入口：源类型到目标类型在给定上下文下合法时返回 HirConv，不合法返回
 * H_CONV_ILLEGAL。语义层判拒、常量折叠、静态初值、IR 构造都调它，别处不许另写一份。 */
int hir_conv_classify(Type *from, Type *to, int ctx);

/* 类型关口：良型返回 0；有违规返回违规条数，诊断经回调写出；层未实现返回 -1。 */
typedef void (*HirDiagSink)(void *sink, const char *msg);
void hir_diag_init(HirDiag *dg, HirDiagSink emit, void *sink);
int hir_verify(const HirFunction *fn, HirDiag *dg);

/* 构造层自检（TRV_HIR_SELFTEST=1 时 main 调用）：0 = 通过。 */
int hir_selftest(void);

/* ---- X1 HIR 1 模块文本契约（RFC-M4-02；生产者 cpp/c/cpp_ir_emit.c，消费者 cc/cc.c hirl_boot）----
 * tricpp 经 TRV_CPP_IR=1 写出 .hir，trirv_cc --hir 装载；文本只描述本页的节点与类型，
 * 不新增节点/枚举/构造器符号。行格式（空白分隔）：
 *   HIR 1
 *   STRUCT <tag> <is_union> <nfields> <fname>:<tytok>:<offset> ...
 *   STR <len> <hex>                       （len 含结尾 NUL；按 C 文本路径 STRSEG 顺序发）
 *   GLOB <name> <tytok> <size> <align> <hex>
 *   FUNC <name> <rettytok> <nparams> <variadic> <static>
 *   PARAM <i> <name>
 *   SLOT <i> <param|local> <tytok> <align> <name>
 *   NODE <id> <op> <sub> <tytok|-> <slot|-> <val> <a> <b> <c> [<name|-> [<nargs> <arg0> ...]]
 *   ROOT <id>
 *   ENDFUNC
 *   END
 * 类型 token 可递归：void/int/char/schar/uchar/bool/ptr（=int*，兼容 T0a）/ptr(<ty>)/
 * const(<ty>)/struct(<tag>)/union(<tag>)/array(<n>,<ty>)。op 名与 hir.c 节点同名
 * （CONT 即 H_S_CONTINUE）。sub token：- = 0；BIN 取 ADD/SUB/MUL/DIV/REM/AND/OR；
 * ICMP 取 EQ/NE/LT/LE/GT/GE；UN 取 NEG/NOT/LNOT；CONV 取 NONE/EXT/TRUNC/I2F/F2I/TRUTH/
 * PTRINT；LOOP 取 WHILE/DO；其余为整数（0/1/2/-1/-2）。val 是带符号 64 位十进制
 * （CONST 的值、H_SYM 的加数；HirWord 符号单列，装载时拆符号位）；slot 不适用时写 -1。
 * 私有编码唯一权威表：docs/arch/hir-private-conventions.md（冻结值/生产者/消费者/边界/断言）。
 * 私有编码（与 C 前端 hir_tree_lower 一致，仅借用既有字段/枚举，不扩节点）：
 *   H_S_STORE.sub=1   地址来自解引用值（否则按局部/全局/成员地址分支）
 *   H_S_STORE.sub=2   C 前端本地初始化：直落绝对帧偏移标量存（u.slot=偏移，ty=元素类型）
 *   H_S_STORE.sub=3   C 前端本地初始化：整对象逐 byte 清零（a=H_FRAME）
 *   H_S_STORE.sub=4   C 前端本地初始化：char 数组字符串拷入（b=H_SYM 串，ty=数组，u.slot=偏移，quals=串长）
 *   H_S_STORE.sub=5   C 前端本地初始化：聚合体整块拷贝到帧偏移（u.slot=偏移，ty=聚合类型）
 *   H_S_STORE.c 非空  声明初始化标记（赋值语句为 NULL；非空值取局部节点）
 *   H_S_EVAL.sub=1/2  语句位置前置/后置 ++--；u.slot=±1 步长（弃值求值 sub=0、slot=-1）
 *   H_CONST.sub=-1    sizeof 折叠（发射器不走常量缓存快路径）
 *   H_BIN.sub=-1      三目（a=cond,b=then,c=els）；H_BIN.sub=-2 = rwcopy 包装（&*p：只带 a，
 *                     b/c 缺省；W3.3 装载器与 T1 校验器已按单子节点规则放行）
 *   H_CALL.sub=1      间接调用；u.call.args 已按形参类型转换
 *   H_CALL 直接调用的 callee 是 H_SYM；H_SYM 的 ty 写所指对象的指针类型（T1 要求值节点
 *   有类型；C 前端降低时留空、发射只看名字）：函数符号 ptr(void)、对象符号 ptr(对象类型)、
 *   串符号 ptr(char)。
 * 槽顺序 = params（0..nparams-1）→ 提升的 RAII 声明 → 普通局部声明（与 C 前端
 * collect_decls 的 LOC 序一致）；SLOT 的 align 为自然对齐（tryte）。NODE 必须后序
 * （子节点 id < 自身 id）；FUNC 记录的顺序就是输出顺序（C 前端的生成序不等于输出序：
 * 引用后定义的函数会被推迟生成，但仍按 SYM.FNS 下标输出）；HirFunction.fty 在文本里不带，装载校验按 fty=NULL
 * （与 C 前端 hr_build_slots 同口径，T9 的 return 兼容检查由生成侧隐式转换规则承担）。
 * 操作数对齐（R5，V1：表示相同的转换一律落显式节点）：BIN（算术、&&、||）与 ICMP 两侧里
 * char 系/_Bool 的非常量操作数各包一层 CONV EXT int（两前端同口径：C 前端 hr_lower 的
 * hr_align_operands、X1 生产者的 ir_wrap_narrow）；三目与一元不对齐。
 * GLOB.hex 为该对象最终数据字节；STR 字节由消费者在 assign_glob_addrs 之后按文本
 * 顺序追加到 STRSEG（全局先、函数后，与 strings_layout 同序）；H_SYM 里的串符号名
 * 写作 __strh_<模块内下标>，消费端解析时加导入串偏移 HIR_STR_BASE。
 * 装载侧一律拒收（rc!=0、不写产物）：截断 / 缺 ROOT；ROOT 越界或指向值节点；NODE 的子节点与
 * 实参越界、前向或自引用；NODE 表里有从 ROOT 不可达的节点（多建的节点不进产物，却会混进计数、
 * 掩盖两轨 HIR 不同形）；MEMBER 的基址不是指向完整 struct/union 的指针、偏移处没有字段或
 * 字段类型与 ty 不符；STRUCT 的字段不是完整对象类型（void、未完成的结构体）、偏移与自然布局
 * 不符、字段重名；SLOT/FUNC 的类型不完整（聚合体按 complete 标志判：空结构体的对象是合法的槽；
 * 不以 type_size≠0 代替——T0b-2 全语料扫描抓到模板特化出的空类被误拒）、SLOT 欠对齐；形参重名、
 * FUNC/GLOB 重名、NODE/PARAM 序号错位；RETURN 与返回类型不自洽（void 函数带回值 / 非 void 函数不带值）；
 * 语句节点的结构与私有编码的取值域（cc/cc.c hirl_shape_ok；hir_verify 只管类型）：IF / LOOP /
 * SWITCH / STORE 缺子节点，CASE 的常量位不是 CONST，DEFAULT 带常量，BREAK / CONT / RETURN
 * 带多余子节点，LOOP 的 sub 不是 WHILE / DO，STORE 的 sub 不是 0 / 1，EVAL 的 sub 不在
 * {0,1,2} 或步长不在 {-1,+1}——越域的编码以前被静默接受（EVAL sub=3、DEFAULT 带常量都能
 * 编出产物；T0b-2 的畸形负例抓到）。 */

#endif /* TRIRV_HIR_H */
