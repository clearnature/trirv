#!/usr/bin/env python3
"""只读堆账探针：分阶段 brk / 表计数 / 最大空闲块，以及每一次大分配请求的悬崖读数。

编译一份 cc.c（默认当前 cc/cc.c），插桩后在 VM 里编译 --input（默认同一份源码）。两类输出：
  [PH] <phase> line=… brk=… fn=… … seg=live/peak maxhole=… freesum=…
      各阶段（parse / lower / concat / preasm / postasm / release / prewrite / end）的堆顶、
      表计数、空闲链表最大块与总和（tryte）。
  [PH] BIG kind=m|r|c file=… line=… req=… need=… maxhole=… grew=…
      单次 malloc / realloc / calloc 请求 ≥ 阈值（默认 64KB）：请求大小 vs 当时最大空闲块，
      以及这次请求是否把 brk 顶高（首次适配失败事件）。

G-ALLOC-CLIFF 的读法：grew>0 且 req 大 = 悬崖事件；maxhole − need 越小，下一次越界的余量越小。
guest 分配器是地址升序首次适配，maxhole ≥ need 时必有块可用，所以 grew=1 等价于 maxhole < need。

不写任何仓库源码；临时文件在 tmp/ 下。
用法：python3 tools/heap_phase_probe.py [--input FILE] [--big N] [--raw] [--steps N] [--src-root DIR] [--tag NAME]
  --src-root DIR  被测源码树根（默认仓库根）：插桩并编成 guest 产物的是这棵树的 cc/cc.c，--input 的默认值也是它。
                  变体树须在仓库内（规则：不在仓库外写文件、路径不带 ../）；草稿落在它自己的 tmp/ 下。
  --tag NAME      草稿目录后缀：tmp/heap_phase_<NAME>，多个变体并行时互不干扰。
"""
import argparse
import os
import re
import shutil
import subprocess
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "tests"))
import _bootstrap  # noqa: E402
from _build_cache import build_host_cc, unity_deps, dep_relpath  # noqa: E402

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
LIBS = (("libc", "cc/libc.c", []), ("musl", "cc/musl.c", []),
        ("rt", "cpp/c/port/port_rt.c", ["-I", "cpp/c/port"]))
