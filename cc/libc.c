#define __TRIRV_NO_BINARY_INT__ 1
/* ============================================================
   libc.c —— TriRV 最小动态内存分配器（C 子集实现）

   设计约束：
     - tryte 编址；int/指针 = 8 tryte（1 字）；char = 1 tryte
     - 空闲链表头存本文件全局 TRI_FREE_HEAD（块字地址，0=空链表）。
       旧实现固定 META=65536；0.1.16 栈基升到 65536 后该地址落入栈帧，
       链表头被栈数据踩踏 → malloc 返回数据段地址（自举运行面根因）。
     - 块头 2 字：blk[0]=size（整块字数，含头），blk[1]=next（空闲块地址）
       数据区从 blk+2 起（字地址）
     - 空闲链表按地址升序；free 时主动与前后相邻空闲块合并
     - 尺寸算术（2026-12-06）：n → 需求字数、堆顶推进量都经本文件自包含的溢出检查函数。
       本文件不能 #include 任何头、也不定义宏（它被若干套件整份嵌进源码直接编译）；
       guest 上 n 是有符号 40-trit 且已拒负值，其实到不了溢出——纯防御。
     - realloc 能原地就原地（2026-12-06，M2-3 第 0 步）：收缩原地切尾；扩张先吞并物理
       后继空闲块，不够且贴顶就推进 brk，都不行才搬家。
     - int 与指针同宽（都是 1 个字），但两者之间一律写显式强转（2026-12-07）：brk 的
       返回值是 int，拿它当字指针用的地方写 (int *)。

   对外 API：
     int* malloc(int n)        n = 请求 tryte 数，返回数据区字指针
     void  free(int *p)
     int*  calloc(int n,int sz) 零初始化（标准双参：n*sz 字节）
     int*  realloc(int *p,int n)
   ============================================================ */

/* 系统调用入口的原型。本文件不能 #include，三条原型与 cpp/c/port_tcc/unistd.h、stdlib.h 同一拼写：
   trirv_cc 按名字把它们编成 syscall 直连，tri-tcc 列由 syscall_shim 提供，宿主列由套件的垫片提供。
   此前 write / exit 是隐式声明，靠嵌入本文件的语料在前面替它声明（2026-12-07 补上）。 */
int brk(int addr);
int write(int fd, const void *buf, int count);
void exit(int code);

/* 无符号最大值在运行期求，不写成 (unsigned)-1 这类常量表达式：tri-tcc 的常量折叠是
   64 位二进制模型，常量表达式折出来的值落到 40-trit 目标上并不是最大值。 */
static unsigned tri_umax(void) {
    unsigned z;
    z = 0;
    return z - 1;
}

/* out = a + b；溢出返回 1（out 不动） */
static int tri_add_ovf(unsigned a, unsigned b, unsigned *out) {
    unsigned mx;
    mx = tri_umax();
    if (a > mx - b) return 1;
    *out = a + b;
    return 0;
}

/* out = a * b；溢出返回 1（out 不动） */
static int tri_mul_ovf(unsigned a, unsigned b, unsigned *out) {
    unsigned mx;
    mx = tri_umax();
    if (b != 0 && a > mx / b) return 1;
    *out = a * b;
    return 0;
}

/* out = n 向上取整到 8 的倍数（一个 40-trit 字 = 8 tryte）；放不下返回 1（out 不动） */
static int tri_align8_ovf(unsigned n, unsigned *out) {
    unsigned mx; unsigned words;
    mx = tri_umax();
    if (n > mx - 7) return 1;
    words = (n + 7) / 8;
    if (words > mx / 8) return 1;
    *out = words * 8;
    return 0;
}

/* out = 请求 n tryte 需要的整块字数（2 字头 + n 向上取整后的数据字数）；放不下返回 1 */
static int tri_need(int n, int *out) {
    unsigned bytes; unsigned words;
    if (tri_align8_ovf(n, &bytes)) return 1;
    if (tri_add_ovf(bytes / 8, 2, &words)) return 1;
    *out = words;
    return 0;
}

/* 把堆顶再推进 words 个字（每字 8 tryte），成功返回 1。
   推进之后用 brk(0) 复查，不依赖 brk() 的返回值约定。 */
