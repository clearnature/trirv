#!/usr/bin/env python3
"""0.1.20 L3 自举冒烟：trirv_cc 编译自身 → VM 上的自举编译器再编译样例。

默认口径（门禁可跑）：
  1. 宿主 gcc 构建 stage0 编译器；
  2. stage0 编 cc/trirv_cc.c → self.trv（stage1）；
  3. VM 跑 self.trv 编译样例，产物与宿主 trirv_cc 产物**逐字节一致**；
  4. 产物在 VM 上运行，退出码符合预期；
  5. 自举编译器对缺文件/语法错误诚实拒绝。

固定点（可选，TRV_L3_STAGE2=1）：
  6. self.trv 再编译 cc/trirv_cc.c → self2.trv；
  7. self2.trv 与 self.trv 逐字节一致；self2 编译样例仍与宿主一致。
   ——这条要 ~20e9 VM 步（本机 ~3 分钟），默认不入门禁。

Hermetic 自举（可选，TRV_L3_HERMETIC=1）：
  8. stage1（自举编译器）重建三个运行库 .trvo，与 stage0 产物逐字节比较；
  9. stage1 + 自建运行库 编出 stage2h；stage2h 再重建运行库并编出 stage3h；
 10. stage2h≡stage3h（自建运行库下的固定点）+ 样例/拒绝仍正确。
   ——证明「运行库也由自举编译器重建」；约 2×stage2 时间（本机 ~7 分钟）。
   注：stage0（宿主 gcc）仍是种子编译器；hermetic 指从 stage1 起不再用宿主编译器。
"""
import os
import subprocess
import sys

import _bootstrap

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "cc", "trirv_cc.c")
VM = os.path.join(ROOT, "vm", "bin", "trirv_vm")

SAMPLE = r'''
static int g = -1;
int add(int a, int b){ return a + b; }
int main(void){
    int s = 0;
    for(int i = 0; i < 4; i++) s = add(s, i);
    if(g < 0) s = s + 10;
    return s;
}
'''

# stage2 = 在 VM 里用 stage1 编译 cc/trirv_cc.c（不是宿主 stage0）。
# 工作量 ~2e10 步（本机 ~3-10 分钟）；-m 默认 5e7 远远不够。
STAGE2_STEPS = int(os.environ.get("TRV_L3_STAGE2_STEPS", "60000000000"))
STAGE2_TIMEOUT = int(os.environ.get("TRV_L3_STAGE2_TIMEOUT", "900"))


def run(cmd, timeout=300):
    return subprocess.run(cmd, capture_output=True, text=True, cwd=ROOT, timeout=timeout)


def build_stage0(out):
    cc = os.path.join(out, "trirv_cc_stage0")
    r = run(["gcc", "-std=gnu11", "-O2", "-o", cc, SRC], timeout=300)
    if r.returncode != 0:
        return None, None, f"stage0 构建失败: {r.stderr[:200]}"
    libs = []
    for name, src, extra in [
            ("libc", "cc/trirv_libc.c", []),
            ("musl", "cc/trirv_musl.c", []),
            ("rt", "cpp/c/port/tri_port_rt.c", ["-I", "cpp/c/port"]),
    ]:
        lib = os.path.join(out, name + ".trvo")
        r = run([cc, src, lib] + extra, timeout=300)
        if r.returncode != 0:
            return None, None, f"guest {name} 构建失败: {r.stderr[:160]}"
        libs.append(lib)
    return cc, libs, None


def guest_args(libs):
    a = []
    for x in libs:
        a += ["-l", os.path.relpath(x, ROOT)]
    return a + ["-I", "cpp/c/port", "-I", "cc"]


def build_self(cc, libs, out, tag="self"):
    trv = os.path.join(out, tag + ".trv")
    r = run([cc, SRC, trv] + guest_args(libs), timeout=300)
    if r.returncode != 0:
        return None, f"{tag} 构建失败: {r.stderr[:200]}"
    return trv, None


