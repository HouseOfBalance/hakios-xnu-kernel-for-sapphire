"""Run a packed image through the no-USB path with Unicorn 2.1.4 and a private live FDT."""
from pathlib import Path
import gzip
import re
import struct
import sys
import unicorn as u
from unicorn.arm64_const import UC_ARM64_REG_PC, UC_ARM64_REG_X0, UC_ARM64_REG_PSTATE
from unicorn.arm64_const import UC_ARM64_REG_LR, UC_ARM64_INS_MRS

mode = sys.argv[3] if len(sys.argv) > 3 else 'no-power'
assert mode in ('no-power', 'adb', 'idle')

image = Path(sys.argv[1]).read_bytes()
tree = Path(sys.argv[2]).read_bytes()
assert image[:8] == b'ANDROID!' and struct.unpack_from('<I', image, 40)[0] == 4
code = gzip.decompress(image[4096:4096+struct.unpack_from('<I', image, 8)[0]])
assert code[56:60] == b'ARMd' and code[64:68] == b'ODCF'
offset, payload, capacity, fb, w, h, stride, bits = struct.unpack_from('<QQQQIIII', code, 72)
assert (payload, capacity, fb, w, h, stride, bits) == (0xf0000000, 0x4000000, 0x5c000000, 1080, 2400, 1080, 32)
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'boot/opencore'))
from Library.OcBootImageLib import payload_entries
entries = dict(payload_entries(code[offset:]))
xnu = 'kernel' in entries
ramdisk = len(sys.argv) == 6
assert set(entries) == {'usb', 'loader.efi', 'usb-driver'} | ({'kernel', 'cmdline'} if xnu else set()) | ({'ramdisk'} if ramdisk else set())
if ramdisk:
    assert entries['ramdisk'] == Path(sys.argv[5]).read_bytes()
expected_affinities = [1]
if xnu:
    if ramdisk:
        assert entries['cmdline'] in (b'fw=0 cpus=3\0', b'fw=0 cpus=7\0')
        expected_affinities += [2, 3]
        if entries['cmdline'] == b'fw=0 cpus=7\0':
            expected_affinities += [0x100, 0x101, 0x102, 0x103]
    else:
        assert entries['cmdline'] == b'fw=0\0'
    assert entries['kernel'] == Path(sys.argv[4]).read_bytes()
efi = entries['loader.efi']
pe = struct.unpack_from('<I', efi, 60)[0]
assert efi[pe:pe+6] == b'PE\0\0\x64\xaa' and struct.unpack_from('<H', efi, pe+92)[0] == 10
assert struct.unpack_from('<4sIIIQQI', entries['usb-driver'])[4:] == (0x4e00000, 0xc600000, 0x120)
base, dtb = 0x80080000, 0x88000000
cpu = u.Uc(u.UC_ARCH_ARM64, u.UC_MODE_ARM)
cpu.ctl_set_tlb_mode(u.UC_TLB_VIRTUAL)
cpu.reg_write(UC_ARM64_REG_PSTATE, 0x3c5)
cpu.reg_write(UC_ARM64_REG_X0, dtb)
for at, data in ((base, code), (dtb, tree)):
    cpu.mem_map(at, (len(data) + 4095) & ~4095)
    cpu.mem_write(at, data)
cpu.mem_map(fb, 0xf00000)
if xnu:
    # Map the payload as one region. Thousands of tiny individual RAM mappings
    # make Unicorn's virtual TLB excessively slow while OpenDuet moves XNU.
    cpu.mem_map(payload,capacity)
calls, affinities = [], []
rx, tx = [], []
def packet(kind, a, b, data=b''):
    word = int.from_bytes(kind, 'little')
    rx.append(struct.pack('<6I', word, a, b, len(data), sum(data), word ^ 0xffffffff))
    if data:
        rx.append(data)
packet(b'CNXN', 0x01000000, 65536, b'host::\0')
for number, request in enumerate([b'shell:info', b'shell:log', b'shell:fastboot', b'shell:start',
                                  b'shell:read boot_b', b'sync:', b'reboot:'], 1):
    packet(b'OPEN', number, 0, request + b'\0')
    if number <= 5:
        packet(b'OKAY', number, 1)

