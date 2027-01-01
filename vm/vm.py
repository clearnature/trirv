"""兼容入口：TriRV40 参考 VM 引擎已迁移到 vm/core/vm.py。

保留本文件以兼容既有 `import vm.vm`/工具路径引用；执行实现只有一份，
位于 vm/core/vm.py。目标绑定入口见 vm/targets/<profile>/vm.py。
"""
from .core.vm import *  # noqa: F401,F403