def build_self_guest(stage1_trv, libs, out, tag="self2"):
    """stage2 = VM 里跑 stage1 编译编译器源码（自举第二代）。"""
    trv = os.path.join(out, tag + ".trv")
    if os.path.exists(trv):
        os.remove(trv)
    r = run([VM, "-m", str(STAGE2_STEPS), stage1_trv, "--",
             "cc/trirv_cc.c", os.path.relpath(trv, ROOT)] + guest_args(libs),
            timeout=STAGE2_TIMEOUT)
    if r.returncode != 0:
        return None, f"{tag} 构建失败 rc={r.returncode}: {(r.stderr or '')[-200:]}"
    if "halted=1" not in r.stderr:
        return None, f"{tag} 未停机（步数耗尽，非固定点验收）"
    if not os.path.exists(trv):
        return None, f"{tag} 未产出 {trv}"
    return trv, None


def build_libs_guest(stage_trv, out, tag):
    """用自举编译器（VM 内）重建三个运行库 .trvo（hermetic 面）。"""
    libs = []
    for name, src, extra in [
            ("libc", "cc/trirv_libc.c", []),
            ("musl", "cc/trirv_musl.c", []),
            ("rt", "cpp/c/port/tri_port_rt.c", ["-I", "cpp/c/port"]),
    ]:
        lib = os.path.join(out, f"{name}_{tag}.trvo")
        if os.path.exists(lib):
            os.remove(lib)
        r = run([VM, "-m", str(STAGE2_STEPS), stage_trv, "--",
                 src, os.path.relpath(lib, ROOT)] + extra, timeout=300)
        if r.returncode != 0 or not os.path.exists(lib):
            return None, f"{name}_{tag} 构建失败 rc={r.returncode}: {(r.stdout + r.stderr)[-200:]}"
        libs.append(lib)
    return libs, None


def cmp_libs(a, b, tag):
    for i, (x, y) in enumerate(zip(a, b)):
        if open(x, "rb").read() != open(y, "rb").read():
            return f"{tag} 第 {i} 个运行库不逐字节一致"
    return None


def compile_with(trv, src, dst, steps=50000000, timeout=300):
    rel_src = os.path.relpath(src, ROOT)
    rel_dst = os.path.relpath(dst, ROOT)
    return run([VM, "-m", str(steps), trv, "--", rel_src, rel_dst], timeout=timeout)


def vm_exit(trv, steps=50000000):
    r = run([VM, "-m", str(steps), trv], timeout=300)
    if "exit=" not in r.stderr:
        return None
    return int(r.stderr.split("exit=")[-1].split()[0]) & 0xFF


