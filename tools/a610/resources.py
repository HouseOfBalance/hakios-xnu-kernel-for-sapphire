"""Derive provider dependencies and shared clock identities from the offline DTB."""
from profile610 import inspect, require

def extract(tree):
    data=inspect(tree)
    gpu=tree.find('/soc/qcom,kgsl-3d0')
    ph={n.cell('phandle'):n for _,n in tree.walk() if n.cell('phandle')}
    def get(handle):
        obj=ph.get(handle)
        require(handle and obj and obj.enabled(),'unavailable provider')
        return obj
    def inputs(node):
        cells=node.cells('clocks')
        names=node.strings('clock-names')
        i=0
        result=[]
        for name in names:
            require(i<len(cells),name)
            provider=get(cells[i])
            count=provider.cell('#clock-cells')
            require(count in (0,1) and i+count<len(cells),'invalid specifier')
            result.append((provider,*cells[i+1:i+1+count]))
            i+=1+count
        require(i==len(cells),'clock names or cells')
        return result
    rails=[get(gpu.cell(k+'-supply')) for k in ('vddcx','vdd')]
    cx=get(rails[0].cell('parent-supply'))
    require(get(rails[1].cell('parent-supply'))==cx,'unexpected GX parent')
    clocks=inputs(gpu)
    providers=list(dict.fromkeys(c[0] for c in clocks))
    deps={p:{c[0] for c in inputs(p) if c[0] in providers} for p in providers}
    order=[]
    while len(order)<len(providers):
        ready=[p for p in providers if p not in order and deps[p].issubset(order)]
        require(ready,'clock dependency cycle')
        order.extend(ready)
    mx=get(order[-1].cell('vdd_mx-supply'))
    for p in order[1:]:
        require(get(p.cell('vdd_cx-supply'))==cx and get(p.cell('vdd_mx-supply'))==mx,'rail mismatch')
    unique=list(dict.fromkeys(clocks))
    # Providers have real parent clocks. Using all KGSL consumer votes on
    # those providers as a barrier is our simulation policy, not a DT property.
    require(data['clocks'].get('gmu_clk')==['clock-controller@5990000',4],'gmu clock')
    profile=[*data['gpu']['kgsl_3d0_reg_memory'],*data['smmu']['base'],data['irq_spi'],
             *data['user_context'],int(data['skip_init']),data['clocks']['gmu_clk'][1]]
    return dict(chipid=data['chipid'],profile=profile,rails=[n.string('regulator-name') for n in rails],
        parents=[n.string('regulator-name') for n in (cx,mx)],
        provider_order=[p.compatible()[0] for p in order],
        provider_inputs={p.compatible()[0]:p.strings('clock-names') for p in order},
        names=gpu.strings('clock-names'),slot=[unique.index(c) for c in clocks],
        gates=[[p.compatible()[0],i] for p,i in unique],
        order=sorted(range(len(clocks)),key=lambda i:order.index(clocks[i][0])),
        requires=[sum(1<<i for i,c in enumerate(clocks) if c[0] in deps[clk[0]]) for clk in clocks],
        policy='External CX/MX available, CX then GX, provider barriers, DT order within each provider. Reverse on shutdown.')

def header(profile):
    lines=['/* Generated from the archived DTB by test_dt2.py. Simulation only. */',
           '#define A610_ID '+profile['chipid']+'u',
           '#define A610_DTB_PROFILE {A610_ID,'+','.join(map(hex,profile['profile']))+'}',
           'enum { CLOCKS=12, GATES=9, ALL_CLOCKS=(1u<<CLOCKS)-1 };']
    for name in ('slot','order','requires'):
        lines.append('static const unsigned clk_'+name+'[CLOCKS]={'+
                     ','.join(map(str,profile[name]))+'};')
    return '\n'.join(lines)+'\n'
