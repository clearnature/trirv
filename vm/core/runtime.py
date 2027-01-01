"""VM 目标运行时：从 isa.targets 读取 Profile，并创建对应执行实例。

当前阶段（P1-6 第一批）只完成目录/目标描述/入口与 TriRV40G 兼容绑定：
  - 目标事实单一真源：isa/targets/<id>；
  - 共享入口：vm/core；
  - Profile 入口：vm/targets/<id>/vm.py；
  - TriRV40G 复用 vm/core/vm.py（TriRV40 子集；vm/vm.py 是兼容入口），其余 Profile 明确拒绝，
    不把尚未实现的目标伪装成可运行。
"""
from __future__ import annotations

import importlib

from isa.targets import (
    ProfileSpec,
    TARGET_IDS,
    UnknownProfileError,
    get_profile,
    list_profiles,
)

from .errors import ProfileNotImplementedError, UnknownTargetError


# 仅登记已有执行后端的 Profile；未列出的 Profile 必须由目录/文档明确标为 planned。
_BACKENDS = {
    "tri_rv40g": "legacy_tri_rv40",
}


def list_targets():
    """返回按规范顺序排列的 7 个 ProfileSpec。"""
    return list_profiles()


def get_target(target):
    """按稳定 ID 或规范名取 ProfileSpec；未知目标抛 UnknownTargetError。"""
    try:
        return get_profile(target)
    except UnknownProfileError as exc:
        raise UnknownTargetError(str(exc)) from exc


def backend_for(target):
    """返回 Profile 当前绑定的 VM 后端名；未实现返回 None。"""
    profile = get_target(target)
    return _BACKENDS.get(profile.id)


def target_available(target):
    """该 Profile 当前是否有可实例化的 VM 后端。"""
    profile = get_target(target)
    return bool(profile.vm_available and profile.id in _BACKENDS)


def create_vm(target, *args, **kwargs):
    """创建指定 Profile 的 VM 实例。

    本批只有 tri_rv40g 可实例化（复用现有 TriRV40 Python VM）；未实现的
    Profile 抛出 ProfileNotImplementedError，调用方不得静默降级到 TriRV40。
    """
    profile = get_target(target)
    backend = _BACKENDS.get(profile.id)
    if not profile.vm_available or backend is None:
        raise ProfileNotImplementedError(
            f"{profile.name}（{profile.id}）的 VM 尚未实现："
            f"当前仅 TriRV40G 可用（TriRV40 已实现子集，状态={profile.implementation_status}）；"
            "目标语义与缺口见 docs/isa/trirv-isa-spec-v1.0.md §12 与 "
            "docs/ADR-61-multitarget-family-architecture.md D-61-F。")
    if backend != "legacy_tri_rv40":
        raise ProfileNotImplementedError(
            f"{profile.name} 绑定了未知 VM 后端 {backend!r}")
    # 延迟导入：避免 vm 包初始化时 legacy 模块与 core 的循环导入。
    legacy = importlib.import_module("vm.core.vm")
    cpu = legacy.VM(*args, **kwargs)
    # 给实例挂上目标身份，便于测试/诊断；不改变 legacy 执行语义。
    cpu.profile = profile
    return cpu


__all__ = [
    "TARGET_IDS",
    "ProfileSpec",
    "backend_for",
    "create_vm",
    "get_target",
    "list_targets",
    "target_available",
]