TOP = "#include <stdarg.h>\n"
# 插在 <stdarg.h> 之后、各 unity 单元之前：malloc/calloc/realloc 在此之后的所有调用点都走包装。
# 包装只在请求 ≥ 阈值时才取 brk(0) 与空闲链表，小请求零额外成本；guest stdio 不分配，
# 这几行 fprintf 不扰动空闲链表。
WRAP = r'''
/* [PH] 只读探针（scratch 副本专用）：大请求记录 + 空闲链表概况 */
int brk(int addr);
extern int *TRI_FREE_HEAD;
static long long ph_maxhole(void){int *c=TRI_FREE_HEAD;long long mx=0;
    while(c){if(*c>mx)mx=*c;c=*((int**)c+1);}return mx*9;}
static long long ph_freesum(void){int *c=TRI_FREE_HEAD;long long s=0;
    while(c){s+=*c;c=*((int**)c+1);}return s*9;}
static int PH_BIG=__BIG__;
static long long ph_need(long long n){return ((n+8)/9+2)*9;}   /* 2 字头 + ceil(n/9)，同 tri_need */
static void *ph_malloc_w(int n,int ln,const char*fl){
    long long mh,fs;int b0,b1;void*p;
    if(n<PH_BIG) return malloc(n);
    mh=ph_maxhole();fs=ph_freesum();b0=brk(0);
    p=malloc(n);
    b1=brk(0);
    fprintf(stderr,"[PH] BIG kind=m file=%s line=%d req=%d need=%lld maxhole=%lld freesum=%lld grew=%d\n",
            fl,ln,n,ph_need(n),mh,fs,b1-b0);
    return p;
}
static void *ph_calloc_w(int a,int b,int ln,const char*fl){
    long long mh,fs,n;int b0,b1;void*p;
    n=(long long)a*(long long)b;
    if(n<PH_BIG) return calloc(a,b);
    mh=ph_maxhole();fs=ph_freesum();b0=brk(0);
    p=calloc(a,b);
    b1=brk(0);
    fprintf(stderr,"[PH] BIG kind=c file=%s line=%d req=%lld need=%lld maxhole=%lld freesum=%lld grew=%d\n",
            fl,ln,n,ph_need(n),mh,fs,b1-b0);
    return p;
}
static void *ph_realloc_w(void*q,int n,int ln,const char*fl){
    long long mh,fs;int b0,b1;void*p;
    if(n<PH_BIG) return realloc(q,n);
    mh=ph_maxhole();fs=ph_freesum();b0=brk(0);
    p=realloc(q,n);
    b1=brk(0);
    fprintf(stderr,"[PH] BIG kind=r file=%s line=%d req=%d need=%lld maxhole=%lld freesum=%lld grew=%d\n",
            fl,ln,n,ph_need(n),mh,fs,b1-b0);
    return p;
}
#define malloc(n) ph_malloc_w((int)(n),__LINE__,__FILE__)
#define calloc(a,b) ph_calloc_w((int)(a),(int)(b),__LINE__,__FILE__)
#define realloc(q,n) ph_realloc_w((void*)(q),(int)(n),__LINE__,__FILE__)
'''
ANCHORS = [
    ("base", "int main(int argc,char**argv){\n", "after"),
    ("parse", "        parse_program();\n", "after"),
    ("lower", "    for(int i=0;i<SYM.NGLOB;i++) SYM.GLOBS[i].init=NULL;\n", "after"),
    ("concat", "    rec_concat_blocks();                 /* M3-04：块按序拼成扁平 RECF（消费端不变） */\n", "after"),
    ("preasm", "        prog=assemble_all(&n);\n", "before"),
    ("postasm", "        prog=assemble_all(&n);\n", "after"),
    ("release", "        if(prog) cg_out_release();   /* 映像已生成：行池与 OUT 让位给 write_trv2 的 w/off/stream */\n", "after"),
    ("prewrite", "        int rc=write_trv2(argv[2],prog,n);\n", "before"),
    ("end", "        int rc=write_trv2(argv[2],prog,n);\n", "after"),
]
CNT = ('fprintf(stderr,"[PH] __NAME__ line=%d brk=%d fn=%d glob=%d str=%d rec=%d blk=%d ext=%d/%d'
       ' seg=%d/%d recf=%d/%d/%d pg=%d lab=%d/%d/%d/%d lh=%d/%d/%d/%d atom=%d/%d/%d raw=%d/%d'
       ' lblseq=%d/%d sym=%d/%d/%d/%d occ=%d/%d maxhole=%lld freesum=%lld\\n",'
       '__LINE__,brk(0),SYM.NFN,SYM.NGLOB,CG.NSTR,CG.NREC,CG.NBLOCKS,'
       '(int)SYM.EXT_POOL.live,(int)SYM.EXT_POOL.peak,LEX.SEG_LIVE,LEX.SEG_LIVE_PEAK,'
       'CG.NRECF_SLABS,CG.NREC,CG.NREC_SLABS,PG_N,'
       'LINK.NLAB,LINK.NPLAB,LT_N[0],LT_N[1],'
       'LINK.LBL_H.cap,LINK.LBL_H.nblk,LINK.PL_H.cap,LINK.PL_H.nblk,'
       'CG.NATOM,CG.CAPATOM,CG.ATOM_CAP,CG.NRAW,CG.CAPRAW,'
       'CG.NLBL_SEQ,CG.CAPLBL_SEQ,LINK.NSYM,LINK.CAPSYM,LINK.NSYMRAW,LINK.CAPSYMRAW,'
       'CG.NOCC,CG.CAPOCC,ph_maxhole(),ph_freesum());\n')
BIG_RE = re.compile(r"\[PH\] BIG kind=(\w) file=(\S+) line=(\d+) req=(-?\d+) need=(-?\d+) "
                    r"maxhole=(-?\d+) freesum=(-?\d+) grew=(-?\d+)")
FN_RE = re.compile(r"^([A-Za-z_][\w\s\*]*?)([A-Za-z_]\w*)\s*\([^;]*$")
KEYWORDS = {"if", "for", "while", "switch", "return", "sizeof", "else", "do"}


def run(cmd, timeout=1200):
    return subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                          errors="replace", timeout=timeout)


def stage_deps(entry, out_dir):
    """把 unity 依赖按相对路径落位到 out_dir，保留 cc/lex、cc/cg 等子目录层级，返回相对路径表。
    子目录模块（如 lex/lex_pp.c）里的引号 include（ctx.h 等）靠编译命令的 -I <out_dir> 解析；
    只拷入口目录的平铺写法在 SPLIT-1b 后会让子目录文件找不到（2026-12-25 实测）。"""
    names = []
    for p in unity_deps(entry):
        if os.path.normpath(p) == os.path.normpath(entry):
            continue
        rel = dep_relpath(p, entry)
        dst = os.path.join(out_dir, rel)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copyfile(p, dst)
        names.append(rel)
    return names


