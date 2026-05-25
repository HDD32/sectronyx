#!/usr/bin/env python3
"""Offline structural tests for SBIX v0.1 reader hardening.
This mirrors the reader invariants without touching disks or executing the Windows binary.
"""
from dataclasses import dataclass

HEADER_SIZE = 92
CHUNK_HEADER_SIZE = 52
INDEX_ENTRY_SIZE = 56
METADATA_SIZE = 32
FOOTER_SIZE = 168
TRAILER_SIZE = 324
CHUNK_SIZE = 16 * 1024 * 1024
MAX_METADATA = 1024 * 1024
MAX_INDEX = 256 * 1024 * 1024
ZERO = 0x2
RAW = 0x4
COMP = 0x1
ENC = 0x8

@dataclass
class Header:
    file_size:int=0
    header_size:int=HEADER_SIZE
    version_minor:int=2
    disk_size:int=8192
    chunk_size:int=4096
    metadata_offset:int=HEADER_SIZE
    metadata_length:int=METADATA_SIZE
    index_offset:int=HEADER_SIZE+METADATA_SIZE+2*(CHUNK_HEADER_SIZE+4096)
    index_length:int=2*INDEX_ENTRY_SIZE
    footer_offset:int=0

@dataclass
class Entry:
    logical:int
    file:int
    logical_size:int
    compressed:int
    flags:int
    zero_digest_ok:bool=True

def add(a,b):
    if a < 0 or b < 0 or a > (2**64-1)-b:
        raise ValueError('overflow')
    return a+b

def inside(off, length, size):
    return add(off,length) <= size

def validate(h, idx):
    if h.footer_offset == 0:
        h.footer_offset = h.index_offset + h.index_length
    if h.file_size == 0:
        h.file_size = h.footer_offset + FOOTER_SIZE + TRAILER_SIZE
    if h.header_size != HEADER_SIZE or h.version_minor != 2 or h.disk_size == 0 or h.chunk_size == 0:
        return False
    if h.metadata_offset != HEADER_SIZE or h.metadata_length != METADATA_SIZE or h.metadata_length > MAX_METADATA:
        return False
    if h.index_offset == 0 or h.index_length == 0 or h.index_length % INDEX_ENTRY_SIZE or h.index_length > MAX_INDEX:
        return False
    if h.file_size < HEADER_SIZE + METADATA_SIZE + FOOTER_SIZE:
        return False
    try:
        if add(h.footer_offset, FOOTER_SIZE + TRAILER_SIZE) != h.file_size:
            return False
    except ValueError:
        return False
    for off, length in [(0,h.header_size),(h.metadata_offset,h.metadata_length),(h.index_offset,h.index_length),(h.footer_offset,FOOTER_SIZE),(h.footer_offset+FOOTER_SIZE,TRAILER_SIZE)]:
        try:
            if not inside(off,length,h.file_size): return False
        except ValueError:
            return False
    try:
        metadata_end = add(h.metadata_offset,h.metadata_length)
        index_end = add(h.index_offset,h.index_length)
    except ValueError:
        return False
    if h.metadata_offset < h.header_size or h.index_offset < metadata_end or h.footer_offset < index_end:
        return False
    expected=0
    prev_end=HEADER_SIZE+METADATA_SIZE
    seen=False
    if not idx: return False
    for e in idx:
        t = e.flags & (ZERO|RAW|COMP)
        if e.flags & ENC: return False
        if e.flags & ~(ZERO|RAW|COMP|ENC): return False
        if t not in (ZERO, RAW, COMP): return False
        if e.logical != expected or e.logical_size == 0 or e.logical_size > h.chunk_size:
            return False
        try:
            expected=add(expected,e.logical_size)
        except ValueError:
            return False
        if expected > h.disk_size: return False
        if e.flags & ZERO:
            if e.file != 0 or e.compressed != 0: return False
            if not e.zero_digest_ok: return False
            continue
        if e.flags & RAW and e.compressed != e.logical_size: return False
        if e.flags & COMP and (e.compressed == 0 or e.compressed > e.logical_size): return False
        if e.file < HEADER_SIZE+METADATA_SIZE: return False
        try:
            end=add(add(e.file,CHUNK_HEADER_SIZE),e.compressed)
        except ValueError:
            return False
        if end > h.file_size: return False
        if end > h.index_offset: return False
        if seen and e.file < prev_end: return False
        prev_end=end; seen=True
    return expected == h.disk_size

def good_case():
    h=Header()
    e1=Entry(0, HEADER_SIZE+METADATA_SIZE,4096,4096,RAW)
    e2=Entry(4096, HEADER_SIZE+METADATA_SIZE+CHUNK_HEADER_SIZE+4096,4096,4096,RAW)
    return h,[e1,e2]

cases=[]
h,i=good_case(); cases.append(('valid baseline', h, i, True))
h,i=good_case(); i[1].file=i[0].file+10; cases.append(('overlapping physical chunk ranges', h, i, False))
h,i=good_case(); i[1].file=i[0].file-1; cases.append(('unsorted physical chunk ranges', h, i, False))
h,i=good_case(); i[1].file=h.index_offset-10; cases.append(('FileOffset + payload beyond index/file', h, i, False))
h,i=good_case(); h.index_length=MAX_INDEX+INDEX_ENTRY_SIZE; cases.append(('index hard cap exceeded', h, i, False))
h,i=good_case(); h.metadata_length=MAX_METADATA+1; cases.append(('metadata hard cap exceeded', h, i, False))
h,i=good_case(); i[1].logical=999; cases.append(('logical chunks not contiguous', h, i, False))
h,i=good_case(); i[1].logical_size=2**64-1; cases.append(('logical size overflow/too large', h, i, False))
h,i=good_case(); i[0].file=2**64-10; cases.append(('file offset integer overflow', h, i, False))
h,i=good_case(); i[0].flags=RAW|COMP; cases.append(('multiple chunk type flags', h, i, False))
h,i=good_case(); i[0].flags=RAW|0x80000000; cases.append(('unknown flag bit', h, i, False))
h,i=good_case(); h.footer_offset=h.index_offset-1; cases.append(('footer overlaps index', h, i, False))
h,i=good_case(); h.file_size=h.footer_offset+FOOTER_SIZE+1; cases.append(('trailing bytes after footer rejected', h, i, False))
h,i=good_case(); h.version_minor=99; cases.append(('unsupported format minor rejected', h, i, False))
h,i=good_case(); i[0]=Entry(0,0,4096,0,ZERO,False); cases.append(('zero chunk digest missing/wrong', h, i, False))

failed=[]
for name,h,i,expected in cases:
    got=validate(h,i)
    print(f'{name:42} expected={expected} got={got}')
    if got != expected:
        failed.append(name)
if failed:
    raise SystemExit('FAILED: '+', '.join(failed))
print('All offline SBIX hardening tests passed.')