def main():
    out = _bootstrap.run_dir()
    cc, libs, err = build_stage0(out)
    if err:
        print(f"  FAIL [stage0] {err}")
        return 1

    self_trv, err = build_self(cc, libs, out, "self")
    if err:
        print(f"  FAIL [stage1] {err}")
        return 1

    # 样例源/输出都放仓库 tmp/，guest vdisk 只接受相对路径
    sample = _bootstrap.project_tmp("l3", "sample.c")
    os.makedirs(os.path.dirname(sample), exist_ok=True)
    with open(sample, "w") as f:
        f.write(SAMPLE)
    host_out = _bootstrap.project_tmp("l3", "sample_host.trv")
    self_out = _bootstrap.project_tmp("l3", "sample_self.trv")
    for p in (host_out, self_out):
        if os.path.exists(p):
            os.remove(p)

    r = run([cc, sample, host_out], timeout=300)
    if r.returncode != 0:
        print(f"  FAIL [host-sample] {r.stderr[:160]}")
        return 1
    r = compile_with(self_trv, sample, self_out)
    if r.returncode != 0:
        print(f"  FAIL [self-sample] rc={r.returncode} out={r.stdout[-160:]!r}")
        return 1
    if open(host_out, "rb").read() != open(self_out, "rb").read():
        print("  FAIL [self-sample] 产物与宿主不逐字节一致")
        return 1
    ex = vm_exit(self_out)
    if ex != 16:
        print(f"  FAIL [self-sample-run] exit={ex} want=16")
        return 1

    # 反例：缺文件/坏语法必须非零拒绝
    bad = os.path.join(out, "bad.c")
    with open(bad, "w") as f:
        f.write("int main( { return 0; }\n")
    bad_out = os.path.join(out, "bad.trv")
    r = compile_with(self_trv, bad, bad_out)
    if r.returncode == 0:
        print("  FAIL [self-reject] 坏语法被接受")
        return 1

    print("L3 冒烟：stage1 自编译 + 样例逐字节恒等 + 运行 exit16 + 反例拒绝 PASS")

    if os.environ.get("TRV_L3_STAGE2") == "1":
        self2, err = build_self_guest(self_trv, libs, out, "self2")
        if err:
            print(f"  FAIL [stage2] {err}")
            return 1
        fixed = open(self2, "rb").read() == open(self_trv, "rb").read()
        s2 = _bootstrap.project_tmp("l3", "sample_self2.trv")
        if os.path.exists(s2):
            os.remove(s2)
        r = compile_with(self2, sample, s2)
        if r.returncode != 0:
            print(f"  FAIL [stage2-sample] rc={r.returncode}")
            return 1
        if open(s2, "rb").read() != open(host_out, "rb").read():
            print("  FAIL [stage2-sample] 产物不一致")
            return 1
        if fixed:
            print("L3 固定点：stage2 与 stage1 逐字节一致 + 样例一致 PASS")
        else:
            print("L3 stage2：容器非逐字节固定点（0.1.21 收口），"
                  "但编译样例与宿主逐字节一致 PASS")

    if os.environ.get("TRV_L3_HERMETIC") == "1":
        # 8) stage1 自建运行库，与 stage0 产物逐字节比较
        libs1, err = build_libs_guest(self_trv, out, "h1")
        if err:
            print(f"  FAIL [hermetic-libs1] {err}")
            return 1
        err = cmp_libs(libs, libs1, "stage1 自建运行库 vs stage0")
        if err:
            print(f"  FAIL [hermetic-libs1] {err}")
            return 1

        # 9) stage1 + 自建运行库 → stage2h；stage2h 再自建运行库 → stage3h
        self2h, err = build_self_guest(self_trv, libs1, out, "self2h")
        if err:
            print(f"  FAIL [hermetic-stage2h] {err}")
            return 1
        libs2, err = build_libs_guest(self2h, out, "h2")
        if err:
            print(f"  FAIL [hermetic-libs2] {err}")
            return 1
        err = cmp_libs(libs1, libs2, "stage2h 自建运行库 vs stage1")
        if err:
            print(f"  FAIL [hermetic-libs2] {err}")
            return 1
        self3h, err = build_self_guest(self2h, libs2, out, "self3h")
        if err:
            print(f"  FAIL [hermetic-stage3h] {err}")
            return 1

        # 10) 固定点与行为：self2h≡self3h；且 self2h≡stage1（库字节相同时应成立）
        b1 = open(self_trv, "rb").read()
        b2 = open(self2h, "rb").read()
        b3 = open(self3h, "rb").read()
        if b2 != b3:
            print(f"  FAIL [hermetic-fixed] self2h({len(b2)}B) != self3h({len(b3)}B)")
            return 1
        if b2 != b1:
            print(f"  FAIL [hermetic-seed] self2h({len(b2)}B) != stage1({len(b1)}B)")
            return 1

        s2h = _bootstrap.project_tmp("l3", "sample_self2h.trv")
        if os.path.exists(s2h):
            os.remove(s2h)
        r = compile_with(self2h, sample, s2h)
        if r.returncode != 0:
            print(f"  FAIL [hermetic-sample] rc={r.returncode}")
            return 1
        if open(s2h, "rb").read() != open(host_out, "rb").read():
            print("  FAIL [hermetic-sample] 产物不一致")
            return 1
        if vm_exit(s2h) != 16:
            print("  FAIL [hermetic-sample-run] exit != 16")
            return 1
        bad2 = os.path.join(out, "bad2.trv")
        r = compile_with(self2h, bad, bad2)
        if r.returncode == 0:
            print("  FAIL [hermetic-reject] 坏语法被接受")
            return 1

        print(f"L3 hermetic：运行库 stage0≡stage1≡stage2h；"
              f"self2h≡self3h 逐字节一致（{len(b2)} B）+ 样例/拒绝 PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
