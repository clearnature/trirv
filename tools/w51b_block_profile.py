#!/usr/bin/env python3
"""W5.1b-1 只读堆块画像：postasm 相位「其他 14.7M」的按归属分解（块头打点 + 线性走堆）。

方法（沿用 RFC W4.1 §4.6 的块头画像思路）：
  - 在编译器的 malloc/calloc/realloc 包装里，把调用点编码 (file_id, __LINE__) 写进在用块
    第二字（数据指针 p[-1]；空闲块此字是 next 指针，分配器在用块不读它）。
  - 在 `prog=assemble_all(&n);` 之后（postasm 峰值点、cg_out_release 之前）走一遍堆：
    从 heap_base 到 brk(0) 按块头 size 线性步进，与空闲链表按地址合并两路，区分 live/free；
    live 按调用点聚合（小块站点表 512，溢出另计），free 按大小桶分布 + 最大块 Top8。
  - 不写仓库源码；scratch 副本在 <src-root>/tmp/w51b_block_profile_<tag>/。
  - 站点行号：cc.c 的 __LINE__ 需减去 WRAP 插入行数；unity include 的其它文件按其自身行号。
"""
import argparse
import os
import re
import shutil
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "tests"))
import _bootstrap
from _build_cache import build_host_cc, unity_deps, dep_relpath
import selfhost_heap as _sh

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
LIBS = (("libc", "cc/libc.c", []), ("musl", "cc/musl.c", []),
        ("rt", "cpp/c/port/port_rt.c", ["-I", "cpp/c/port"]))
TOP = "#include <stdarg.h>\n"
POSTASM = "        prog=assemble_all(&n);\n"

