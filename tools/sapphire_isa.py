"""Screen Mach-O disassembly for LSE atomics, pointer authentication and PAN/UAO accesses."""
import argparse
import collections
import re
import subprocess

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('kernel')
parser.add_argument('--objdump', default='llvm-objdump')
parser.add_argument('--user-tool',action='store_true')
args = parser.parse_args()
import struct
from pathlib import Path
with Path(args.kernel).open('rb') as fp:
    magic,cpu,sub = struct.unpack('<III',fp.read(12))
if magic!=0xfeedfacf or cpu!=0x100000c or (sub&0xffffff)==2:
    raise SystemExit('expected non-arm64e 64-bit Mach-O')
auth = re.compile(r'(?:pac\w*|aut\w*|xpac\w*|(?:br|blr|ret|eret|ldr)a[ab]z?)')
lse = re.compile(r'(?:casp?|swp|(?:ld|st)(?:add|clr|eor|set|smax|smin|umax|umin))a?l?[bh]?')
register = re.compile(r'\b(?:pan|uao|s3_0_c4_c2_[34])\b', re.I)
instruction = re.compile(r'^\s*[0-9a-f]+:\s+(\w+)\s*(.*)$')
counts = collections.Counter()
bad = collections.Counter()
hints=0
seen = 0
with subprocess.Popen([args.objdump, '-d', '--no-show-raw-insn', '--mattr=+v8.3a,+lse,+pauth',
                       args.kernel], stdout=subprocess.PIPE, text=True, errors='replace') as proc:
    for line in proc.stdout:
        match = instruction.match(line)
        if not match:
            continue
        seen += 1
        op, operands = match.groups()
        # XPACLRI is a HINT (Decode_NOP without FEAT_PAuth). Keep the
        # stricter zero-PAC rule for every newly built userspace binary.
        if op=='xpaclri' and not args.user_tool:
            hints+=1
            continue
        if lse.fullmatch(op) or auth.fullmatch(op) or (op in ('msr','mrs') and register.search(operands)):
            if bad[op] < 3:
                print(line.strip())
            bad[op] += 1
        if re.fullmatch(r'(?:lda?x|stl?x)[pr][bh]?', op):
            counts[op] += 1
    if proc.wait():
        raise SystemExit('objdump failed')
print('XPACLRI HINTs (NOP on Cortex-A53)', hints)
print('Exclusive operations', dict(counts))
print(Path(args.kernel).name, seen, 'instructions, LSE/PAC/PAN/UAO hits', dict(bad))
if bad or not seen or (not counts and not args.user_tool):
    raise SystemExit(1)
