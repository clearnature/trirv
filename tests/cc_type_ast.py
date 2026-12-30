#!/usr/bin/env python3
"""P1.5 AST/Global/LocVar/Member Type* 视图一致性契约。

编译时设置 TRV_TYPE_ASSERT=1；trirv_cc 在 global_add/collect_decls 检查
Type ADT size 与字符串 ty_size 一致。覆盖全局/局部/struct/数组/指针/typedef。
"""
import os
import subprocess
import sys

import _bootstrap

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm/bin/trirv_vm")

SRC = r'''
typedef int A3[3];
struct P { char c; int x; A3 a; };
int garr[2][3];
struct P gp;
int *gptr;
int main(void){
    A3 la;
    struct P lp;
    int larr[2][3];
    char *cp = 0;
    la[2]=3; lp.c=1; lp.x=2; lp.a[1]=4;
    larr[1][2]=5; garr[1][2]=6; gp.x=7; gptr=&lp.x;
    return la[2]+lp.c+lp.x+lp.a[1]+larr[1][2]+garr[1][2]+gp.x+*gptr
           +(int)sizeof(struct P)+(int)sizeof(A3)+(int)sizeof(gp)+ (cp==0);
}
'''


def main():
    from _build_cache import build_host_cc
    cc = build_host_cc()
    d = _bootstrap.run_dir()
    cf = os.path.join(d, "type_ast.c")
    out = os.path.join(d, "type_ast.trv")
    open(cf, "w").write(SRC)
    env = dict(os.environ, TRV_TYPE_ASSERT="1")
    r = subprocess.run([cc, os.path.relpath(cf, ROOT),
                        os.path.relpath(out, ROOT)],
                       cwd=ROOT, capture_output=True, text=True,
                       timeout=180, env=env)
    if r.returncode != 0 or not os.path.exists(out):
        print("FAIL compile: " + ((r.stdout or "") + (r.stderr or ""))[-500:])
        return 1
    rr = subprocess.run([VM, "-m", "100000000", out], cwd=ROOT,
                        capture_output=True, text=True, timeout=60)
    if rr.returncode != 135:   # 40-trit：3+1+2+4+5+6+7+2+40+24+40+1=135（槽制 8 tryte）
        print("FAIL run exit=%d want=135" % rr.returncode)
        return 1
    print("trirv_cc AST Type* assert: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
