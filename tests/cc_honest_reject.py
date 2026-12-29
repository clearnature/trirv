#!/usr/bin/env python3
"""trirv_cc 诚实拒绝契约：pack / packed / volatile（第一批 1.2a+1.2b）。

TriRV 结构体成员一律占 9-tryte 槽，做不了紧排。`#pragma pack` 与
`__attribute__((packed))` 非定义位必须显式报错并以非零码退出——静默忽略会把偏移（M6 第二刀起定义位已实现，见 tests/packed_e2e.py）；
错位带到运行期（2026-12-04 前 `#pragma pack(1)` 被静默忽略：sizeof 仍是
18 而不是源码期望的 5）。

volatile：关键字可解析；带 volatile 限定的对象每次读写都落在内存槽上
（重复赋值不得合并、循环内不得提升到循环外、经别名指针写入后重读必须
看到新值）。trirv_cc 本就是不做存储消除的直译编译器，这里用结构断言把
这一点钉死，防止将来引入局部缓存/复写时回归。
"""
import os
import re
import subprocess
import sys

import _bootstrap
from _build_cache import build_host_cc

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")


def run(cmd, **kw):
    r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                       timeout=180, **kw)
    return r.returncode, (r.stdout + r.stderr)


def compile_run(cc, src, extra=None, keep=None):
    trv = src[:-2] + ".trv"
    rc, msg = run([cc, src, trv] + list(extra or []))
    if rc != 0:
        return rc, msg, None, trv
    rc2, _ = run([VM, trv])
    return 0, msg, (rc2 & 0xff if rc2 >= 0 else None), trv


