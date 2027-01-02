"""TriRV80：80-trit HPC Profile（规划，未实现）。"""
from ..spec import ProfileSpec

PROFILE = ProfileSpec(
    id="tri_rv80",
    name="TriRV80",
    width_family=80,
    xlen_trit=80,
    word_trytes=16,
    nreg=32,
    extension_modules=(
        "TriRV40A 超集", "80-trit satp/PTE 同构扩宽", "原生全 64 位覆盖",
        "TF80", "TB",
    ),
    privilege_modes=("M", "U", "S", "H", "VS", "VU"),
    implementation_status="planned",
    vm_available=False,
    pending_fields=("80-trit 数据通路/算术", "80-trit satp/PTE", "TF80", "TB"),
    notes="P0-1 D4（2027-01-02 用户批复）冻结 nreg=32；规范表为 TriRV40A 超集 + 原生全 64 位覆盖 + TF80；当前无 80-trit 数据通路；TB/TV/TF80 仅名称/字段/规划，全部后置独立项目；TB/TV/TF80 在 v1.0 不分配 opcode/字段语义，24/25 保留给 TB/TV，26 已属 ADR-63 长指令前缀（不归 D4）。",
)