PROFILE_WRAP = r'''
/* [BP] W5.1b-1 只读堆块画像（scratch 副本专用；不改仓库源码） */
int brk(int addr);
extern int *TRI_FREE_HEAD;
#define PH_BASE __BASE__
#define PH_MAXS 512
static int ph_s_tag[PH_MAXS];
static int ph_s_cnt[PH_MAXS];
static int ph_s_bytes[PH_MAXS];
static int ph_s_max[PH_MAXS];
static int ph_s_n;
static int ph_ov_cnt, ph_ov_bytes;
static int ph_un_cnt, ph_un_bytes;
static int ph_f_cnt[6], ph_f_bytes[6];
static int ph_f_top[8];
static int ph_f_n;
static int ph_file_id(const char*fl){
    const char*b=fl;
    for(const char*q=fl;*q;q++) if(*q=='/') b=q+1;
    if(b[0]=='c'&&b[1]=='c') return 0;
    if(b[0]=='t'&&b[1]=='y') return 1;
    if(b[0]=='a'&&b[1]=='r') return 2;
    if(b[0]=='h'&&b[1]=='i') return 3;
    if(b[0]=='d'&&b[1]=='e') return 4;
    if(b[0]=='w'&&b[1]=='i') return 5;
    if(b[0]=='l'&&b[1]=='e') return 6;    /* lex/lex_pp.c */
    if(b[0]=='b'&&b[1]=='e'&&b[2]=='_'&&b[3]=='a') return 7;  /* cg/be_asm.c */
    if(b[0]=='c'&&b[1]=='t') return 8;    /* ctx.c */
    if(b[0]=='t'&&b[1]=='r'&&b[2]=='i'&&b[3]=='r') return 9;  /* cg/trirv_isa.h */
    if(b[0]=='b'&&b[1]=='e'&&b[2]=='_'&&b[3]=='c'&&b[4]=='g'&&b[5]=='_'&&b[6]=='s') return 12; /* cg/be_cg_state.c */
    if(b[0]=='b'&&b[1]=='e'&&b[2]=='_'&&b[3]=='c'&&b[4]=='g'&&b[5]=='_'&&b[6]=='r') return 13; /* cg/be_cg_record_emit.c */
    if(b[0]=='b'&&b[1]=='e'&&b[2]=='_'&&b[3]=='c'&&b[4]=='g'&&b[5]=='_'&&b[6]=='e') return 14; /* cg/be_cg_eval.c */
    if(b[0]=='b'&&b[1]=='e'&&b[2]=='_'&&b[3]=='o'&&b[6]=='_') return 11; /* cg/be_obj_write.c */
    if(b[0]=='b'&&b[1]=='e'&&b[2]=='_'&&b[3]=='o') return 10; /* cg/be_obj.c */
    return 15;
}
static int ph_mk_tag(int ln,const char*fl){ return ln*16+ph_file_id(fl); }
static void ph_add_site(int tag,int total){
    int i;
    if(tag<16||tag>800000){ ph_un_cnt++; ph_un_bytes+=total; return; }
    for(i=0;i<ph_s_n;i++){
        if(ph_s_tag[i]==tag){ ph_s_cnt[i]++; ph_s_bytes[i]+=total; if(total>ph_s_max[i])ph_s_max[i]=total; return; }
    }
    if(ph_s_n<PH_MAXS){
        i=ph_s_n++; ph_s_tag[i]=tag; ph_s_cnt[i]=1; ph_s_bytes[i]=total; ph_s_max[i]=total; return;
    }
    ph_ov_cnt++; ph_ov_bytes+=total;
}
static void ph_add_free(int total){
    int i,bi;
    if(total<729) bi=0; else if(total<6561) bi=1; else if(total<19683) bi=2;
    else if(total<78732) bi=3; else if(total<184320) bi=4; else bi=5;
    ph_f_cnt[bi]++; ph_f_bytes[bi]+=total; ph_f_n++;
    for(i=0;i<8;i++){
        if(total>ph_f_top[i]){
            for(int j=7;j>i;j--) ph_f_top[j]=ph_f_top[j-1];
            ph_f_top[i]=total; break;
        }
    }
}
static void ph_postasm_profile(void){
    int *p=(int*)PH_BASE;
    int *top=(int*)brk(0);
    int *f=TRI_FREE_HEAD;
    int live_n=0, live_bytes=0, free_n=0, free_bytes=0, bad=0;
    while(p<top){
        int sz=*p;
        int total;
        if(sz<=0){ bad++; break; }
        total=sz*9;
        if(f && (int*)f<p){ bad++; while(f&&(int*)f<p) f=(int*)((int**)f)[1]; }
        if(f && (int*)f==p){
            ph_add_free(total); free_n++; free_bytes+=total;
            f=(int*)((int**)f)[1];
        } else {
            int tag=((int*)p)[1];
            ph_add_site(tag,total); live_n++; live_bytes+=total;
        }
        p+=sz;
    }
    fprintf(stderr,"[BP] SUMMARY base=%d top=%d live_n=%d live_bytes=%d free_n=%d free_bytes=%d sites=%d site_bytes=%d overflow_n=%d overflow_bytes=%d untagged_n=%d untagged_bytes=%d bad=%d\n",
            PH_BASE,(int)top,live_n,live_bytes,free_n,free_bytes,ph_s_n,live_bytes-ph_un_bytes-ph_ov_bytes,ph_ov_cnt,ph_ov_bytes,ph_un_cnt,ph_un_bytes,bad);
    for(int i=0;i<ph_s_n;i++) fprintf(stderr,"[BP] SITE tag=%d cnt=%d bytes=%d max=%d\n",ph_s_tag[i],ph_s_cnt[i],ph_s_bytes[i],ph_s_max[i]);
    for(int i=0;i<6;i++) fprintf(stderr,"[BP] FREE bucket=%d cnt=%d bytes=%d\n",i,ph_f_cnt[i],ph_f_bytes[i]);
    for(int i=0;i<8;i++) fprintf(stderr,"[BP] FREETOP rank=%d size=%d\n",i,ph_f_top[i]);
    fprintf(stderr,"[BP] FREEALL n=%d bytes=%d\n",ph_f_n?ph_f_n:free_n,free_bytes);
}
static void *ph_malloc_w(int n,int ln,const char*fl){
    void*p=malloc(n); int*pp;
    if(p){ pp=(int*)p; pp[-1]=ph_mk_tag(ln,fl); }
    return p;
}
static void *ph_calloc_w(int a,int b,int ln,const char*fl){
    void*p=calloc(a,b); int*pp;
    if(p){ pp=(int*)p; pp[-1]=ph_mk_tag(ln,fl); }
    return p;
}
static void *ph_realloc_w(void*q,int n,int ln,const char*fl){
    void*p=realloc(q,n); int*pp;
    if(p){ pp=(int*)p; pp[-1]=ph_mk_tag(ln,fl); }
    return p;
}
static char *ph_strdup_w(const char*s,int ln,const char*fl){
    char*p=strdup(s); int*pp;
    if(p){ pp=(int*)p; pp[-1]=ph_mk_tag(ln,fl); }
    return p;
}
#define malloc(n) ph_malloc_w((int)(n),__LINE__,__FILE__)
#define calloc(a,b) ph_calloc_w((int)(a),(int)(b),__LINE__,__FILE__)
#define realloc(q,n) ph_realloc_w((void*)(q),(int)(n),__LINE__,__FILE__)
#define strdup(s) ph_strdup_w((s),__LINE__,__FILE__)
'''

FN_RE = re.compile(r"^([A-Za-z_][\w\s\*]*?)([A-Za-z_]\w*)\s*\([^;]*$")
KEYWORDS = {"if", "for", "while", "switch", "return", "sizeof", "else", "do"}


def run(cmd, timeout=1200):
    return _sh.run(cmd, timeout=timeout)


