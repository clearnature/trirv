"""TriRV VM 包入口。

保留既有 `import vm; vm.VM(...)` 的 TriRV40 兼容 API（实现仍在 vm/py/vm.py，
作为 TriRV40 蓝本），同时暴露多 Profile 目标运行时（vm/core 与 vm/targets）。
"""
from .vm import *  # noqa: F401,F403  # TriRV40 legacy API 兼容
from .core import (  # noqa: F401
    TARGET_IDS,
    ProfileSpec,
    ProfileNotImplementedError,
    TargetError,
    UnknownTargetError,
    backend_for,
    create_vm,
    get_target,
    list_targets,
    target_available,
)
