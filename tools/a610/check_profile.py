"""Test only the archived, pre-existing DTB. This script never opens a device."""
import json,sys,struct,hashlib
from pathlib import Path
sys.path.insert(0,sys.argv[1])
from Library.OcDeviceTreeLib import parse_dtb
from profile610 import inspect
raw=Path(sys.argv[2]).read_bytes()
root=parse_dtb(raw)
p=inspect(root)
assert p['chipid']=='0x06010001' and p['model']=='Adreno610v2'
assert p['gpu']['kgsl_3d0_reg_memory']==[0x5900000,0x90000]
assert p['smmu']['base']==[0x59a0000,0x10000] and p['irq_spi']==177
assert len(p['clocks'])==12 and 'gmu_clk' in p['clocks']
assert p['user_context']==[0,1] and p['hardware_enabled'] is False
p['dtb_sha256']=hashlib.sha256(raw).hexdigest()
for path,key,bad in [
    ('qcom,kgsl-3d0','qcom,chipid',struct.pack('>I',0x06060000)),
    ('qcom,kgsl-3d0','reg',b''),
    ('qcom,kgsl-3d0','clock-names',b'core_clk\0'),
    ('qcom,kgsl-3d0','status',b'disabled\0'),
    ('kgsl-smmu','phandle',struct.pack('>I',12345)),
    ('qcom,kgsl-iommu/gfx3d_user','iommus',b'')]:
    root=parse_dtb(raw)
    root.find('/soc/'+path).props[key]=bad
    try: inspect(root)
    except ValueError: pass
    else: raise AssertionError(key)
Path(sys.argv[3]).write_text(json.dumps(p,indent=2)+'\n',encoding='utf-8')
print('PASS archived Sapphire DTB, 12 clocks, user context, 6 negative cases')