def enclosing(path, line):
    try:
        src = open(path, encoding="utf-8", errors="replace").read().splitlines()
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
    # D-20 联动公式：固定 2× 主默认（当前主默认 90e9 → 150e9 同步改为 180e9）；调主默认时须同步本值。
    ap.add_argument("--steps", default=os.environ.get("TRV_L3_STAGE2_STEPS", "180000000000"))
    ap.add_argument("--src-root", default=None)
    ap.add_argument("--tag", default="w51b")
    a = ap.parse_args()
    tree = os.path.realpath(a.src_root) if a.src_root else ROOT
    entry = os.path.join(tree, "cc", "cc.c")
    if not os.path.isfile(entry):
        raise SystemExit("源码根下没有 cc/cc.c：%s" % tree)
    rel0 = os.path.relpath(entry, ROOT)
    if os.path.isabs(rel0) or rel0 == os.pardir or rel0.startswith(os.pardir + os.sep):
        raise SystemExit("源码树不在仓库内：%s" % tree)
    base, _top = _sh.vm_heap_constants()
    d = os.path.join(tree, "tmp", "w51b_block_profile" + (("_" + a.tag) if a.tag else ""))
    os.makedirs(d, exist_ok=True)
    comp_dir = os.path.join(d, "comp")
    in_dir = os.path.join(d, "in")
    for x in (comp_dir, in_dir):
        shutil.rmtree(x, ignore_errors=True); os.makedirs(x)
    def stage_deps(out_dir):
        """按相对路径落位 unity 依赖（保留 cc/lex、cc/cg 子目录）；入口由调用方单独写入。"""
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
    stage_deps(comp_dir); stage_deps(in_dir)
    text = open(entry, encoding="utf-8").read()
    if text.count(TOP) != 1 or text.count(POSTASM) != 1:
        raise SystemExit("anchor count TOP=%d POSTASM=%d" % (text.count(TOP), text.count(POSTASM)))
    wrap = PROFILE_WRAP.replace("__BASE__", str(base))
    shift = wrap.count("\n")
    text = text.replace(TOP, TOP + wrap, 1)
    text = text.replace(POSTASM, POSTASM + "        ph_postasm_profile();\n", 1)
    if "ph_postasm_profile();" not in text:
        raise SystemExit("profile injection failed")
    open(os.path.join(comp_dir, "cc.c"), "w", encoding="utf-8").write(text)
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
        raise SystemExit("build stage failed: %s" % r.stderr[-800:])
    out = os.path.relpath(os.path.join(d, "out.trv"), ROOT)
    if os.path.exists(os.path.join(ROOT, out)):
        os.remove(os.path.join(ROOT, out))
    inc = os.path.relpath(in_dir, ROOT)
    r = run([VM, "-m", str(a.steps), stage, "--",
             os.path.relpath(os.path.join(in_dir, "cc.c"), ROOT), out,
             "-I", "cpp/c/port", "-I", inc] + libs)
    log = (r.stdout or "") + "\n" + (r.stderr or "")
    open(os.path.join(d, "profile.log"), "w", encoding="utf-8").write(log)
    if r.returncode or "halted=1" not in r.stderr:
        print(log[-800:]); raise SystemExit("vm run failed rc=%d" % r.returncode)
    summ = None; sites = []; free_b = []
    for ln in log.splitlines():
        if ln.startswith("[BP] SUMMARY"):
            kv = dict(re.findall(r"(\w+)=(-?\d+)", ln))
            summ = {k: int(v) for k, v in kv.items()}
        elif ln.startswith("[BP] SITE "):
            kv = dict(re.findall(r"(\w+)=(-?\d+)", ln)); sites.append({k: int(v) for k, v in kv.items()})
        elif ln.startswith("[BP] FREE "):
            kv = dict(re.findall(r"(\w+)=(-?\d+)", ln)); free_b.append({k: int(v) for k, v in kv.items()})
    if not summ:
        raise SystemExit("no [BP] SUMMARY in log")
    print("SUMMARY", summ)
    rows = []
    for s in sorted(sites, key=lambda x: -x["bytes"]):
        tag = s["tag"]; fid = tag % 16; ln = tag // 16
        base_file = "cc.c" if fid == 0 else {
            1: "type.c", 2: "arena.c", 3: "hir.c", 4: "declit.c", 5: "wide.h",
            6: "lex/lex_pp.c", 7: "cg/be_asm.c", 8: "ctx.c", 9: "cg/trirv_isa.h",
            10: "cg/be_obj.c", 11: "cg/be_obj_write.c", 12: "cg/be_cg_state.c", 13: "cg/be_cg_record_emit.c", 14: "cg/be_cg_eval.c"}.get(fid)
        if fid == 0:
            orig = ln - shift
            path = entry
        else:
            orig = ln
            path = os.path.join(os.path.dirname(entry), base_file or "?")
        fn = enclosing(path, orig) if orig > 0 else "?"
        rows.append((s["bytes"], s["cnt"], s["max"], fid, orig, fn, s["tag"]))
    print("SITE_ROWS")
    for r in rows:
        print("%10d %6d %8d fid=%d line=%d %s tag=%d" % (r[0], r[1], r[2], r[3], r[4], r[5], r[6]))
    print("FREE_BUCKETS")
    for b in free_b:
        print(b)
    print("PROFILE_LOG", os.path.join(d, "profile.log"))


if __name__ == "__main__":
    main()
