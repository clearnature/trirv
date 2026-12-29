"""C11 `_Complex` 真语义契约（M6 第三刀，2026-12-29；取代 W4.1d A1 拒绝锁）。
M6-pending §62：A1 显式拒 7 例转真支持。实现 = P5 载体复活（struct __trv_complex
{re@0,im@9}）+ 复数四则（分量合成树走 double F 路径精确算术）+ __real__/__imag__ +
全局/局部/typedef/数组/按值参数返回/聚合体初始化全形态。
实现见 cc/fe_c/fe_c.c（解析/载体）与 cc/cg/be_cg_eval.c（complex_eval_into/__cx_scratch）。
"""
import os
import sys

import _bootstrap  # noqa: F401

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CC = os.path.join(ROOT, "cc", "bin", "trirv_cc")
CVM = os.path.join(ROOT, "vm", "bin", "trirv_vm")

CASES = [
    ("sizeof/对齐",
r'''
int main(void){
  _Complex double z;
  _Complex double a[2];
  /* trit-40：double=8 tryte → 载体 16 tryte（re@0/im@8） */
  if (sizeof(z) != 16) return 1;
  if (sizeof(a) != 32) return 2;
  if ((char*)&a[1] - (char*)&a[0] != 16) return 3;
  return 0;
}
''', 0),
    ("初始化与虚实读",
r'''
int main(void){
  _Complex double z = {1, -3};
  if (__real__ z != 1) return 1;
  if (__imag__ z != -3) return 2;
  return 7;
}
''', 7),
    ("复数加法",
r'''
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
    ("复数减法",
r'''
int main(void){
  _Complex double a = {1, 2};
  _Complex double b = {3, 4};
  _Complex double c;
  c = a - b;
  if (__real__ c != -2 || __imag__ c != -2) return 1;
  return 9;
}
''', 9),
    ("虚实写回",
r'''
int main(void){
  _Complex double z = {0, 0};
  __real__ z = 5;
  __imag__ z = 7;
  return (int)(__real__ z * 10 + __imag__ z);
}
''', 57),
    ("按值参数与返回",
r'''
_Complex double addc(_Complex double x, _Complex double y){ return x + y; }
int main(void){
  _Complex double a = {1, 2};
  _Complex double b = {10, 20};
  _Complex double c = addc(a, b);
  if (__real__ c != 11 || __imag__ c != 22) return 1;
  return 3;
}
''', 3),
    ("复数数组",
r'''
int main(void){
  _Complex double a[2];
  __real__ a[1] = 5;
  __imag__ a[1] = 6;
  return (int)(__real__ a[1] * 10 + __imag__ a[1]);
}
''', 56),
    ("double _Complex 拼写",
r'''
int main(void){
  double _Complex z = {2, 3};
  if (sizeof(z) != 16) return 1;
  return (int)(__real__ z + __imag__ z);
}
''', 5),
    ("指针解引用",
r'''
int main(void){
  _Complex double z = {1, 2};
  _Complex double *p = &z;
  if (__real__ *p != 1 || __imag__ *p != 2) return 1;
  return 4;
}
''', 4),
    ("拷贝独立",
r'''
int main(void){
  _Complex double a = {1, 2};
  _Complex double b = a;
  a = (a + a);
  if (__real__ b != 1 || __imag__ b != 2) return 1;
  if (__real__ a != 2 || __imag__ a != 4) return 2;
  return 8;
}
''', 8),
    ("agg static_complex_scalar",
r'''
_Complex double mat_static_cx = { 1, 2 };
int main(void){ return (int)__real__ mat_static_cx * 10 + (int)__imag__ mat_static_cx; }
''', 12),
    ("agg static_complex_nested",
r'''
struct CXH { _Complex double z; };
static struct CXH mat_static_cx_nested = (struct CXH){ { 3, 4 } };
int main(void){ return (int)__real__ mat_static_cx_nested.z * 10 + (int)__imag__ mat_static_cx_nested.z; }
''', 34),
    ("agg static_complex_array",
r'''
static _Complex double mat_static_cx_array[2] = { { 1, 2 }, { 3, 4 } };
int main(void){ return (int)__real__ mat_static_cx_array[0] * 10 + (int)__imag__ mat_static_cx_array[0]
         + (int)__real__ mat_static_cx_array[1] * 10 + (int)__imag__ mat_static_cx_array[1]; }
''', 46),
    ("agg bnd static_complex_sibling",
r'''
struct CXD { _Complex double z; int tail; };
static struct CXD mat_static_cx_sibling = { { 1, 2 }, 3 };
int main(void){ return (int)__real__ mat_static_cx_sibling.z * 100 + (int)__imag__ mat_static_cx_sibling.z * 10
         + (int)mat_static_cx_sibling.tail; }
''', 123),   # re*100 + im*10 + tail = 1*100 + 2*10 + 3
    ("agg bnd static_complex_union",
r'''
union CXU { _Complex double z; int tag; };
static union CXU mat_static_cx_union = { .z = { 2, 5 } };
int main(void){ return (int)__real__ mat_static_cx_union.z * 10 + (int)__imag__ mat_static_cx_union.z; }
''', 25),
    ("agg bnd local_static_complex",
r'''
int main(void){ static _Complex double z = { 5, 6 };
    return (int)__real__ z * 10 + (int)__imag__ z; }
''', 56),
]

def main():
    import subprocess
    from _build_cache import build_host_cc
    cc = build_host_cc()
    d = _bootstrap.run_dir()
    bad = 0
    for i, item in enumerate(CASES):
        tag, src, want = item[0], item[1], item[2]
        cf = os.path.join(d, "cx_%d.c" % i)
        trv = os.path.join(d, "cx_%d.trv" % i)
        if os.path.exists(trv):
            os.remove(trv)
        with open(cf, "w", encoding="utf-8") as fp:
            fp.write(src)
        env = dict(os.environ)
        env["TRV_COMPACT"] = "1"
        r = subprocess.run([CC, "-I", os.path.join(ROOT, "cpp", "c", "port"),
                            os.path.relpath(cf, ROOT), os.path.relpath(trv, ROOT)],
                           cwd=ROOT, capture_output=True, text=True, timeout=180,
                           env=env)
        if r.returncode != 0:
            bad += 1
            print("FAIL %s: 编译 rc=%d %s" % (tag, r.returncode, (r.stderr or "")[-160:]))
            continue
        r2 = subprocess.run([CVM, trv, "-"], capture_output=True, text=True, timeout=120)
        got = None
        for l in r2.stderr.split():
            if l.startswith("exit="):
                got = int(l.split("=")[1])
        ok = got == want
        bad += 0 if ok else 1
        print(("PASS %s: exit=%d (want %d)" % (tag, got, want)) if ok else
              "FAIL %s: exit=%r want %d" % (tag, got, want))
    print("trirv_cc _Complex 真语义（M6 第三刀）：%d PASS / %d FAIL" % (len(CASES) - bad, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
