#!/usr/bin/env python3
"""Exercise the real screen logger against bounded host-memory framebuffers."""
import ctypes as C
import pathlib
import subprocess
import tempfile

root = pathlib.Path(__file__).resolve().parents[4]
library = root / 'Silicon/Silicium/SiliciumPkg/Library/FrameBufferSerialPortLib'
stub = r'''
#ifndef LOG_TEST_H
#define LOG_TEST_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#define IN
#define OUT
#define STATIC static
#define CONST const
#define VOID void
#define EFIAPI
#define TRUE 1
#define FALSE 0
typedef uint8_t UINT8; typedef uint32_t UINT32; typedef uint64_t UINT64;
typedef size_t UINTN; typedef int EFI_STATUS; typedef int BOOLEAN;
typedef uint64_t EFI_PHYSICAL_ADDRESS;
typedef int EFI_PARITY_TYPE; typedef int EFI_STOP_BITS_TYPE;
typedef struct {UINT64 Address,Length;} EFI_MEMORY_REGION_DESCRIPTOR;
#define EFI_SUCCESS 0
#define EFI_NOT_FOUND 1
#define EFI_UNSUPPORTED 2
#define EFI_ERROR(x) ((x)!=0)
#define MAX_UINT64 UINT64_MAX
#define MIN(x,y) ((x)<(y)?(x):(y))
#define MAX(x,y) ((x)>(y)?(x):(y))
#define ZeroMem(p,n) memset(p,0,n)
extern UINT32 PcdFrameBufferWidth,PcdFrameBufferHeight,PcdFrameBufferColorDepth;
extern UINT32 PcdFrameBufferDelay,PcdFrameBufferFontScale,PcdFrameBufferFreezeWhenFull;
#define FixedPcdGet32(x) (x)
#define FixedPcdGet8(x) (x)
#define FixedPcdGetBool(x) (x)
EFI_STATUS LocateMemoryRegionByName(char*,EFI_MEMORY_REGION_DESCRIPTOR*);
static inline void MicroSecondDelay(UINT32 x) {}
static inline void WriteBackInvalidateDataCacheRange(void *p,UINTN n) {}
static inline BOOLEAN ArmGetInterruptState(void) {return FALSE;}
static inline void ArmEnableInterrupts(void) {}
static inline void ArmDisableInterrupts(void) {}
#endif
'''
support = r'''
#include "base.h"
UINT32 PcdFrameBufferWidth=120,PcdFrameBufferHeight=48,PcdFrameBufferColorDepth=32;
UINT32 PcdFrameBufferDelay=0,PcdFrameBufferFontScale=2,PcdFrameBufferFreezeWhenFull=0;
UINT64 TestBase,TestLength;
EFI_STATUS LocateMemoryRegionByName(char *n,EFI_MEMORY_REGION_DESCRIPTOR *d) {
  d->Address=TestBase; d->Length=TestLength; return EFI_SUCCESS;
}
'''

class Handoff(C.Structure):
    _fields_ = [('magic', C.c_uint32), ('width', C.c_uint32), ('height', C.c_uint32),
                ('pitch', C.c_uint32), ('base', C.c_uint64)]

with tempfile.TemporaryDirectory() as directory:
    tmp = pathlib.Path(directory)
    (tmp / 'Library').mkdir()
    (tmp / 'base.h').write_text(stub)
    (tmp / 'Uefi.h').write_text('#include "base.h"\n')
    for name in ('BaseMemoryLib', 'CacheMaintenanceLib', 'MemoryMapHelperLib', 'SerialPortLib', 'TimerLib'):
        (tmp / 'Library' / (name + '.h')).write_text('#include "base.h"\n')
    (tmp / 'support.c').write_text(support)
    subprocess.run(['cc', '-shared', '-fPIC', '-std=c11', '-Wall', '-Werror',
                    '-I' + str(tmp), '-I' + str(root / 'Silicon/Silicium/SiliciumPkg/Include'),
                    str(library / 'FrameBufferSerialPortLib.c'), str(tmp / 'support.c'),
                    '-o', str(tmp / 'log.so')], check=True)
    lib = C.CDLL(str(tmp / 'log.so'))
    lib.SerialPortWrite.argtypes = [C.c_void_p, C.c_size_t]
    lib.SerialPortWrite.restype = C.c_size_t
    backing = C.create_string_buffer(0x10200)
    base, length = C.addressof(backing) + 0x100, 0x10000
    C.c_uint64.in_dll(lib, 'TestBase').value = base
    C.c_uint64.in_dll(lib, 'TestLength').value = length
    handoff = Handoff.from_address(base + length - 0x40)
    cursor = (C.c_uint32 * 2).from_address(base + length - 8)

    def reset():
        C.memset(C.addressof(backing), 0x55, C.sizeof(backing))
        C.memset(base + length - 0x40, 0, 0x40)

    def write(text):
        return lib.SerialPortWrite(text, len(text))

    def guards():
        assert C.string_at(base - 0x100, 0x100) == b'\x55' * 0x100
        assert C.string_at(base + length, 0x100) == b'\x55' * 0x100

    reset()
    assert write(b'\fA') == 2
    assert C.string_at(base + 120 * 48 * 4, length - 0x40 - 120 * 48 * 4) == b'\x55' * (length - 0x40 - 120 * 48 * 4)
    guards()
    reset()
    handoff.magic, handoff.width, handoff.height, handoff.pitch, handoff.base = 0x4F474246, 120, 48, 512, base + 0x100
    assert write(b'\fA\nB\nC\nD') == 8
    assert C.string_at(base, 0x100) == b'\x55' * 0x100 # Actual GOP base used.
    assert C.string_at(base + 0x100 + 512 * 48, 0x100) == b'\x55' * 0x100
    # Scanline padding must not be used as a contiguous-pitch glyph row.
    assert C.string_at(base + 0x100 + 120 * 4, 32) == b'\0' * 32
    guards()
    reset()
    handoff.magic, handoff.width, handoff.height, handoff.pitch, handoff.base = 0x4F474246, 120, 48, 0xFFFFFFFC, base
    assert write(b'\fA') == 2 # Malformed handoff falls back to bounded build geometry.
    guards()
    reset()
    cursor[0], cursor[1] = 0xFFFFFFFE, 0xFFFFFFFE
    assert write(b'A') == 1
    assert list(cursor) == [1, 0]
    guards()
    reset()
    C.c_uint32.in_dll(lib, 'PcdFrameBufferFreezeWhenFull').value = 1
    assert write(b'A\nB\n') == 4
    assert cursor[1] == 0xFFFFFFFF
    before = C.string_at(base, length)
    assert write(b'ignored') == 7
    assert C.string_at(base, length) == before
    assert write(b'\fC') == 2 and list(cursor) == [1, 0]
    guards()
    C.c_uint64.in_dll(lib, 'TestLength').value = 0x20
    before = bytes(backing)
    assert write(b'A') == 0 and bytes(backing) == before
    print('PASS: actual framebuffer logger, dynamic base/pitch, guards, invalid geometry/cursor,')
    print('      line wrapping, frozen-page form-feed reset and undersized metadata region')
