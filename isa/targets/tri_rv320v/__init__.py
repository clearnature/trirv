"""TriRV320V：320-trit（8×40）向量 Profile（规划，未实现）。"""
from ..spec import ProfileSpec

PROFILE = ProfileSpec(
    id="tri_rv320v",
    name="TriRV320V",
    width_family=320,
    xlen_trit=320,
    word_trytes=64,
    nreg=32,
    extension_modules=("TriRV40A", "TriRV80", "TV（64 B base-243）", "512-bit SIMD"),
    privilege_modes=("M", "U", "S", "H", "VS", "VU"),
    implementation_status="planned",
    vm_available=False,
    pending_fields=("TV 向量寄存器/指令格式", "320-trit 数据通路", "向量 ABI"),
    notes="P0-1 D4（2027-01-02 用户批复）：仅冻结名称/字段/规划，后置独立项目；TV 向量寄存器/指令格式待独立 ADR；规范表为 TriRV40A/80 + TV（64 B base-243）512-bit SIMD 对标；当前无 TV/向量实现。",
)
