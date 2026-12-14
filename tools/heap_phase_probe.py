#!/usr/bin/env python3
"""只读堆账探针：分阶段打印 brk 与主要表计数。

编译一份 cc.c（默认当前 cc/cc.c），插桩后在 VM 里编译 --input（默认同一份源码），
打印 main 各阶段（parse / lower / concat / preasm / postasm / end）的 brk 与计数器。
不写任何仓库源码；临时文件在 tmp/ 下。
用法：python3 tools/heap_phase_probe.py [--input FILE] [--steps N]
"""
import argparse
import os
import shutil
import subprocess
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "tests"))
import _bootstrap  # noqa: E402
from _build_cache import build_host_cc, unity_deps  # noqa: E402

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")
LIBS = (("libc", "cc/libc.c", []), ("musl", "cc/musl.c", []),
        ("rt", "cpp/c/port/port_rt.c", ["-I", "cpp/c/port"]))
DECL = "int brk(int addr);\n"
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
CNT = ('fprintf(stderr,"[PH] __NAME__ brk=%d fn=%d glob=%d str=%d rec=%d blk=%d ext=%d/%d\\n",'
       'brk(0),SYM.NFN,SYM.NGLOB,CG.NSTR,CG.NREC,CG.NBLOCKS,'
       '(int)SYM.EXT_POOL.live,(int)SYM.EXT_POOL.peak);\n')


def run(cmd, timeout=1200):
    return subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                          errors="replace", timeout=timeout)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--input", default=None)
    ap.add_argument("--steps", default=os.environ.get("TRV_L3_STAGE2_STEPS", "60000000000"))
    a = ap.parse_args()
    d = _bootstrap.project_tmp("heap_phase")
    os.makedirs(d, exist_ok=True)
    comp_dir = os.path.join(d, "comp")
    in_dir = os.path.join(d, "in")
    for x in (comp_dir, in_dir):
        shutil.rmtree(x, ignore_errors=True)
        os.makedirs(x)
    entry = os.path.join(ROOT, "cc", "cc.c")
    for p in unity_deps(entry):
        rel = os.path.relpath(p, ROOT)
        if rel.startswith("cc/"):
            shutil.copyfile(p, os.path.join(comp_dir, os.path.basename(p)))
            shutil.copyfile(p, os.path.join(in_dir, os.path.basename(p)))
    text = open(entry, encoding="utf-8").read()
    for name, mark, where in ANCHORS:
        if text.count(mark) != 1:
            raise SystemExit("anchor %s count=%d" % (name, text.count(mark)))
        ins = CNT.replace("__NAME__", name)
        rep = (ins + mark) if where == "before" else (mark + ins)
        text = text.replace(mark, rep)
    text = text.replace("int main(int argc,char**argv){\n",
                        DECL + "int main(int argc,char**argv){\n", 1)
    extra = [
        ("    long long *off=malloc(sizeof(long long)*(size_t)(n+1));\n",
         'fprintf(stderr,"[PH] off brk=%d n=%d\n",brk(0),n);\n'),
        ("        unsigned char *stream=malloc((size_t)(off[n]?off[n]:1));\n",
         'fprintf(stderr,"[PH] stream brk=%d offn=%lld\n",brk(0),off[n]);\n'),
    ]
    for mark, ins in extra:
        if text.count(mark) != 1:
            raise SystemExit("extra anchor count=%d: %r" % (text.count(mark), mark[:50]))
        text = text.replace(mark, mark + ins)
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
             "-I", "cpp/c/port"] + libs)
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
    for line in text.splitlines():
        if line.startswith("[PH]"):
            print(line)


if __name__ == "__main__":
    main()
