#!/usr/bin/env python3
"""Run the real SEC range code with libfdt on a Linux host (no device writes)."""
import ctypes as C
import pathlib
import subprocess
import tempfile

root = pathlib.Path(__file__).resolve().parents[1]
stub = r'''
#ifndef TEST_BASE_H
#define TEST_BASE_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <strings.h>
#define IN
#define OUT
#define STATIC static
#define CONST const
#define VOID void
#define TRUE 1
#define FALSE 0
typedef uint8_t UINT8; typedef uint32_t UINT32; typedef uint64_t UINT64;
typedef int32_t INT32; typedef size_t UINTN; typedef char CHAR8;
typedef int BOOLEAN; typedef int EFI_STATUS;
#define EFI_SUCCESS 0
#define EFI_COMPROMISED_DATA 1
#define EFI_OUT_OF_RESOURCES 2
#define EFI_ACCESS_DENIED 3
#define EFI_ERROR(x) ((x)!=0)
#define SIZE_4KB 0x1000
#define SIZE_4MB 0x400000
#define SIZE_1GB 0x40000000ULL
#define MAX_UINT64 UINT64_MAX
#define MAX_ARM_MEMORY_REGION_DESCRIPTOR_COUNT 128
#define ARRAY_SIZE(x) (sizeof(x)/sizeof((x)[0]))
#define MIN(x,y) ((x)<(y)?(x):(y))
#define MAX(x,y) ((x)>(y)?(x):(y))
#define CopyMem memcpy
#define ZeroMem(p,n) memset(p,0,n)
#define CompareMem memcmp
#define AsciiStrCmp strcmp
static inline UINT32 ReadUnaligned32(const void *p) {UINT32 v; memcpy(&v,p,4); return v;}
static inline UINT64 ReadUnaligned64(const void *p) {UINT64 v; memcpy(&v,p,8); return v;}
#define Fdt32ToCpu __builtin_bswap32
#define Fdt64ToCpu __builtin_bswap64
extern int fdt_check_header(const void*);
extern int fdt_path_offset(const void*,const char*);
extern int fdt_first_subnode(const void*,int);
extern int fdt_next_subnode(const void*,int);
extern const void *fdt_getprop(const void*,int,const char*,int*);
#define FdtCheckHeader fdt_check_header
#define FdtPathOffset fdt_path_offset
#define FdtFirstSubnode fdt_first_subnode
#define FdtNextSubnode fdt_next_subnode
#define FdtGetProp fdt_getprop
#define FdtTotalSize(p) __builtin_bswap32(ReadUnaligned32((const char*)(p)+4))
enum {NoHob,AddMem,AddDev,HobOnlyNoCacheSetting};
enum {MEM_RES,SYS_MEM,MMAP_IO};
enum {UNCACHEABLE,SYS_MEM_CAP,INITIALIZED};
enum {Reserv,Conv,BsData,RtData,MmIO};
enum {UNCACHED_UNBUFFERED_XN,WRITE_BACK_XN,WRITE_BACK,WRITE_THROUGH_XN,NS_DEVICE};
typedef struct {
 char Name[32]; UINT64 Address,Length; int HobOption,ResourceType,ResourceAttribute,MemoryType,ArmAttributes;
} EFI_MEMORY_REGION_DESCRIPTOR;
#endif
'''

class Range(C.Structure):
    _fields_ = [('base', C.c_uint64), ('end', C.c_uint64)]

class Memory(C.Structure):
    _fields_ = [('banks', Range * 128), ('reserved', Range * 128), ('inputs', Range * 2),
                ('bank_count', C.c_size_t), ('reserved_count', C.c_size_t), ('input_count', C.c_size_t)]

class Descriptor(C.Structure):
    _fields_ = [('name', C.c_char * 32), ('base', C.c_uint64), ('size', C.c_uint64),
                ('hob', C.c_int), ('resource', C.c_int), ('attributes', C.c_int),
                ('type', C.c_int), ('arm', C.c_int)]

def overlap(a, b):
    return a[0] < b[1] and a[1] > b[0]

