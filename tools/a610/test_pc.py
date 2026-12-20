"""x64 native tests. CDLL releases the GIL during the model calls."""
import ctypes as c
from pathlib import Path
import subprocess, sys
from concurrent.futures import ThreadPoolExecutor

llvm,build=map(Path,sys.argv[1:])
here=Path(__file__).resolve().parent
obj=build/'model.obj'
dll=build/'model.dll'
entries=['test_khaje','test_proof','test_receipts','test_ledger','test_shared','test_restart','test_disconnect','test_ack','test_asid','test_events','test_lifetime','test_tlb','test_visibility','test_queue','test_memory','test_power']
subprocess.run([llvm/'clang-23.exe','--no-default-config','--target=x86_64-w64-mingw32',
    '-O2','-ffreestanding','-Wall','-Wextra','-Werror','-c',here/'lifecycle.c','-o',obj],check=True)
subprocess.run([llvm/'ld.lld.exe','-flavor','link','/dll','/noentry','/nodefaultlib',
    *('/export:'+n for n in entries+["begin_test","drive","finish_test","start_remap","remap_worker","verify_remap","begin_pair","pair_worker","finish_pair"]),'/out:'+str(dll),obj],check=True)
api=c.CDLL(str(dll.resolve()))
def ok(name,rc):
    if rc: raise AssertionError(f'{name}: line {rc}')
    print('PASS PC',name)
for n in entries:
    ok(n,getattr(api,n)())
api.drive.argtypes=api.begin_test.argtypes=[c.c_uint]
with ThreadPoolExecutor(max_workers=3) as pool:
    for cycle in range(50):
        ok_start=api.begin_test(cycle%2)
        assert not ok_start,ok_start
        jobs=[pool.submit(api.drive,r) for r in range(3)]
        for job in jobs:
            line=job.result(timeout=20)
            assert line==0,('drive',line)
        line=api.finish_test()
        assert line==0,('finish',line)
print('PASS PC 25 normal + 25 stalled cycles, 2 producers + consumer, 12800 writes, 2400 wraps')
api.remap_worker.argtypes=[c.c_uint]
with ThreadPoolExecutor(max_workers=3) as pool:
    for cycle in range(25):
        assert api.start_remap()==0
        jobs=[pool.submit(api.remap_worker,r) for r in range(3)]
        lines=[job.result(timeout=20) for job in jobs]
        assert lines==[0,0,0],(cycle,lines)
        line=api.verify_remap()
        assert line==0,('remap finish',line)
print('PASS PC remap: 1600 generations, 4800 fences, 200 resets, 4200 signals, 600 aborted')
api.pair_worker.argtypes=[c.c_uint]
with ThreadPoolExecutor(max_workers=3) as pool:
    for cycle in range(25):
        assert api.begin_pair()==0
        jobs=[pool.submit(api.pair_worker,r) for r in range(3)]
        lines=[job.result(timeout=20) for job in jobs]
        assert lines==[0,0,0],(cycle,lines)
        line=api.finish_pair()
        assert line==0,('finish_pair',line)
print('PASS PC ASID pair 800 rounds, A 400 hangs + 400 faults + 800 recovered, B 9600/9600, 1600 acks')