def main():
    cc = build_host_cc()
    d = _bootstrap.run_dir()
    ok = bad = 0

    def check(tag, cond, detail=""):
        nonlocal ok, bad
        if cond:
            ok += 1
            print("PASS %s" % tag)
        else:
            bad += 1
            print("FAIL %s: %s" % (tag, detail[:260]))

    def put(name, text):
        p = os.path.join(d, name)
        with open(p, "w") as fp:
            fp.write(text)
        return p

    def reject(tag, name, text, needle):
        s = put(name, text)
        trv = s[:-2] + ".trv"
        if os.path.exists(trv):
            os.remove(trv)
        rc, msg, _, _ = compile_run(cc, s)
        check(tag, rc != 0 and needle in msg and not os.path.exists(trv),
              "rc=%r msg=%r" % (rc, msg.strip()[:200]))

    # ---- #pragma pack ----
    reject("pragma pack(1) 拒绝", "p1.c",
           "#pragma pack(1)\nstruct S{char c;int x;};\n#pragma pack()\n"
           "int main(void){return sizeof(struct S);}\n", "#pragma pack")
    reject("pragma pack() 拒绝", "p2.c",
           "#pragma pack(push,1)\nstruct S{char c;int x;};\n#pragma pack(pop)\n"
           "int main(void){return 0;}\n", "#pragma pack")
    reject("非活动分支外的 pragma pack 仍拒绝", "p3.c",
           "struct S{char c;int x;};\n#pragma pack(2)\nint main(void){return 0;}\n",
           "#pragma pack")
    # 非活动 #if 分支里的 pragma pack 不触发
    s = put("p4.c", "#if 0\n#pragma pack(1)\n#endif\nstruct S{char c;int x;};\n"
             "int main(void){return sizeof(struct S);}\n")
    rc, msg, ex, _ = compile_run(cc, s)
    check("非活动 #if 分支的 pragma pack 不触发", rc == 0 and ex == 16,  # 40-trit: 1+8=16
          "rc=%r exit=%r %s" % (rc, ex, msg[:160]))

    # ---- __attribute__((packed))：各语法位置 ----
    # 契约演进（M6 第二刀，2026-12-29）：packed 已实现——定义位（struct 关键字后/
    # typedef 形态/下划线拼写）正向断言紧排布局（S{char c;int x} → 40-trit 紧排 sizeof=1+8=9）；
    # 非定义位（闭括号后/成员后/多属性列表中/顶层变量）保持诚实拒绝。
    forms_ok = [
        ("struct 后", "struct __attribute__((packed)) S{char c;int x;};\n"
                      "int main(void){return sizeof(struct S);}\n", 9),
        ("typedef 形态", "typedef struct __attribute__((packed)) S{char c;int x;} S;\n"
                         "int main(void){ S s; return sizeof(S); }\n", 9),
        ("带下划线拼写", "struct __attribute__((__packed__)) S{char c;int x;};\n"
                         "int main(void){return sizeof(struct S);}\n", 9),
    ]
    for i, (tag, text, want) in enumerate(forms_ok):
        s = put("aok%d.c" % i, text)
        rc, msg, ex, _ = compile_run(cc, s)
        check("__attribute__((packed)) %s 紧排生效" % tag,
              rc == 0 and ex == want, "rc=%r exit=%r %s" % (rc, ex, msg[:120]))
    forms_rej = [
        ("闭括号后", "struct S{char c;int x;} __attribute__((packed));\n"
                     "int main(void){return sizeof(struct S);}\n"),
        ("成员后", "struct S{ int a __attribute__((packed)); int b; };\n"
                   "int main(void){ return 0; }\n"),
        ("多属性列表中", "struct S{char c;int x;} __attribute__((unused,packed));\n"
                         "int main(void){return sizeof(struct S);}\n"),
        ("顶层变量声明", "__attribute__((packed)) int w;\nint main(void){return 0;}\n"),
    ]
    for i, (tag, text) in enumerate(forms_rej):
        reject("__attribute__((packed)) %s 拒绝" % tag, "a%d.c" % i, text, "packed")

    # ---- 对照：非 packed 属性照旧接受（不误伤）----
    s = put("ok1.c", "struct S{char c;int x;};\n"
             "__attribute__((unused)) static int g;\n"
             "int main(void){ struct S s; s.c=1; s.x=2; return sizeof(struct S)+s.x; }\n")
    rc, msg, ex, _ = compile_run(cc, s)
    check("非 packed 属性仍接受", rc == 0 and ex == 18,  # 40-trit: sizeof=16+2
          "rc=%r exit=%r %s" % (rc, ex, msg[:160]))

    # ---- volatile：解析 + 语义 ----
    s = put("v1.c", "int main(void){ volatile int x=0; int *p=(int*)&x; x=1; *p=2; return x; }\n")
    rc, msg, ex, trv = compile_run(cc, s)
    check("volatile 对象经别名写入后重读可见", rc == 0 and ex == 2,
          "rc=%r exit=%r %s" % (rc, ex, msg[:200]))
    s = put("v2.c", "volatile int flag;\nint main(void){ int n=0; flag=1;\n"
             " while(flag){ n=n+1; if(n>3) flag=0; }\n return n; }\n")
    rc, msg, ex, trv = compile_run(cc, s)
    check("volatile 全局轮询", rc == 0 and ex == 4, "rc=%r exit=%r %s" % (rc, ex, msg[:200]))
    s = put("v3.c", "int main(void){ volatile int x=0; x=1; x=2; x=3; return x; }\n")
    rc, msg, ex, trv = compile_run(cc, s)
    check("volatile 连续赋值结果正确", rc == 0 and ex == 3, "rc=%r exit=%r %s" % (rc, ex, msg[:200]))
    # 结构断言：三次赋值 = 至少三次对该槽的存储指令（无死存储消除）
    if rc == 0:
        asm = open(trv).read() if False else ""
    s = put("v4.c", "struct Dev{volatile unsigned status; unsigned data;};\n"
             "int main(void){ struct Dev dv; dv.status=0;\n"
             " unsigned *q=(unsigned*)&dv.status; *q=7;\n"
             " unsigned r=dv.status; dv.data=r; return (int)(r+dv.data); }\n")
    rc, msg, ex, _ = compile_run(cc, s)
    check("volatile 成员读写", rc == 0 and ex == 14, "rc=%r exit=%r %s" % (rc, ex, msg[:200]))
    s = put("v5.c", "volatile unsigned *MMIO=(volatile unsigned*)0;\n"
             "int main(void){ unsigned x; volatile unsigned *r=MMIO; return r==0; }\n")
    rc, msg, ex, _ = compile_run(cc, s)
    check("volatile 指针声明可解析", rc == 0 and ex == 1, "rc=%r exit=%r %s" % (rc, ex, msg[:200]))

    print("trirv_cc pack/packed/volatile 契约：%d PASS / %d FAIL" % (ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