static int tri_grow_top(int words) {
    int base; int newtop; unsigned add; unsigned total;
    base = brk(0);
    if (tri_mul_ovf(words, 8, &add)) return 0;
    if (tri_add_ovf(base, add, &total)) return 0;
    newtop = total;
    if (newtop < 0) return 0;
    brk(newtop);
    return brk(0) == newtop;
}

/* 跨调用状态：空闲链表头（BSS，0=空链表）。块头的 next 槽（第 1 个字）与它存的都是字地址，
   一律按指针类型读写（2026-12-07）：此前 next 槽与表头都是 int，沿链走、摘链、挂链每一步都是
   一次 int 与指针的直接赋值。 */
int *TRI_FREE_HEAD;

/* 按地址升序把 blk 插入空闲链表 */
void insert_free(int *blk) {
    int **fh; int *prev; int *cur;
    fh = &TRI_FREE_HEAD;
    prev = 0;
    cur = *fh;
    while (cur != 0 && cur < blk) {
        prev = cur;
        cur = *((int **)cur + 1);
    }
    *((int **)blk + 1) = cur;
    if (prev == 0) *fh = blk;
    else *((int **)prev + 1) = blk;
}

/* 首次适配分配：优先复用空闲块，否则向 brk 扩展 */
int* malloc(int n) {
    int need; int **fh; int *prev; int *cur; int sz; int *nxt; int *rest;
    int *baddr;
        if (n < 0) {
        /* 2026-12-05：负长度诚实失败。尺寸算术出错（负的元素个数/字节数）传到这里，旧行为
           是 need 变负 → 首个空闲块「够大」→ 切分点落在块头之前、再向空闲链插入一个假块：
           静默破坏堆（实测 malloc(-40) 在空闲链非空时无诊断返回）。40-trit 字上乘法溢出
           不可达（对象上限 3^14、堆 5e7），这类风险的咽喉点就是这一个入口；calloc/realloc
           的负长度同样汇到此处。134 = 128+SIGABRT，与堆耗尽同一约定。 */
        write(2, "[trirv libc] malloc: negative size\n", 35);
        exit(134);
    }
    if (tri_need(n, &need)) return 0;  /* 2 字头 + ceil(n/9) 数据字；溢出只可能在 n 贴近无符号上界时 */
    fh = &TRI_FREE_HEAD;
    prev = 0;
    cur = *fh;
    while (cur != 0) {
        sz = *cur;                   /* cur[0] = 块大小（字） */
        if (sz >= need) {
            nxt = *((int **)cur + 1);        /* cur[1] = next */
            if (prev == 0) *fh = nxt;
            else *((int **)prev + 1) = nxt;
            if (sz - need >= 3) {    /* 剩余够放一个最小块则切分 */
                rest = cur + need;
                *cur = need;          /* 0.1.20：切分后分配块头必须改成 need。
                                       * 旧实现保留整块 sz，free 时按 sz 合并会
                                       * 跨过 rest 空闲块 → 链表重叠/成环。 */
                *rest = sz - need;
                *(rest + 1) = 0;
                insert_free(rest);
            }
            return cur + 2;          /* 数据区 = 块头 + 2 字 */
        }
        prev = cur;
        cur = *((int **)cur + 1);
    }
    baddr = (int *)brk(0);           /* 查询当前堆顶（brk 的返回值是 int，转成字指针要写显式强转） */
    if (!tri_grow_top(need)) {       /* 扩展失败 */
        /* 2026-12-05：堆耗尽诚实失败。旧行为返回 0，而调用方（编译器）普遍
           不检查——NULL 写会砸穿零页/全局/栈底，表现为静默损坏（L3 stage2
           实测：main 栈帧被毁后 VM 以 exit 0 停机且无产物）。134 = 128+SIGABRT。
           write/exit 在两列编译器里都是 syscall 直连（tri-tcc 经 syscall_shim）。 */
        write(2, "[trirv libc] out of memory\n", 27);
        exit(134);
    }
    cur = baddr;
    *cur = need;
    *(cur + 1) = 0;
    return cur + 2;
}

