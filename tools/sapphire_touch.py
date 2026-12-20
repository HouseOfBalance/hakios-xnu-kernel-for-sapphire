"""Check the disabled Sapphire touch profile against the saved DTB, without hardware access."""
from pathlib import Path
import sys,json,struct
repo=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(repo/'boot/opencore'))
from Library.OcDeviceTreeLib import parse_dtb
bus='/soc/qcom,qupv3_0_geni_se@4ac0000/i2c@4a88000'
device=bus+'/focaltech@38'
display='/soc/qcom,dsi-display-primary'
def validate(tree,profile):
    def require(ok,key):
        if not ok: raise ValueError(key)
    panel=tree.find(display).cell('qcom,dsi-default-panel')
    chosen=[n for _,n in tree.walk() if n.cell('phandle')==panel and n.enabled()]
    require(len(chosen)==1 and chosen[0].name==profile['panel'],'panel')
    parent=tree.find(bus)
    require(parent.enabled() and parent.cells('reg')==profile['bus_reg'],'I2C')
    candidates=[c for c in parent.children if c.enabled() and panel in c.cells('panel')]
    require(len(candidates)==1 and candidates[0].name=='focaltech@38','ambiguous touch')
    n=candidates[0]
    require(n.compatible()==[profile['compatible']] and n.cells('reg')==[profile['address']],'device')
    require(n.cells('focaltech,display-coords')==profile['coordinates'],'coords')
    require(n.cell('focaltech,max-touch-number')==profile['contacts'],'contacts')
    for key in ['irq','reset','avdd']:
        require(n.cells('focaltech,'+key+'-gpio')==[n.cell('interrupt-parent'),*profile[key]],key)
    require(n.cells('interrupts')==profile['irq'] and profile['hardware_enabled'] is False,'unsafe')
if __name__=='__main__':
    raw=Path(sys.argv[1]).read_bytes()
    profile=json.loads((repo/'device/xiaomi/sapphire/touch.json').read_text())
    validate(parse_dtb(raw),profile)
    for node,key,value in [(device,'reg',bytes(4)),(device,'status',b'disabled\0'),
            (device,'focaltech,display-coords',bytes(16)),(device,'focaltech,max-touch-number',bytes(4)),
            (device,'interrupts',bytes(8)),(display,'qcom,dsi-default-panel',bytes(4)),
            (bus+'/novatek@62','panel',struct.pack('>I',parse_dtb(raw).find(display).cell('qcom,dsi-default-panel')))]:
        tree=parse_dtb(raw)
        tree.find(node).props[key]=value
        try: validate(tree,profile)
        except ValueError: continue
        raise AssertionError(key)
    print('PASS N7 FocalTech I2C 0x38, IRQ80, reset86, AVDD36, 10 contacts, 7 negative DTBs, hardware disabled')