def enclosing(path, line):
    """源文件里第 line 行所在函数的行首名（K&R：函数头在行首、名字在第一个 '(' 之前）。"""
    try:
        with open(path, encoding="utf-8", errors="replace") as fh:
            src = fh.read().splitlines()
    except OSError:
        return "?"
    for i in range(min(line, len(src)) - 1, -1, -1):
        s = src[i].rstrip()
        if not s or s[0].isspace() or s.startswith(("#", "/*", "*", "//")) or "(" not in s:
            continue
        m = FN_RE.match(s)
        if m and m.group(2) not in KEYWORDS:
            return m.group(2)
        return "?"
    return "?"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--input", default=None)
    ap.add_argument("--big", type=int, default=65536, help="大请求阈值（tryte），默认 64KB")
    ap.add_argument("--raw", action="store_true", help="逐条打印 BIG 行")
    ap.add_argument("--steps", default=os.environ.get("TRV_L3_STAGE2_STEPS", "90000000000"))   # D-20：同 selfhost_l3（D-19c 实测 76.028e9，主默认 90e9）
    ap.add_argument("--src-root", default=None, help="被测源码树根（默认仓库根）；变体树须在仓库内")
    ap.add_argument("--tag", default="", help="草稿目录后缀：tmp/heap_phase_<TAG>")
    a = ap.parse_args()
    tree = os.path.realpath(a.src_root) if a.src_root else ROOT
    entry = os.path.join(tree, "cc", "cc.c")
    if not os.path.isfile(entry):
        raise SystemExit("源码根下没有 cc/cc.c：%s" % tree)
    rel0 = os.path.relpath(entry, ROOT)
    if os.path.isabs(rel0) or rel0 == os.pardir or rel0.startswith(os.pardir + os.sep):
        raise SystemExit("源码树不在仓库内（命令行里的路径会带 ../）：%s" % tree)
    d = os.path.join(tree, "tmp", "heap_phase" + (("_" + a.tag) if a.tag else ""))
    os.makedirs(d, exist_ok=True)
    comp_dir = os.path.join(d, "comp")
    in_dir = os.path.join(d, "in")
    for x in (comp_dir, in_dir):
        shutil.rmtree(x, ignore_errors=True)
        os.makedirs(x)
    stage_deps(entry, comp_dir)
    stage_deps(entry, in_dir)
    text = open(entry, encoding="utf-8").read()
    if text.count(TOP) != 1:
        raise SystemExit("top anchor count=%d" % text.count(TOP))
    wrap = WRAP.replace("__BIG__", str(a.big))
    shift = wrap.count("\n")
    text = text.replace(TOP, TOP + wrap, 1)
    for name, mark, where in ANCHORS:
        if text.count(mark) != 1:
            raise SystemExit("anchor %s count=%d" % (name, text.count(mark)))
        ins = CNT.replace("__NAME__", name)
        rep = (ins + mark) if where == "before" else (mark + ins)
        text = text.replace(mark, rep)
    open(os.path.join(comp_dir, "cc.c"), "w", encoding="utf-8").write(text)
    # 各阶段探针行在 scratch 里的物理行号：与 guest 编译器报的 __LINE__ 对账（不符则站点行号不可信）
    phys = {}
    for i, line in enumerate(text.splitlines(), 1):
        for name, _, _ in ANCHORS:
            if "[PH] %s line=" % name in line:
                phys[name] = i
    src = a.input or entry
    shutil.copyfile(src, os.path.join(in_dir, "cc.c"))
    cc = os.path.relpath(build_host_cc(), ROOT)
    libs = []
    for name, path, extra in LIBS:
        trvo = os.path.relpath(os.path.join(d, name + ".trvo"), ROOT)
        r = run([cc, path, trvo] + extra, timeout=300)
        if r.returncode:
            raise SystemExit("lib %s failed: %s" % (name, r.stderr[-300:]))
        libs += ["-l", trvo]
    stage = os.path.relpath(os.path.join(d, "stage.trv"), ROOT)
    r = run([cc, os.path.relpath(os.path.join(comp_dir, "cc.c"), ROOT), stage,
             "-I", "cpp/c/port", "-I", os.path.relpath(comp_dir, ROOT)] + libs)
    if r.returncode:
        raise SystemExit("build stage failed: %s" % r.stderr[-500:])
    out = os.path.relpath(os.path.join(d, "out.trv"), ROOT)
    if os.path.exists(os.path.join(ROOT, out)):
        os.remove(os.path.join(ROOT, out))
    inc = os.path.relpath(in_dir, ROOT)
    r = run([VM, "-m", str(a.steps), stage, "--",
             os.path.relpath(os.path.join(in_dir, "cc.c"), ROOT), out,
             "-I", "cpp/c/port", "-I", inc] + libs)
    if r.returncode or "halted=1" not in r.stderr:
        print(r.stderr[-600:])
        raise SystemExit("vm run failed rc=%d" % r.returncode)
    text = (r.stdout or "") + "\n" + (r.stderr or "")
    with open(os.path.join(d, "probe.log"), "w", encoding="utf-8") as fh:
        fh.write(text)
    phases, bigs = [], []
    for line in text.splitlines():
        if line.startswith("[PH] BIG"):
            m = BIG_RE.match(line)
            if m:
                bigs.append(dict(kind=m.group(1), file=m.group(2), line=int(m.group(3)),
                                 req=int(m.group(4)), need=int(m.group(5)), maxhole=int(m.group(6)),
                                 freesum=int(m.group(7)), grew=int(m.group(8))))
            else:
                print("UNPARSED", line)
        elif line.startswith("[PH]"):
            phases.append(line)
    cal_bad = []
    for line in phases:
        m = re.match(r"\[PH\] (\S+) line=(\d+) ", line)
        if m and phys.get(m.group(1)) != int(m.group(2)):
            cal_bad.append(line)
        print(line)
    print("[PH] 行号对账：%s" % ("阶段行的 __LINE__ 与 scratch 物理行全部相符" if not cal_bad
                              else "%d 处不符，站点行号不可信" % len(cal_bad)))
    # 同一站点归并：kind + 源文件 + 原始行号（scratch 主文件的行号要减去插入块）
    sites = {}
    for b in bigs:
        raw_file = b["file"]
        abs_file = raw_file if os.path.isabs(raw_file) else os.path.join(ROOT, raw_file)
        rel_comp = os.path.relpath(abs_file, comp_dir)
        base = os.path.basename(raw_file)
        if rel_comp == "cc.c":
            ln = b["line"] - shift
            path = entry
        else:
            ln = b["line"]
            cand = os.path.join(os.path.dirname(entry), rel_comp)
            path = cand if os.path.isfile(cand) else os.path.join(ROOT, rel_comp)
        key = (b["kind"], base, ln)
        s = sites.setdefault(key, dict(n=0, req_min=b["req"], req_max=0, grew_n=0, grew_sum=0,
                                       margin_min=None, path=path, first=len(sites)))
        s["n"] += 1
        s["req_min"] = min(s["req_min"], b["req"])
        s["req_max"] = max(s["req_max"], b["req"])
        margin = b["maxhole"] - b["need"]
        s["margin_min"] = margin if s["margin_min"] is None else min(s["margin_min"], margin)
        if b["grew"] > 0:
            s["grew_n"] += 1
            s["grew_sum"] += b["grew"]
    if a.raw:
        for b in bigs:
            print("[raw] %s %s:%d req=%d need=%d maxhole=%d grew=%d" %
                  (b["kind"], b["file"], b["line"], b["req"], b["need"], b["maxhole"], b["grew"]))
    print("\n[PH] 大请求站点（阈值 %d；按 brk 增量降序）" % a.big)
    print("%-4s %-10s %-28s %5s %10s %10s %10s %6s %11s" %
          ("kind", "file:line", "function", "count", "req_min", "req_max", "margin_min",
           "grew_n", "grew_sum"))
    rows = sorted(sites.values(), key=lambda s: (-s["grew_sum"], -s["req_max"], s["first"]))
    tot_grew = 0
    for s in rows:
        key = [k for k, v in sites.items() if v is s][0]
        tot_grew += s["grew_sum"]
        print("%-4s %-10s %-28s %5d %10d %10d %10s %6d %11d" %
              (key[0], "%s:%d" % (key[1], key[2]), enclosing(s["path"], key[2]), s["n"],
               s["req_min"], s["req_max"],
               "n/a" if s["margin_min"] is None else s["margin_min"], s["grew_n"], s["grew_sum"]))
    print("[PH] 大请求站点 %d 个，事件 %d 次，其中 brk 增长 %d 次、合计 %d tryte" %
          (len(rows), len(bigs), sum(s["grew_n"] for s in rows), tot_grew))
    print("[PH] 日志：%s" % os.path.join(d, "probe.log"))


if __name__ == "__main__":
    main()