with tempfile.TemporaryDirectory() as directory:
    tmp = pathlib.Path(directory)
    (tmp / 'Library').mkdir()
    (tmp / 'base.h').write_text(stub)
    for name in ('MemoryMapLib', 'BaseLib', 'BaseMemoryLib', 'FdtLib'):
        (tmp / 'Library' / (name + '.h')).write_text('#include "base.h"\n')
    subprocess.run(['cc', '-shared', '-fPIC', '-std=c11', '-Wall', '-Werror',
                    '-I' + str(tmp), '-I' + str(root / 'Include'),
                    str(root / 'Library/MemoryMapLib/BootMemory.c'),
                    str(root / 'Library/MemoryMapLib/MemoryMapLib.c'),
                    '-Wl,-l:libfdt.so.1', '-o', str(tmp / 'test.so')], check=True)
    lib = C.CDLL(str(tmp / 'test.so'))
    fdt = C.CDLL('libfdt.so.1')
    fdt.fdt_path_offset.argtypes = [C.c_void_p, C.c_char_p]
    fdt.fdt_open_into.argtypes = [C.c_void_p, C.c_void_p, C.c_int]
    fdt.fdt_setprop.argtypes = [C.c_void_p, C.c_int, C.c_char_p, C.c_void_p, C.c_int]
    fdt.fdt_add_mem_rsv.argtypes = [C.c_void_p, C.c_uint64, C.c_uint64]
    fdt.fdt_delprop.argtypes = [C.c_void_p, C.c_int, C.c_char_p]
    lib.PicassoReadBootMemory.argtypes = [C.c_void_p, C.POINTER(Memory)]
    lib.PicassoPrepareMemoryMap.argtypes = [C.c_void_p]
    lib.GetMemoryMap.argtypes = [C.POINTER(C.POINTER(Descriptor)), C.POINTER(C.c_uint8)]
    libc = C.CDLL(None)
    libc.mmap.argtypes = [C.c_void_p, C.c_size_t, C.c_int, C.c_int, C.c_int, C.c_long]
    libc.mmap.restype = C.c_void_p
    libc.munmap.argtypes = [C.c_void_p, C.c_size_t]
    address, capacity = 0xB0000000, 0x100000
    mapped = libc.mmap(address, capacity, 3, 0x100022, -1, 0) # MAP_FIXED_NOREPLACE
    assert mapped == address, 'test address unavailable; refusing to replace an existing mapping'
    source = C.create_string_buffer((root.parents[2] / 'Resources/DTBs/picasso.dtb').read_bytes())

    def fresh():
        assert fdt.fdt_open_into(source, address, capacity) == 0
        chosen = fdt.fdt_path_offset(address, b'/chosen')
        assert chosen >= 0
        # The saved firmware DTB contains vendor initrd addresses; clear them
        # so the DTB-only fixture really represents an empty boot image.
        for name in (b'linux,initrd-start', b'linux,initrd-end'):
            assert fdt.fdt_delprop(address, chosen, name) in (0, -1)

    def prop(path, name, value):
        node = fdt.fdt_path_offset(address, path.encode())
        assert node >= 0
        assert fdt.fdt_setprop(address, node, name.encode(), value, len(value)) == 0

    def initrd(start, end, cells=8):
        prop('/chosen', 'linux,initrd-start', start.to_bytes(cells, 'big'))
        prop('/chosen', 'linux,initrd-end', end.to_bytes(cells, 'big'))

    def check():
        mem = Memory()
        assert lib.PicassoReadBootMemory(address, C.byref(mem)) == 0
        assert lib.PicassoPrepareMemoryMap(address) == 0
        desc = C.POINTER(Descriptor)()
        count = C.c_uint8()
        lib.GetMemoryMap(C.byref(desc), C.byref(count))
        inputs = [(r.base, r.end) for r in mem.inputs[:mem.input_count]]
        regions = [desc[i] for i in range(count.value)]
        for d in regions:
            span = (d.base, d.base + d.size)
            if d.resource == 1 and d.type == 1: # SYS_MEM / Conv
                assert not any(overlap(span, r) for r in inputs)
                assert not any(overlap(span, (r.base, r.end)) for r in mem.reserved[:mem.reserved_count])
                assert any(span[0] >= b.base and span[1] <= b.end for b in mem.banks[:mem.bank_count])
        for span in inputs:
            held = sorted((d.base, d.base + d.size) for d in regions if d.name == b'ABL input')
            at = span[0]
            for begin, end in held:
                if begin <= at < end: at = end
            assert at >= span[1], 'input must be mapped as a reserved resource'
        return mem, regions

    try:
        fresh()
        assert check()[0].input_count == 1 # DTB protected even without ramdisk.
        fresh()
        initrd(0xB1000123, 0xB1200011)
        assert fdt.fdt_add_mem_rsv(address, 0xAF000001, 0x100) == 0
        mem, _ = check()
        assert mem.input_count == 2
        assert mem.inputs[1].base == 0xB1000000 and mem.inputs[1].end == 0xB1201000
        assert any(r.base == 0xAF000000 and r.end == 0xAF001000 for r in mem.reserved[:mem.reserved_count])
        fresh()
        initrd(0xB0010123, 0xB0080123, 4)
        check() # Overlapping DTB/initrd pages must not create overlapping descriptors.
        fresh()
        initrd(0xB1000000, 0xB1000000)
        assert check()[0].input_count == 1
        fresh()
        initrd(0xA2400000, 0xA2401000)
        assert lib.PicassoPrepareMemoryMap(address) != 0 # Initial HOB heap collision.
        fresh()
        initrd(0x9F100000, 0x9F101000)
        assert lib.PicassoPrepareMemoryMap(address) != 0 # Firmware collision.
        fresh()
        initrd(0x7FFF0000, 0x80000000)
        assert lib.PicassoReadBootMemory(address, C.byref(Memory())) != 0
        fresh()
        prop('/chosen', 'linux,initrd-start', b'bad')
        assert lib.PicassoReadBootMemory(address, C.byref(Memory())) != 0
        fresh()
        initrd(0xFFFFFFFFFFFFFF00, 0xFFFFFFFFFFFFFFFF)
        assert lib.PicassoReadBootMemory(address, C.byref(Memory())) != 0
        fresh()
        prop('/', '#address-cells', (3).to_bytes(4, 'big'))
        assert lib.PicassoReadBootMemory(address, C.byref(Memory())) != 0
        fresh()
        prop('/memory', 'reg', b'bad')
        assert lib.PicassoReadBootMemory(address, C.byref(Memory())) != 0
        print('PASS: actual SEC code, DTB-only, 32/64-bit initrd, page/sector tails, header reservations,')
        print('      overlapping inputs, empty initrd, heap/FD collisions, overflow and malformed properties')
    finally:
        assert libc.munmap(address, capacity) == 0
