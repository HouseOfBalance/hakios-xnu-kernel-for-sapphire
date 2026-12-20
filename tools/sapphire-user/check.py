import ctypes as c
import sys
from pathlib import Path
root=Path(sys.argv[1])/'root'
check=c.CDLL(str(Path(sys.argv[2]).resolve())).check
check.argtypes=[c.c_int]+[c.c_void_p,c.c_uint]*3
for i in range(16):
    params=[]
    for name in ('usr/lib/libSystem.B.dylib','usr/lib/libProbe.dylib','bin/chains'):
        data=(root/name).read_bytes()
        params.extend([c.create_string_buffer(data),len(data)])
    value=check(i,*params)
    print(i,value)
    assert value==int(i in (0,11))
print('PASS Mach-O PTR_64 + PTR_64_OFFSET, 14 negative cases')
