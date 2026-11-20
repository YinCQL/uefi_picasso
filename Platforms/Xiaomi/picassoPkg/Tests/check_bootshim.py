#!/usr/bin/env python3
"""Check shim relocation/control flow with Unicorn; cache hardware still needs a device."""
import pathlib
import struct
import subprocess
import tempfile
from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_CODE
from unicorn.arm64_const import UC_ARM64_REG_PC, UC_ARM64_REG_X0, UC_ARM64_REG_X8, UC_ARM64_REG_X9

root = pathlib.Path(__file__).resolve().parents[4]
fd_base, fd_size = 0x200000, 0x1000
payload = bytes((i * 17 + 9) & 255 for i in range(fd_size))
with tempfile.TemporaryDirectory() as directory:
    tmp = pathlib.Path(directory)
    for header in (0, 1):
        subprocess.run(['/usr/lib/llvm-18/bin/clang', '--target=aarch64-none-elf', '-c',
                        '-DFD_BASE=' + str(fd_base), '-DFD_SIZE=' + str(fd_size),
                        '-DREQUIRES_KERNEL_HEADER=' + str(header), str(root / 'BootShim/BootShim.S'),
                        '-o', str(tmp / 'shim.o')], check=True)
        subprocess.run(['/usr/lib/llvm-18/bin/llvm-objcopy', '-O', 'binary', str(tmp / 'shim.o'), str(tmp / 'shim.bin')], check=True)
        shim = (tmp / 'shim.bin').read_bytes()
        symbols = subprocess.check_output(['/usr/lib/llvm-18/bin/llvm-nm', '-n', str(tmp / 'shim.o')], text=True)
        offsets = {line.split()[2]: int(line.split()[0], 16) for line in symbols.splitlines() if len(line.split()) == 3}
        assert offsets['_Payload'] == len(shim)
        if header:
            assert shim[56:60] == b'ARM\x64'
            assert struct.unpack_from('<QQ', shim, 8) == (fd_base, fd_size + len(shim))
        disassembly = subprocess.check_output(['/usr/lib/llvm-18/bin/llvm-objdump', '-d', str(tmp / 'shim.o')], text=True)
        operations = {}
        for line in disassembly.splitlines():
            if ':' not in line: continue
            try: at = int(line.split(':')[0].strip(), 16)
            except ValueError: continue
            if 'mrs' in line and 'CTR_EL0' in line: operations[at] = 'ctr'
            if 'dc\t' in line or 'dc ' in line:
                if 'cvac' in line: operations[at] = 'clean'
            if 'iallu' in line: operations[at] = 'icache'
        assert set(operations.values()) == {'ctr', 'clean', 'icache'}
        for in_place in (False, True):
            for line_bytes in (32, 64, 128):
                entry = fd_base - len(shim) if in_place else 0x100000
                uc = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
                uc.mem_map(0x100000, 0x2000)
                uc.mem_map(0x1FF000, 0x3000)
                uc.mem_write(entry, shim + payload)
                uc.reg_write(UC_ARM64_REG_X0, 0xB7F00100)
                cleaned, invalidations, reached = [], [], []
                def hook(machine, pc, size, _):
                    if pc == fd_base:
                        reached.append(pc)
                        machine.emu_stop()
                        return
                    kind = operations.get(pc - entry)
                    if kind == 'ctr':
                        machine.reg_write(UC_ARM64_REG_X9, (line_bytes.bit_length() - 3) << 16)
                    elif kind == 'clean':
                        cleaned.append(machine.reg_read(UC_ARM64_REG_X8))
                    elif kind == 'icache':
                        invalidations.append(pc)
                    if kind:
                        # Emulate maintenance instructions: this proves range/control
                        # flow and register preservation, not physical cache coherence.
                        machine.reg_write(UC_ARM64_REG_PC, pc + 4)
                uc.hook_add(UC_HOOK_CODE, hook)
                uc.emu_start(entry, fd_base + fd_size, count=10000)
                assert reached == [fd_base]
                assert bytes(uc.mem_read(fd_base, fd_size)) == payload
                assert uc.reg_read(UC_ARM64_REG_X0) == 0xB7F00100
                assert cleaned == list(range(fd_base, fd_base + fd_size, line_bytes))
                assert len(invalidations) == 1
    print('PASS: shim header/literal layout, copied and in-place entry, x0 preservation,')
    print('      32/64/128-byte maintenance ranges; physical cache coherence requires hardware')
