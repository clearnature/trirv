"""TriRV640V：640-trit（16×40）向量 Profile（规划，未实现）。"""
from ..spec import ProfileSpec

PROFILE = ProfileSpec(
    id="tri_rv640v",
    name="TriRV640V",
    width_family=640,
    xlen_trit=640,
    word_trytes=128,
    nreg=32,
    extension_modules=("TriRV80", "TV（128 B base-243）", "1024-bit GPU/SIMT"),
    privilege_modes=("M", "U", "S", "H", "VS", "VU"),
    implementation_status="planned",
    vm_available=False,
    pending_fields=("TV 向量寄存器/指令格式", "640-trit 数据通路", "GPU/SIMT ABI"),
    notes="规范表为 TriRV80 + TV（128 B base-243）1024-bit GPU/SIMT 对标；当前无 TV/向量实现。",
)
