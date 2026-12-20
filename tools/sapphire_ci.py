"""Offline Sapphire gates. No private SDK, device dumps or network required."""
from pathlib import Path
import os
import re
import struct
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / 'build/sapphire-ci'
PRIVATE = re.compile(rb'-----BEGIN (?:[A-Z0-9 ]+ )?PRIVATE KEY-----|(?:gh[pousr]_|github[_]pat_)[A-Za-z0-9_]{20,}|[A-Za-z]:[\\/]Users[\\/][^\\/\s]+[\\/]', re.I)


def unsafe_file(path, data):
    path = Path(path.lower())
    if {'dump', 'dumps', '.ssh'} & set(path.parts) or path.name in {'vm-key', '.env', 'id_rsa'}:
        return True
    if re.fullmatch(r'\.(?:b\d\d|mdt|mbn|fw|dtbo?|qcow2|log|img|bin|efi|ipsw|pem|key|p12|im4p|ipa|dylib|elf|fd)', path.suffix):
        return True
    if path.suffix == '.apfs' and path.name != 'rc.jobs.apfs':
        return True
    return data.startswith((b'ANDROID!', b'\xd0\x0d\xfe\xed', b'\xcf\xfa\xed\xfe',
                            b'XNUP', b'IDNT', b'\x7fELF', b'QFI\xfb')) or bool(PRIVATE.search(data))


def forbidden(text):
    return bool(re.search(r'^(?:cas|swp|(?:ld|st)(?:add|clr|eor|set|smax|smin|umax|umin)|ldapr|ldapur|stlur|pac|aut|xpac|braa|brab|blraa|blrab|retaa|retab|eretaa|eretab|ldraa|ldrab)|\b(?:pan|uao|s3_0_c4_c2_[34]|ap(?:ia|ib|da|db|ga)key(?:hi|lo)_el1)\b', text, re.I))


def check_resources(binary):
    profiles = {
        'sapphire-touch-mmio': [0x00400000,0x00c00000,0x01400000,0x001f0000,227,4,0x2000],
        'sapphire-fts': [0x04a88000,0x4000,56,80,2,86,36,17279,38399,10],
        'sapphire-se2': [0x04ac0000,104,105,96,6,7,2,329,1,0],
        'sapphire-a610': [0x06010001,0x05900000,0x90000,0x059a0000,0x10000,177,0,1,1,4],
        'sapphire-smmu': [5,4,1,1,0xa8000,1],
        'sapphire-gpu-mmio': [0x05990000,0x9000,0x01400000,0x1f0000],
        'sapphire-gpu-power': [0x0599106c,0x0599100c,1,10,1,7,2,3,1,0,2,76,1,4,
                               1,12,3,8,1,0,2,76,1,12,2,77],
    }
    for name, values in profiles.items():
        if name.encode()+b'\0' not in binary or struct.pack('<%dI' % len(values), *values) not in binary:
            raise ValueError(name)


def run(*args, **kwargs):
    return subprocess.run(args, cwd=ROOT, check=True, **kwargs)


def scan(loader):
    check_resources(loader.read_bytes())
    asm = run('llvm-objdump', '-d', '--no-show-raw-insn', '--mattr=+v8.5a,+lse,+pauth,+pan,+uaops',
              loader, capture_output=True, text=True).stdout
    ops = re.findall(r'^\s*[0-9a-f]+:\s+(\w[^\n]*)', asm, re.M)
    if any(forbidden(op) for op in ops) or not all(any(op.startswith(prefixes) for op in ops)
                                                  for prefixes in [('ldxr','ldaxr'),('stxr','stlxr')]):
        raise ValueError('loader ISA or missing LL/SC')
    print('PASS loader profiles, LL/SC, forbidden=0, instructions', len(ops))


def main():
    paths = run('git', 'ls-files', '-z', '--cached', '--others', '--exclude-standard',
                capture_output=True).stdout.decode().split('\0')
    for name in filter(None, paths):
        f = ROOT/name
        if f.is_symlink() or not f.is_file() or unsafe_file(name, f.read_bytes()):
            raise ValueError('review before publication: '+name)
    print('PASS source scan', len(paths)-1)
    for test in ('test_sapphire.py','test_sapphire_ci.py'):
        run(sys.executable, '-B', 'tools/'+test)
    OUT.mkdir(parents=True, exist_ok=True)
    scan(OUT/'loader.efi')
    flags = ['-Wall','-Wextra','-Werror','-O2']
    cc = os.environ.get('CC','clang')
    run(cc, '--no-default-config', '-target', 'aarch64-none-elf', '-march=armv8-a',
        '-ffreestanding','-mgeneral-regs-only', *flags, '-c', 'tools/sapphire_smp.c', '-o', OUT/'smp.o')
    script = OUT/'smp.ld'
    script.write_text('SECTIONS { . = 0x40080000; .text : { *(.text.start) *(.text*) }'
                      ' .rodata : { *(.rodata*) } .bss : { *(.bss*) } }')
    run('ld.lld.exe' if os.name=='nt' else 'ld.lld', '-T', script, '--entry=_start', '--oformat=binary',
        OUT/'smp.o', '-o', OUT/'smp.bin')
    vm = run('qemu-system-aarch64', '-M','virt,gic-version=3', '-cpu','cortex-a53',
             '-accel','tcg','-smp','20','-m','128M','-nic','none','-display','none',
             '-monitor','none','-serial','stdio','-no-reboot','-kernel',OUT/'smp.bin',
             timeout=30, capture_output=True, text=True)
    if vm.stdout.strip() != 'PASS PSCI 1 2 3 100 101 102 103':
        raise ValueError(vm.stdout[:250]+vm.stderr[:250])
    print(vm.stdout.strip())


if __name__ == '__main__':
    main()
