"""Build a dry-run resource inventory, not a register programming table."""
def require(test,what):
    if not test: raise ValueError(what)

def inspect(tree):
    def device(name,compatible):
        node=tree.find('/soc/'+name)
        require(node and node.enabled() and compatible in node.compatible(),name)
        return node
    def regions(node):
        names=node.strings('reg-names')
        regs=node.regs(1,1)
        require(len(names)==len(set(names))==len(regs) and len(regs)>0,'region names')
        require(all(size>0 and addr+size<=2**32 for addr,size in regs),'ranges')
        return dict(zip(names,map(list,regs)))
    gpu=device('qcom,kgsl-3d0','qcom,kgsl-3d0')
    smmu=device('kgsl-smmu','qcom,adreno-smmu')
    iommu=device('qcom,kgsl-iommu','qcom,kgsl-smmu-v2')
    ctx=device('qcom,kgsl-iommu/gfx3d_user','qcom,smmu-kgsl-cb')
    model=gpu.string('qcom,gpu-model')
    chip=gpu.cell('qcom,chipid')
    require(model=='Adreno610v2' and chip==0x06010001,'not the archived sapphire revision')
    regs,banks=regions(gpu),regions(smmu)
    require(regs.get('kgsl_3d0_reg_memory')==[0x5900000,0x90000],'GPU')
    require(banks.get('base')==[0x59a0000,0x10000]==iommu.cells('reg'),'SMMU aliases')
    require(smmu.cell('#iommu-cells')==2 and smmu.cell('phandle') and
            ctx.cells('iommus')==[smmu.cell('phandle'),0,1],'user context')
    require(gpu.cells('interrupts')==[0,177,4],'GPU interrupt')
    providers={n.cell('phandle'):n for _,n in tree.walk() if n.cell('phandle')}
    names=gpu.strings('clock-names')
    cells=gpu.cells('clocks')
    require(len(names)==len(set(names))==12 and len(cells)==2*len(names),'clock count')
    clocks={}
    for i,name in enumerate(names):
        provider=providers.get(cells[2*i])
        require(provider and provider.cell('#clock-cells')==1,name)
        clocks[name]=[provider.name,cells[2*i+1]]
    supplies={}
    for rail in gpu.strings('regulator-names'):
        provider=providers.get(gpu.cell(rail+'-supply'))
        require(provider,rail)
        supplies[rail]=provider.name
    require(set(supplies)=={'vdd','vddcx'},'rails')
    return dict(model=model,chipid=f'0x{chip:08x}',gpu=regs,smmu=banks,clocks=clocks,
        rails=supplies,interconnect=gpu.cells('interconnects'),irq_spi=gpu.cells('interrupts')[1],
        user_context=ctx.cells('iommus')[1:],skip_init='qcom,skip-init' in smmu.props,
        reference_only=dict(profile='Linux A610 GMU wrapper',chip='0x06010000',
            firmware=['a630_sqe.fw','a610_zap.mdt'],va_bits=32),
        hardware_enabled=False)
