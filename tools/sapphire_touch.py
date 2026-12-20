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
    require(parent and parent.enabled() and parent.cells('reg')==profile['bus_reg']
            and parent.compatible()==['qcom,i2c-geni'],'GENI I2C')
    # The capture omits clock-frequency. 400 kHz is the driver's test
    # timing, not a measurement. Refuse a conflicting explicit rate.
    if 'clock-frequency' in parent.props:
        require(parent.props['clock-frequency']==struct.pack('>I',400000),'SE2 rate')
    candidates=[c for c in parent.children if c.enabled() and panel in c.cells('panel')]
    require(len(candidates)==1 and candidates[0].name=='focaltech@38','ambiguous touch')
    n=candidates[0]
    require(n.compatible()==[profile['compatible']] and n.cells('reg')==[profile['address']],'device')
    require(n.cells('focaltech,display-coords')==profile['coordinates'],'coords')
    require(n.cell('focaltech,max-touch-number')==profile['contacts'],'contacts')
    for key in ['irq','reset','avdd']:
        require(n.cells('focaltech,'+key+'-gpio')==[n.cell('interrupt-parent'),*profile[key]],key)
    require(n.cells('interrupts')==profile['irq'] and profile['hardware_enabled'] is False,'unsafe')
    nodes={v.cell('phandle'):v for _,v in tree.walk() if v.cell('phandle')}
    wrapper=nodes.get(parent.cell('qcom,wrapper-core'))
    require(wrapper and wrapper.name=='qcom,qupv3_0_geni_se@4ac0000','wrapper')
    tlmm=tree.find('/soc/pinctrl@400000')
    clock=tree.find('/soc/clock-controller@1400000')
    require(tlmm and clock and tlmm.enabled() and clock.enabled() and wrapper.enabled(),'MMIO')
    require('qcom,khaje-pinctrl' in tlmm.compatible() and 'qcom,khaje-gcc' in clock.compatible(),'Khaje')
    require(n.cell('interrupt-parent')==tlmm.cell('phandle') and tlmm.cells('interrupts')==[0,227,4],'TLMM SPI')
    require(profile['mmio']==[*tlmm.cells('reg'),*clock.cells('reg'),227,4,wrapper.cells('reg')[1]],'windows')
    for index,expected in [('0',[(80,8),(86,8),(36,8)]),('1',[(80,2),(86,2)])]:
        handles=n.cells('pinctrl-'+index)
        require(len(handles)==len(expected),'GPIO groups')
        for handle,(pin,drive) in zip(handles,expected):
            require(handle in nodes,'GPIO phandle')
            parts={c.name:c for c in nodes[handle].children}
            require('mux' in parts and 'config' in parts,'GPIO config')
            cfg=parts['config']
            require(all(g.props.get('pins')==f'gpio{pin}\0'.encode()
                        for g in (parts['mux'],cfg)) and parts['mux'].props.get('function')==b'gpio\0','GPIO mux')
            require(cfg.cell('drive-strength')==drive and
                    ('bias-pull-up' if index=='0' else 'bias-pull-down') in cfg.props,'GPIO drive')
            if pin==36: require('output-high' in cfg.props,'AVDD')
    gcc=clock.cell('phandle')
    a,b,c,d=wrapper.cells('clocks')
    e,f=parent.cells('clocks')
    require(a==c==e==gcc and wrapper.props.get('clock-names')==b'm-ahb\0s-ahb\0'
            and parent.props.get('clock-names')==b'se-clk\0','GCC')
    require(parent.cells('interrupts')==[0,329,4],'SE SPI')
    for state,function,bias in [('0',b'qup2\0','bias-disable'),('1',b'gpio\0','bias-pull-up')]:
        pins=nodes.get(parent.cell('pinctrl-'+state))
        require(pins is not None,'pinmux')
        groups={child.name:child for child in pins.children}
        require(all(groups.get(k) and groups[k].props.get('pins')==b'gpio6\0gpio7\0'
                    for k in ('mux','config')),'pins')
        require(groups['mux'].props.get('function')==function and bias in groups['config'].props
                and groups['config'].cell('drive-strength')==2,'pin mode')
    require(not any(key.endswith('-supply') for key in n.props),'unknown supply')
    require(profile['se2']==[wrapper.cells('reg')[0],b,d,f,6,7,2,329,
            profile['reset'][1],profile['avdd'][1]],'SE2 resources')
if __name__=='__main__':
    raw=Path(sys.argv[1]).read_bytes()
    profile=json.loads((repo/'device/xiaomi/sapphire/touch.json').read_text())
    validate(parse_dtb(raw),profile)
    hint=parse_dtb(raw).find(bus).props.get('qcom,i2c-touch-active')
    if hint and hint.rstrip(b'\0')!=profile['compatible'].encode():
        print('Panel and bus hint differ. Keep hardware disabled until controller ID is confirmed.')
    for node,key,value in [(device,'reg',bytes(4)),(device,'status',b'disabled\0'),
            (device,'focaltech,display-coords',bytes(16)),(device,'focaltech,max-touch-number',bytes(4)),
            (device,'interrupts',bytes(8)),(display,'qcom,dsi-default-panel',bytes(4)),
            (bus,'clocks',bytes(8)),(bus,'pinctrl-0',bytes(4)),(bus,'pinctrl-1',bytes(4)),
            (bus,'interrupts',bytes(12)),(device,'vdd-supply',bytes(4)),
            ('/soc/pinctrl@400000','reg',bytes(8)),('/soc/clock-controller@1400000','reg',bytes(8)),
            ('/soc/pinctrl@400000','interrupts',bytes(12)),(device,'pinctrl-0',bytes(12)),
            (device,'pinctrl-1',bytes(8)),(device,'interrupt-parent',bytes(4)),
            (bus+'/novatek@62','panel',struct.pack('>I',parse_dtb(raw).find(display).cell('qcom,dsi-default-panel')))]:
        tree=parse_dtb(raw)
        tree.find(node).props[key]=value
        try: validate(tree,profile)
        except ValueError: continue
        raise AssertionError(key)
    print('PASS N7 FocalTech SE2 GPIO6/7, IRQ80, reset86, AVDD36, 10 contacts, 18 negative DTBs, hardware disabled')
