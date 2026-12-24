#!/usr/bin/env python3
"""W4.1d A1：`_Complex` 显式拒绝锁（2026-12-24；取代原 P5 `_Complex` 10 项成功契约）。

蓝图 A-4 裁决 A1：撤销 P5 复数子集（真语义留 Month 4–6 tricpp 轨）。编译器在解析类型说明符时
遇到 `_Complex`（`_Complex double` / `double _Complex` / `_Complex float` / `float _Complex` /
`_Complex long double` / `long double _Complex`）必须响亮拒绝：非零退出、诊断含
`UNSUPPORTED: _Complex`、不产出产物。

用例 = 原 P5 10 项（now 反例）+ 从 `tests/matrix/aggregate_init.c` 迁出的 6 个 `_Complex`
聚合体初始化形态（A-3 对码：这 6 个函数原为 legacy 编译通过，A1 后改为显式拒绝断言）。
"""
import os
import subprocess
import sys

import _bootstrap

ROOT = _bootstrap._R
VM = os.path.join(ROOT, "vm/bin/trirv_vm")
NEEDLE = "UNSUPPORTED: _Complex"

REJECT_CASES = [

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

    # ---- 从 tests/matrix/aggregate_init.c 迁出的 6 个 _Complex 聚合体初始化形态（A1 显式拒绝）----
    ("agg static_complex_scalar", r'''
_Complex double mat_static_cx = { 1, 2 };
int main(void){ return (int)__real__ mat_static_cx * 10 + (int)__imag__ mat_static_cx; }
'''),
    ("agg static_complex_nested", r'''
struct CXH { _Complex double z; };
static struct CXH mat_static_cx_nested = (struct CXH){ { 3, 4 } };
int main(void){ return (int)__real__ mat_static_cx_nested.z * 10 + (int)__imag__ mat_static_cx_nested.z; }
'''),
    ("agg static_complex_array", r'''
static _Complex double mat_static_cx_array[2] = { { 1, 2 }, { 3, 4 } };
int main(void){ return (int)__real__ mat_static_cx_array[0] * 10 + (int)__imag__ mat_static_cx_array[0]
         + (int)__real__ mat_static_cx_array[1] * 10 + (int)__imag__ mat_static_cx_array[1]; }
'''),
    ("agg bnd static_complex_sibling", r'''
struct CXD { _Complex double z; int tail; };
static struct CXD mat_static_cx_sibling = { { 1, 2 }, 3 };
int main(void){ return (int)__real__ mat_static_cx_sibling.z * 100 + (int)__imag__ mat_static_cx_sibling.z * 10
         + (int)mat_static_cx_sibling.tail; }
'''),
    ("agg bnd static_complex_union", r'''
union CXU { _Complex double z; int tag; };
static union CXU mat_static_cx_union = { .z = { 2, 5 } };
int main(void){ return (int)__real__ mat_static_cx_union.z * 10 + (int)__imag__ mat_static_cx_union.z; }
'''),
    ("agg bnd local_static_complex", r'''
int main(void){ static _Complex double z = { 5, 6 };
    return (int)__real__ z * 10 + (int)__imag__ z; }
'''),
]


def main():
    from _build_cache import build_host_cc
    cc = build_host_cc()
    d = _bootstrap.run_dir()
    bad = 0
    for i, item in enumerate(REJECT_CASES):
        tag, src = item[0], item[1]
        cf = os.path.join(d, "cx_%d.c" % i)
        trv = os.path.join(d, "cx_%d.trv" % i)
        if os.path.exists(trv):
            os.remove(trv)
        with open(cf, "w", encoding="utf-8") as fp:
            fp.write(src)
        r = subprocess.run([cc, os.path.relpath(cf, ROOT), os.path.relpath(trv, ROOT)],
                           cwd=ROOT, capture_output=True, text=True, timeout=180)
        err = (r.stdout or "") + (r.stderr or "")
        ok = r.returncode != 0 and NEEDLE in err and not os.path.exists(trv)
        bad += 0 if ok else 1
        print("PASS %s: 显式拒绝 rc=%d「%s」无产物" % (tag, r.returncode, NEEDLE) if ok else
              "FAIL %s: rc=%d artifact=%s diag=%s" % (tag, r.returncode, os.path.exists(trv), err.strip()[-180:]))
    print("trirv_cc _Complex 显式拒绝（W4.1d A1）：%d PASS / %d FAIL" % (len(REJECT_CASES) - bad, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
