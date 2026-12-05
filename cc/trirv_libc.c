/* ============================================================
   trirv_libc.c —— TriRV 最小动态内存分配器（C 子集实现）

   设计约束：
     - tryte 编址；int/指针 = 9 tryte（1 字）；char = 1 tryte
     - 空闲链表头存本文件全局 TRI_FREE_HEAD（块字地址，0=空链表）。
       旧实现固定 META=65536；0.1.16 栈基升到 65536 后该地址落入栈帧，
       链表头被栈数据踩踏 → malloc 返回数据段地址（自举运行面根因）。
     - 块头 2 字：blk[0]=size（整块字数，含头），blk[1]=next（空闲块地址）
       数据区从 blk+2 起（字地址）
     - 空闲链表按地址升序；free 时主动与前后相邻空闲块合并

   对外 API：
     int* malloc(int n)        n = 请求 tryte 数，返回数据区字指针
     void  free(int *p)
     int*  calloc(int n,int sz) 零初始化（标准双参：n*sz 字节）
     int*  realloc(int *p,int n)
   ============================================================ */

int brk(int addr);

/* 跨调用状态：空闲链表头（BSS，0=空链表） */
int TRI_FREE_HEAD;

/* 按地址升序把 blk 插入空闲链表 */
void insert_free(int *blk) {
    int *fh; int *prev; int *cur;
    fh = &TRI_FREE_HEAD;
    prev = 0;
    cur = *fh;
    while (cur != 0 && cur < blk) {
        prev = cur;
        cur = *(cur + 1);
    }
    *(blk + 1) = cur;
    if (prev == 0) *fh = blk;
    else *(prev + 1) = blk;
}

/* 首次适配分配：优先复用空闲块，否则向 brk 扩展 */
int* malloc(int n) {
    int need; int *fh; int *prev; int *cur; int sz; int *nxt; int *rest;
    int baddr; int total;
    if (n < 0) {
        /* 2026-12-05：负长度诚实失败。尺寸算术出错（负的元素个数/字节数）传到这里，旧行为
           是 need 变负 → 首个空闲块「够大」→ 切分点落在块头之前、再向空闲链插入一个假块：
           静默破坏堆（实测 malloc(-40) 在空闲链非空时无诊断返回）。45-trit 字上乘法溢出
           不可达（对象上限 3^14、堆 5e7），这类风险的咽喉点就是这一个入口；calloc/realloc
           的负长度同样汇到此处。134 = 128+SIGABRT，与堆耗尽同一约定。 */
        write(2, "[trirv libc] malloc: negative size\n", 35);
        exit(134);
    }
    need = 2 + (n + 8) / 9;          /* 2 字头 + ceil(n/9) 数据字 */
    fh = &TRI_FREE_HEAD;
    prev = 0;
    cur = *fh;
    while (cur != 0) {
        sz = *cur;                   /* cur[0] = 块大小（字） */
        if (sz >= need) {
            nxt = *(cur + 1);        /* cur[1] = next */
            if (prev == 0) *fh = nxt;
            else *(prev + 1) = nxt;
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
        cur = *(cur + 1);
    }
    baddr = brk(0);                  /* 查询当前堆顶 */
    total = baddr + need * 9;
    if (brk(total) != total) {      /* 扩展失败 */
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
    int *blk; int *fh; int *prev; int *cur; int sz; int *nxt;
    if (p == 0) return;
    blk = p - 2;
    fh = &TRI_FREE_HEAD;
    prev = 0;
    cur = *fh;
    while (cur != 0 && cur < blk) {  /* 定位插入点：cur 是首个 > blk 的空闲块 */
        prev = cur;
        cur = *(cur + 1);
    }
    sz = *blk;
    /* 与后继合并：cur 恰好紧邻 blk 末尾 */
    if (cur != 0 && cur == blk + sz) {
        nxt = *(cur + 1);
        sz = sz + *cur;
        cur = nxt;
    }
    /* 与前驱合并：prev 末尾恰好紧邻 blk */
    if (prev != 0 && prev + *prev == blk) {
        *prev = *prev + sz;
        *(prev + 1) = cur;
    } else {
        *blk = sz;
        *(blk + 1) = cur;
        if (prev == 0) *fh = blk;
        else *(prev + 1) = blk;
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
    words = (total + 8) / 9;
    i = 0;
    while (i < words) { *(p + i) = 0; i = i + 1; }
    return p;
}

/* 调整大小：新分配 + 复制 min(old,new) + 释放旧块 */
int* realloc(int *p, int n) {
    int *np; int oldw; int words; int i;
    if (n == 0) { free(p); return 0; }   /* C 语义：realloc(p,0) 释放并返回 NULL */
    if (p == 0) return malloc(n);
    np = malloc(n);
    if (np == 0) return 0;
    oldw = *(p - 2) - 2;             /* 旧数据字数 */
    words = (n + 8) / 9;
    if (oldw > words) oldw = words;  /* 复制较小者，避免越界 */
    i = 0;
    while (i < oldw) { *(np + i) = *(p + i); i = i + 1; }
    free(p);
    return np;
}