/* 释放并与相邻空闲块合并 */
void free(int *p) {
    int *blk; int **fh; int *prev; int *cur; int sz; int *nxt;
    if (p == 0) return;
    blk = p - 2;
    fh = &TRI_FREE_HEAD;
    prev = 0;
    cur = *fh;
    while (cur != 0 && cur < blk) {  /* 定位插入点：cur 是首个 > blk 的空闲块 */
        prev = cur;
        cur = *((int **)cur + 1);
    }
    sz = *blk;
    /* 与后继合并：cur 恰好紧邻 blk 末尾 */
    if (cur != 0 && cur == blk + sz) {
        nxt = *((int **)cur + 1);
        sz = sz + *cur;
        cur = nxt;
    }
    /* 与前驱合并：prev 末尾恰好紧邻 blk */
    if (prev != 0 && prev + *prev == blk) {
        *prev = *prev + sz;
        *((int **)prev + 1) = cur;
    } else {
        *blk = sz;
        *((int **)blk + 1) = cur;
        if (prev == 0) *fh = blk;
        else *((int **)prev + 1) = blk;
    }
}

/* cpp 前端 new/delete 的稳定 ABI 入口：避免生成的 C 直接声明
 * malloc(int)/free(int*) 与 tri-tcc 内建 malloc(size_t) 冲突。 */
void *__tri_new(int sz) { return (void *)malloc(sz); }
void __tri_delete(void *p) { free((int *)p); }

/* 零初始化分配（标准 C 双参数面：cpp 前端自举依赖） */
int* calloc(int n, int sz) {
    int *p; int words; int i; int total;
    total = n * sz;
    p = malloc(total);
    if (p == 0) return 0;
    words = (total + 7) / 8;
    i = 0;
    while (i < words) { *(p + i) = 0; i = i + 1; }
    return p;
}

/* 调整大小。旧实现无条件「新分配 + 复制 min(old,new) + 释放旧块」，连收缩也搬家：任何
   「翻倍增长的大数组」每扩一次都在堆顶新开一份、旧块变成下方的洞。现在能原地就原地：
     收缩：原地，切下的尾部（够一个最小块才切）交还空闲表，由 free 负责与后继合并；
     扩张：先吞并物理后继空闲块；不够且后继贴顶（或本块贴顶）就推进 brk；都不行才搬家。
   判定顺序是负长度 → 空指针 → 零长度，所以 realloc(0, 0) 与 malloc(0) 同义。 */
int* realloc(int *p, int n) {
    int *blk; int *np; int **fh; int *prev; int *cur; int *top; int *rest;
    int osz; int need; int have; int copy; int i;
    if (n < 0) return malloc(n);        /* 沿用 malloc 的负长度诊断（exit 134），走不到返回 */
    if (p == 0) return malloc(n);
    if (n == 0) { free(p); return 0; }  /* C 语义：realloc(p,0) 释放并返回 NULL */
    if (tri_need(n, &need)) return 0;
    blk = p - 2;
    osz = *blk;                         /* 旧整块字数，含头 */
    if (need <= osz) {                  /* 收缩：原地 */
        if (osz - need >= 3) { *blk = need; rest = blk + need; *rest = osz - need; *(rest + 1) = 0; free(rest + 2); }
        return p;
    }
    top = (int *)brk(0);
    fh = &TRI_FREE_HEAD;
    prev = 0;
    cur = *fh;                          /* 空闲表按地址升序：循环结束时 cur 是首个不在 blk 之下的空闲块 */
    while (cur != 0 && cur < blk) { prev = cur; cur = *((int **)cur + 1); }
    if (cur == blk + osz) {             /* 物理后继是空闲块：并入 */
        have = osz + *cur;
        if (have < need && cur + *cur == top && tri_grow_top(need - have)) have = need;
        if (have >= need) {
            if (prev == 0) *fh = *((int **)cur + 1); else *((int **)prev + 1) = *((int **)cur + 1);   /* 摘链 */
            if (have - need >= 3) {          /* 余量够一个最小块才切回去；不够就整块都归它，块头写合并后的字数 */
                *blk = need; rest = blk + need; *rest = have - need; *(rest + 1) = 0; free(rest + 2);
            } else *blk = have;
            return p;
        }
    } else if (blk + osz == top) {      /* 块尾紧贴堆顶：直接推进 brk */
        if (tri_grow_top(need - osz)) { *blk = need; return p; }
    }
    np = malloc(n);                     /* 都不行：搬家 */
    if (np == 0) return 0;
    copy = osz - 2;                     /* 旧数据字数 */
    if (copy > need - 2) copy = need - 2;
    i = 0;
    while (i < copy) { *(np + i) = *(p + i); i = i + 1; }
    free(p);
    return np;
}
