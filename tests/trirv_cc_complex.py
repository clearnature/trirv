#!/usr/bin/env python3
"""P5：trirv_cc _Complex（TF45 pair）契约（RED 先行）。

覆盖 pair ABI（sizeof=18/9 对齐）、花括号虚实初始化、__real__/__imag__
读写、复数和加减、按值参数/返回、复数数组/指针、拷贝语义。
不覆盖乘除与 _Complex 标量初始化（后续批次）。
"""
import os
import subprocess
import sys

import _bootstrap

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm/bin/trirv_vm")

CASES = [
    ("sizeof/对齐", r'''
int main(void){
  _Complex double z;
  _Complex double a[2];
  if (sizeof(z) != 18) return 1;
  if (sizeof(a) != 36) return 2;
  if ((char*)&a[1] - (char*)&a[0] != 18) return 3;
  return 0;
}
''', 0),
    ("初始化与虚实读", r'''
int main(void){
  _Complex double z = {1, -3};
  if (__real__ z != 1) return 1;
  if (__imag__ z != -3) return 2;
  return 7;
}
''', 7),
    ("复数加法", r'''
int main(void){
  _Complex double a = {1, 2};
  _Complex double b = {3, 4};
  _Complex double c;
  c = a + b;
  if (__real__ c != 4) return 1;
  if (__imag__ c != 6) return 2;
  return (int)(__real__ c * 10 + __imag__ c);
}
''', 46),
    ("复数减法", r'''
int main(void){
  _Complex double a = {1, 2};
  _Complex double b = {3, 4};
  _Complex double c;
  c = a - b;
  if (__real__ c != -2 || __imag__ c != -2) return 1;
  return 9;
}
''', 9),
    ("虚实写回", r'''
int main(void){
  _Complex double z = {0, 0};
  __real__ z = 5;
  __imag__ z = 7;
  return (int)(__real__ z * 10 + __imag__ z);
}
''', 57),
    ("按值参数与返回", r'''
_Complex double addc(_Complex double x, _Complex double y){ return x + y; }
int main(void){
  _Complex double a = {1, 2};
  _Complex double b = {10, 20};
  _Complex double c = addc(a, b);
  if (__real__ c != 11 || __imag__ c != 22) return 1;
  return 3;
}
''', 3),
    ("复数数组", r'''
int main(void){
  _Complex double a[2];
  __real__ a[1] = 5;
  __imag__ a[1] = 6;
  return (int)(__real__ a[1] * 10 + __imag__ a[1]);
}
''', 56),
    ("double _Complex 拼写", r'''
int main(void){
  double _Complex z = {2, 3};
  if (sizeof(z) != 18) return 1;
  return (int)(__real__ z + __imag__ z);
}
''', 5),
    ("指针解引用", r'''
int main(void){
  _Complex double z = {1, 2};
  _Complex double *p = &z;
  if (__real__ *p != 1 || __imag__ *p != 2) return 1;
  return 4;
}
''', 4),
    ("拷贝独立", r'''
int main(void){
  _Complex double a = {1, 2};
  _Complex double b = a;
  a = (a + a);
  if (__real__ b != 1 || __imag__ b != 2) return 1;
  if (__real__ a != 2 || __imag__ a != 4) return 2;
  return 8;
}
''', 8),
]


def main():
    from _build_cache import build_host_cc
    cc = build_host_cc()
    d = _bootstrap.run_dir()
    bad = 0
    for i, (tag, src, want) in enumerate(CASES):
        cf = os.path.join(d, "cx_%d.c" % i)
        trv = os.path.join(d, "cx_%d.trv" % i)
        open(cf, "w").write(src)
        r = subprocess.run([cc, os.path.relpath(cf, ROOT),
                            os.path.relpath(trv, ROOT)],
                           cwd=ROOT, capture_output=True, text=True,
                           timeout=180)
        got = None
        if r.returncode == 0 and os.path.exists(trv):
            got = subprocess.run([VM, "-m", "100000000", trv], cwd=ROOT,
                                 capture_output=True, text=True,
                                 timeout=60).returncode
        ok = got == want
        bad += 0 if ok else 1
        print("PASS %s: exit=%d" % (tag, want) if ok else
              "FAIL %s: got=%r want=%d rc=%d %s" %
              (tag, got, want, r.returncode,
               ((r.stdout or "") + (r.stderr or ""))[-160:]))
    print("trirv_cc _Complex: %d PASS / %d FAIL" %
          (len(CASES) - bad, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
