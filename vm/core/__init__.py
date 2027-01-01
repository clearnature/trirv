"""VM 共享目标核心（目标注册、选择与执行入口）。"""
from .errors import ProfileNotImplementedError, TargetError, UnknownTargetError
from .runtime import (
    TARGET_IDS,
    ProfileSpec,
    backend_for,
    create_vm,
    get_target,
    list_targets,
    target_available,
)

__all__ = [
    "TARGET_IDS",
    "ProfileSpec",
    "TargetError",
    "UnknownTargetError",
    "ProfileNotImplementedError",
    "backend_for",
    "create_vm",
    "get_target",
    "list_targets",
    "target_available",
]
