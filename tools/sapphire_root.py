"""Build the project's static ARMv8.0 shell and a minimal APFS root on Windows or Linux."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

if os.environ.get('SAPPHIRE_RAM_SELFTEST') == os.environ.get('SAPPHIRE_QMP_TEST') == '1':
    raise SystemExit('Choose the board RAM selftest or the QMP test')

root = Path(__file__).resolve().parents[1]
llvm, out = (Path(p).resolve() for p in sys.argv[1:])
os.environ['IPHONEOS_DEPLOYMENT_TARGET'] = '16.5'

def run(*args):
    subprocess.run(args, check=True)

with tempfile.TemporaryDirectory(dir=out.parent) as tmp:
    work = Path(tmp)
    tree = work/'root'
    for name in ('sbin','dev','tmp','etc','mnt'):
        (tree/name).mkdir(parents=True)
    (tree/'etc/motd').write_bytes(b'Sapphire ARMv8.0 RAM root\n')
    manifest = work/'modes'
    manifest.write_bytes(b'100755\t0\t0\tsbin/launchd\n100644\t0\t0\tetc/motd\n')
    run(sys.executable,root/'tools/sapphire-user/build.py',llvm,work,tree)
    with manifest.open('ab') as f:
        for name in ('usr/lib/dyld','usr/lib/libSystem.B.dylib','bin/uname','bin/getpid','bin/whoami','bin/chains','bin/runtime','bin/ring','bin/lifecycle','bin/gpusvc','bin/gpuclient','bin/gpusup','usr/lib/libProbe.dylib','usr/lib/libPeer.dylib'):
            f.write(f'100755\t0\t0\t{name}\n'.encode())
    objects = []
    for source in sorted((root/'tools/qemu-init').glob('*.c')):
        obj = work/source.with_suffix('.o').name
        run(llvm/('clang-23.exe' if os.name=='nt' else 'clang'), '--no-default-config', '-target', 'arm64-apple-darwin',
            '-mcpu=generic','-march=armv8-a+nolse','-mno-outline-atomics','-DSAPPHIRE_ADB_CONSOLE',
            *(['-DSAPPHIRE_QMP_TEST'] if os.environ.get('SAPPHIRE_QMP_TEST')=='1' else []),
            *(['-DSAPPHIRE_RAM_SELFTEST'] if os.environ.get('SAPPHIRE_RAM_SELFTEST')=='1' else []),
            '-O2','-ffreestanding','-fno-builtin','-fno-stack-protector','-Wall','-Wextra',
            '-c', source, '-o',obj)
        objects.append(obj)
    linked = work/'init.lld'
    run(llvm/('ld.lld.exe' if os.name=='nt' else 'ld.lld'),'-flavor','darwin','-arch','arm64','-platform_version','2','16.5','16.5',
        '-e','_start','-no_adhoc_codesign','-no_fixup_chains','-o',linked,*objects)
    init = tree/'sbin/launchd'
    run(sys.executable,root/'kernel/host/llvm/place-kernel.py','--program',linked,init)
    run(sys.executable,root/'tools/sapphire_isa.py','--user-tool','--objdump',llvm/('llvm-objdump.exe' if os.name=='nt' else 'llvm-objdump'),init)
    import shutil
    shutil.copytree(tree,out.parent/'root',dirs_exist_ok=True)
    run(sys.executable,root/'tools/apfs/mkapfs.py','-o',out,f'Root={tree},manifest={manifest}')

    empty=work/'scratch'
    empty.mkdir()
    run(sys.executable,root/'tools/apfs/mkapfs.py','-o',work/'scratch.apfs',f'Scratch={empty}')
    if out.stat().st_size!=4194304 or (work/'scratch.apfs').stat().st_size!=4194304:
        raise ValueError('Unexpected RAM disk geometry')
    with out.open('ab') as stream:
        stream.write((work/'scratch.apfs').read_bytes())
