#!/usr/bin/env python3
"""trirv_cc 数组退化指针算术契约（第一批 1.4 附带根修，2026-12-04）。

缺陷（HEAD 即存在，tri-tcc 全部正确）：N_BIN 的指针判定只认 TY_PTR，数组型
操作数落到通用加减——
  ① `a + 1` / `2 + a` / `a - 1` 偏移不乘元素尺寸（`*(a+1)` 读 a+1 而不是 a+9）；
  ② `p - a` / `&a[3] - a` 把数组当地址整数再乘回去，结果无意义；
  ③ 缩放结果落回基址寄存器（数组地址是 ADDI 出来的临时，d==a 是常态），
     `*(a+i)` 变成偏移自加。
判别探针 22 例里 15 例错；既有套件、自举固定点都不经过这条路径（自编译
源码只用 `&a[i]` / 指针变量）。数组元素带非零初值，值可直接判别。
"""
import os
import subprocess
import sys

import _bootstrap
from _build_cache import build_host_cc

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")

A = "int a[4]={11,22,33,44};\n"
L = "int main(void){ int a[4]={11,22,33,44}; "
CASES = [
    ("ga_read", A + "int main(void){ int *r=a+1; return *r; }", 22),
    ("ga_read2", A + "int main(void){ return *(a+2); }", 33),
    ("ga_rev", A + "int main(void){ return *(2+a); }", 33),
    ("ga_sub", A + "int main(void){ int *r=&a[3]; return *(r-1); }", 33),
    ("ga_diff", A + "int main(void){ int *r=&a[3]; return r-a; }", 3),
    ("ga_diff2", A + "int main(void){ return &a[3]-a; }", 3),
    ("ga_diff3", A + "int main(void){ return (int)((long)&a[3]-(long)a); }", 24),   # 40-trit：3 槽×8,
    ("ga_incsuf", A + "int main(void){ return *(a+1) + *(1+a); }", 44),
    ("la_read", L + "int *r=a+1; return *r; }", 22),
    ("la_read2", L + "return *(a+2); }", 33),
    ("la_rev", L + "return *(2+a); }", 33),
    ("la_sub", L + "int *r=&a[3]; return *(r-1); }", 33),
    ("la_diff", L + "int *r=&a[3]; return r-a; }", 3),
    ("la_diff2", L + "return &a[3]-a; }", 3),
    ("pa_read", A + "int main(void){ int *p=a; return *(p+2); }", 33),
    ("pa_rev", A + "int main(void){ int *p=a; return *(2+p); }", 33),
    ("pa_sub", A + "int main(void){ int *p=a+3; return *(p-1); }", 33),
    ("pa_diff", A + "int main(void){ int *p=a+3; return p-a; }", 3),
    ("ca_read", "char c[4]={5,6,7,8};\nint main(void){ char *r=c+2; return *r; }", 7),
    ("sa_read", "struct S{int x;}; struct S s[3]={{1},{2},{3}};\n"
                "int main(void){ struct S *r=s+2; return r->x; }", 3),
    ("idx_expr", A + "int main(void){ int i=2; return a[i]+*(a+i); }", 66),
    ("arr_ptr_cmp", A + "int main(void){ int *r=a+1; return r>a && r<&a[2]; }", 1),
    ("var_idx", A + "int main(void){ int i=2; return *(a+i); }", 33),
    ("var_idx2", A + "int main(void){ int i=2; return *(a+i)+*(a+i); }", 66),
    ("var_idx3", A + "int main(void){ int i=1; int j=1; return *(a+i+j); }", 33),
    ("var_idx4", A + "int main(void){ int i=2; return *(a+i)-*(a+1); }", 11),
    ("var_idx5", A + "int main(void){ int i=1; int *p=a+i; return *(p+i); }", 33),
    ("var_idx6", A + "int main(void){ int i=2; return *(a+(i-1)); }", 22),
    ("var_idx7", A + "int f(int *p){ return *p; }\nint main(void){ int i=2; return f(a+i); }", 33),
    ("arr2d", "int m[2][2]={{1,2},{3,4}};\nint main(void){ int i=1; return (*(m+i))[1]; }", 4),
    ("char_idx", "char c[6]={'a','b','c','d','e','f'};\nint main(void){ int i=3; return *(c+i); }", 100),
]


def main():
    cc = build_host_cc()
    d = _bootstrap.run_dir()
    ok = bad = 0
    for i, (tag, src, want) in enumerate(CASES):
        cf = os.path.join(d, "pa_%d.c" % i)
        trv = cf[:-2] + ".trv"
        with open(cf, "w") as fp:
            fp.write(src + "\n")
        if os.path.exists(trv):
            os.remove(trv)
        r = subprocess.run([cc, cf, trv], cwd=ROOT, capture_output=True, text=True, timeout=180)
        got = None
        if r.returncode == 0:
            v = subprocess.run([VM, trv], cwd=ROOT, capture_output=True, text=True, timeout=120)
            for tok in (v.stdout + v.stderr).split():
                if tok.startswith("exit="):
                    got = int(tok[5:]) & 0xff
        good = got == want
        ok += good
        bad += not good
        if not good:
            print("FAIL %s：rc=%d exit=%r 期望 %d %s"
                  % (tag, r.returncode, got, want, (r.stdout + r.stderr).strip()[:120]))
    print("trirv_cc 数组退化指针算术契约：%d PASS / %d FAIL" % (ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
