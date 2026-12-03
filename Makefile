# TriRV self-host canonical build entry (manifest-driven).
# 所有 flags / 源文件顺序 / 库清单来自 tools/selfhost_manifest.json；
# 本文件只定义 stage 路径与入口，不允许在这里手写编译参数。

SHELL := /bin/sh
PY ?= python3
BUILD := ./build_selfhost.sh

VM ?= vm/bin/trirv_vm
FASTVM ?= tmp/probe/trirv_vm_fast
VM_DEBUG ?= tmp/probe/trirv_vm_dbg
SEED ?= tmp/probe/nc_v25_exact3.trv
STAGE1 ?= tmp/probe/stage1y.trv
STAGE2 ?= tmp/probe/stage2y.trv
STAGE3 ?= tmp/probe/stage3y.trv
PARALLEL_OUT ?= tmp/probe/parallel.trv

.PHONY: help manifest-check check smoke stage1 stage2 stage3 compare12 fixedpoint parallel watch gate vm-debug native-selfhost native-selfhost-clean

help:
	@echo "make manifest-check   validate tools/selfhost_manifest.json + source paths"
	@echo "make check            preflight compiler/VM/sources/includes"
	@echo "make smoke            tiny end-to-end driver build (sandbox/output check)"
	@echo "make stage1           SEED -> STAGE1"
	@echo "make stage2           STAGE1 -> STAGE2"
	@echo "make stage3           STAGE2 -> STAGE3"
	@echo "make compare12        STAGE1 vs STAGE2 segment diff"
	@echo "make fixedpoint       STAGE2 vs STAGE3 byte compare"
	@echo "make parallel         SEED -> PARALLEL_OUT（17 TU 并行 TRVOBJ 链接）"
	@echo "make watch PID=...    live per-file progress watcher"
	@echo "make vm-debug         build VM with guest breakpoints (tmp/probe/trirv_vm_dbg)"
	@echo "make native-selfhost  TinyCC mob native ARM64 3-stage bootstrap"
	@echo "make gate             full test gate"

manifest-check:
	@$(PY) -m json.tool tools/selfhost_manifest.json >/dev/null
	@$(BUILD) --compiler $(SEED) --vm $(VM) --check

check:
	@$(BUILD) --compiler $(SEED) --vm $(VM) --check

smoke:
	@$(BUILD) --manifest tools/selfhost_manifest_smoke.json \
	  --compiler $(STAGE1) --out tmp/probe/driver_smoke.trv \
	  --vm $(FASTVM) --progress 2 --no-cache

stage1:
	@$(BUILD) --compiler $(SEED) --out $(STAGE1) --vm $(FASTVM)

stage2:
	@$(BUILD) --compiler $(STAGE1) --out $(STAGE2) --vm $(FASTVM)

stage3: stage2
	@$(BUILD) --compiler $(STAGE2) --out $(STAGE3) --vm $(FASTVM)

compare12:
	@$(PY) tools/selfhost_diff.py $(STAGE1) $(STAGE2)

fixedpoint: stage3
	@$(BUILD) --compare $(STAGE2) $(STAGE3) --compiler $(SEED) --vm $(FASTVM)

parallel:
	@$(BUILD) --parallel --compiler $(SEED) --out $(PARALLEL_OUT) --vm $(FASTVM)

watch:
	@test -n "$(PID)" || { echo "usage: make watch PID=<vm-pid>"; exit 2; }
	@$(BUILD) --watch-pid $(PID)

vm-debug:
	@clang -O3 -march=native -fopenmp -I. -Ifloat \
	  -DTRIRV_NOPRUN -DTRIRV_LOADFAST -DTRIRV_ARITHFAST \
	  -o $(VM_DEBUG) vm/trirv_vm.c

native-selfhost:
	@./build_native_selfhost.sh

native-selfhost-clean:
	@./build_native_selfhost.sh --clean

gate:
	@$(PY) tests/run_all_tests.py