pending = None
ticks = 0
def timer(uc, reg, cp, _):
    global ticks
    if (cp.crn, cp.crm, cp.op0, cp.op1, cp.op2) == (14, 0, 3, 3, 2):
        ticks += 1
        uc.reg_write(reg, ticks * 19200000 // (100 if mode == 'adb' else 1))
        return 1
    if (cp.crn, cp.crm, cp.op0, cp.op1, cp.op2) == (14, 0, 3, 3, 0):
        uc.reg_write(reg, 19200000)
        return 1
    return 0

def gadget(uc, pc, size, method):
    global pending
    a, b, c = (uc.reg_read(UC_ARM64_REG_X0+i) for i in range(3))
    if method == 'start' and xnu:
        log = bytes(uc.mem_read(base+code.index(b'DUETLOG')+24,4096))
        image_base = int(re.search(rb'loader\.efi at (0x[0-9a-f]+)',log)[1],16)
        for j in range(struct.unpack_from('<H',efi,pe+6)[0]):
            section = pe+24+struct.unpack_from('<H',efi,pe+20)[0]+40*j
            if efi[section:section+5] != b'.text':
                continue
            _,rva,length,raw = struct.unpack_from('<4I',efi,section+8)
            for i in range(0,length,4):
                if efi[raw+i:raw+i+4] == bytes.fromhex('030000d4'):
                    pc = image_base+rva+i
                    uc.hook_add(u.UC_HOOK_CODE, smc, begin=pc, end=pc)
    if method == 'send':
        if a == 1:
            data = rx.pop(0)
            assert len(data) <= b
            uc.mem_write(c, data)
            b = len(data)
        else:
            tx.append(bytes(uc.mem_read(c, b)))
        pending = struct.pack('<IB3xQQ', 1, a, b, c)
    elif method == 'event' and mode == 'adb':
        uc.mem_write(a, struct.pack('<I', 2 if pending else 1))
        uc.mem_write(c, pending or bytes(4))
        pending = None
    uc.reg_write(UC_ARM64_REG_X0, 0)
    uc.reg_write(UC_ARM64_REG_PC, uc.reg_read(UC_ARM64_REG_LR))

def virtual_usb(uc):
    # Find the relocated EFI USB protocol by its revision and nine function pointers.
    ram = bytes(uc.mem_read(base, offset))
    tables = []
    for pos in range(0, offset-80, 8):
        if ram[pos:pos+8] == struct.pack('<Q', 0x10000):
            funcs = struct.unpack_from('<9Q', ram, pos+8)
            if all(base <= ptr < base+offset for ptr in funcs):
                tables.append(funcs)
    assert len(tables) == 1
    for slot, name in [(1,'send'), (2,'event'), (8,'start')]:
        ptr = tables[0][slot]
        uc.hook_add(u.UC_HOOK_CODE, gadget, name, begin=ptr, end=ptr)
def page(uc, kind, addr, size, val, ctx):
    # Only model RAM and the clock block. USB power stays off. UFS access fails.
    if 0x4804000 <= addr < 0x4808000:
        print(f'Unexpected UFS access at {addr:#x}')
        uc.emu_stop()
        return False
    if 0x40000000 <= addr < 0x200000000 or 0x1400000 <= addr < 0x1600000:
        if xnu and addr >= 0x90000000:
            uc.mem_map(addr & ~0x1fffff, 0x200000)
            return True
        uc.mem_map(addr & ~4095, 4096)
        return True
    print(f'Unexpected access at {addr:#x}')
    return False
def smc(uc, pc, size, data):
    fn = uc.reg_read(UC_ARM64_REG_X0)
    calls.append(fn)
    if len(calls) == 1 and mode != 'no-power':
        virtual_usb(uc)
    if fn == 0x84000009:
        uc.emu_stop()
    elif fn in (0xc4000004,0xc4000003):
        # CPU 1 reported off. Firmware then declines CPU_ON. No fallback allowed.
        target = uc.reg_read(UC_ARM64_REG_X0+1)
        if fn == 0xc4000004:
            affinities.append(target)
            assert target in expected_affinities
        else:
            assert target == 1
        uc.reg_write(UC_ARM64_REG_X0, 1 if fn == 0xc4000004 else (1<<64)-3)
        uc.reg_write(UC_ARM64_REG_PC,pc+4)
    else:
        uc.reg_write(UC_ARM64_REG_X0, 0xffffffffffffffff)
        uc.reg_write(UC_ARM64_REG_PC, pc+4)
cpu.hook_add(u.UC_HOOK_MEM_UNMAPPED, page)
if mode == 'idle' or xnu:
    cpu.hook_add(u.UC_HOOK_INSN, timer, None, 1, 0, UC_ARM64_INS_MRS)
for i in range(0, offset, 4):
    if code[i:i+4] == bytes.fromhex('030000d4'):
        cpu.hook_add(u.UC_HOOK_CODE, smc, begin=base+i, end=base+i)
try:
    cpu.emu_start(base, 0, timeout=180_000_000 if xnu else 12_000_000, count=0 if xnu else 250_000_000)
finally:
    log = bytes(cpu.mem_read(base+code.index(b'DUETLOG')+24, 4096)).split(b'\0')[0]
    print(log.decode(errors='replace')[-1300:])
    print('PC', hex(cpu.reg_read(UC_ARM64_REG_PC)), 'calls', [hex(x) for x in calls[:12]])
assert b'loader.efi at' in log and b'DWC3 controller' in log
assert 0x84000009 in calls and b'reset asked' in log, 'No EFI cold reset request'
if mode == 'adb':
    response = b''.join(tx)
    assert b'sapphire UEFI probe (no storage)' in response and b'1080 x 2400' in response
    assert b'loader.efi at' in response and response.count(b'info, log, reboot only') == 3
    assert any(msg.startswith(b'CLSE'+struct.pack('<II', 0, 6)) for msg in tx)
    assert not rx
    if xnu:
        print('PSCI AFFINITY_INFO', [hex(n) for n in affinities])
        assert sorted(set(affinities)) == expected_affinities
        assert calls.count(0xc4000003) == 1 and b'core 1 did not start' in response
        if ramdisk:
            assert b'rd=md0' in response and b'ramdisk at pa' in response
elif mode == 'idle':
    print('Fake timer ticks (1 second per read):', ticks)
    deadline = 45 if xnu else 90
    assert deadline <= ticks < deadline+35
else:
    assert b'usb: start failed' in log
print('PASS:', mode)
