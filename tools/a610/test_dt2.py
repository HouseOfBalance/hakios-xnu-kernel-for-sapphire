"""Regenerate the offline model inputs and check them against the saved board."""
import hashlib,json,sys,struct
from pathlib import Path
sys.path.insert(0,sys.argv[1])
from Library.OcDeviceTreeLib import parse_dtb
from resources import extract,header
out=Path(sys.argv[3])
raw=Path(sys.argv[2]).read_bytes()
saved=json.loads((out.parent/'a610.json').read_text())
assert hashlib.sha256(raw).hexdigest()==saved['dtb_sha256']
r=extract(parse_dtb(raw))
assert r['chipid']==saved['chipid']=='0x06010001'
assert r['parents']==['pm6125_s3_level','pm6125_s5_level']
assert r['rails']==['gpu_cx_gdsc','gpu_gx_gdsc']
assert r['provider_order']==['qcom,rpmcc-khaje','qcom,khaje-gcc','qcom,khaje-gpucc']
assert r['slot']==[0,1,2,3,4,5,6,7,3,4,6,8]
assert r['order']==[7,2,4,9,11,0,1,3,5,6,8,10]
assert r['requires'][7]==0 and r['requires'][2]==128
assert r['requires'][0]==sum(1<<i for i in [7,2,4,9,11])
def pack(*args): return struct.pack('>'+len(args)*'I',*args)
for case in range(7):
    tree=parse_dtb(raw)
    g=tree.find('/soc/qcom,kgsl-3d0')
    providers={n.cell('phandle'):n for _,n in tree.walk() if n.cell('phandle')}
    cc=providers[g.cells('clocks')[0]]
    gx=providers[g.cell('vdd-supply')]
    if case==0: gx.props.pop('parent-supply')
    if case==1: cc.props['clocks']=pack(cc.cell('phandle'),0)
    if case==2: cc.props['clocks']=pack(0x12345678,42)
    if case==3: cc.props['vdd_mx-supply']=pack(0)
    if case==4: g.props['clocks']=g.props['clocks'][:-4]
    if case==5: gx.props['status']=b'disabled\0'
    if case==6: providers[cc.cell('vdd_mx-supply')].props['status']=b'disabled\0'
    try: extract(tree)
    except ValueError: pass
    else: raise AssertionError(case)
r['dtb_sha256']=saved['dtb_sha256']
(out/'resources.json').write_text(json.dumps(r,indent=2)+'\n',encoding='utf8')
target=Path(__file__).with_name('resources.h')
generated=header(r).encode()
if target.exists(): assert target.read_bytes()==generated,'unexpected DTB or header'
else: target.write_bytes(generated)
print('PASS DTB Khaje 2 rails, 12 clock references / 9 unique gates, 3 providers, 7 negative profiles')
