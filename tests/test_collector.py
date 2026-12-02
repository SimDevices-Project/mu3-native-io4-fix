"""Execute SDDT 1.50's original and installed HID collectors against a mock SetupAPI."""

import argparse
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import uuid

import pefile
from unicorn import Uc, UC_ARCH_X86, UC_HOOK_CODE, UC_MODE_64
from unicorn import x86_const as reg


STACK = 0x100000
DATA = 0x200000
GUID = DATA + 0x80
OUTPUT = DATA + 0x200
STUBS = 0x300000
STOP = STUBS + 0xF00
SLOT = 260 * 2
CAPACITY = 32
SIZE = SLOT * CAPACITY + 2
EMPTY = 0x81000015
INVALID = 0x81000003
GUARD = b'\xa5' * 32
PRESERVED = (reg.UC_X86_REG_RBX, reg.UC_X86_REG_RBP, reg.UC_X86_REG_RSI,
             reg.UC_X86_REG_RDI, reg.UC_X86_REG_R12, reg.UC_X86_REG_R13,
             reg.UC_X86_REG_R14, reg.UC_X86_REG_R15)
ARG_REGS = (reg.UC_X86_REG_RCX, reg.UC_X86_REG_RDX, reg.UC_X86_REG_R8, reg.UC_X86_REG_R9)


def hid(index, hardware='vid_1234&pid_0001'):
    return rf'\\?\hid#{hardware}#device{index}#{{4d1e55b2-f16f-11cf-88cb-001111000030}}'


NATIVE = 'vid_0ca3&pid_0021&mi_04&col01'


class Collector:
    def __init__(self, executable):
        with pefile.PE(str(executable), fast_load=True) as pe:
            pe.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY['IMAGE_DIRECTORY_ENTRY_IMPORT']])
            self.image = pe.get_memory_mapped_image()
            self.base = pe.OPTIONAL_HEADER.ImageBase
            self.size = pe.OPTIONAL_HEADER.SizeOfImage
            self.imports = {entry.name.decode(): entry.address for dll in pe.DIRECTORY_ENTRY_IMPORT
                            for entry in dll.imports if entry.name}

    def collect(self, paths, *, null_guid=False, null_output=False, no_snapshot=False, native_dll=None):
        """Only imported functions are simulated. The collector runs through its original RET."""
        uc = Uc(UC_ARCH_X86, UC_MODE_64)
        uc.mem_map(self.base, self.size)
        uc.mem_write(self.base, self.image)
        uc.mem_map(STACK, 0x20000)
        uc.mem_map(DATA, 0x6000)
        uc.mem_map(STUBS, 0x1000)
        uc.mem_write(GUID, uuid.UUID('4d1e55b2-f16f-11cf-88cb-001111000030').bytes_le)
        uc.mem_write(OUTPUT - len(GUARD), GUARD)
        uc.mem_write(OUTPUT, b'\xcc' * SIZE)
        uc.mem_write(OUTPUT + SIZE, GUARD)
        uc.reg_write(reg.UC_X86_REG_GS_BASE, DATA)
        uc.mem_write(DATA + 0x10, struct.pack('<Q', STACK))  # StackLimit for __chkstk
        uc.mem_write(self.base + 0xA1D980, struct.pack('<Q', 1))  # Original helper's initialized lock

        rsp = STACK + 0x1F008
        uc.mem_write(rsp, struct.pack('<Q', STOP))
        uc.reg_write(reg.UC_X86_REG_RSP, rsp)
        uc.reg_write(reg.UC_X86_REG_RCX, 0 if null_guid else GUID)
        uc.reg_write(reg.UC_X86_REG_RDX, 0 if null_output else OUTPUT)
        for i, register in enumerate(PRESERVED):
            uc.reg_write(register, 0x4455667700 + i)

        visited = []
        opens = closes = last_error = 0
        live_handles = set()

        def u32(pointer):
            return int.from_bytes(uc.mem_read(pointer, 4), 'little')

        def mock(name):
            nonlocal opens, closes, last_error
            a, b, c, d = [uc.reg_read(r) for r in ARG_REGS]
            sp = uc.reg_read(reg.UC_X86_REG_RSP)
            assert sp % 16 == 8, (name, 'Win64 call stack alignment')
            if name == 'SetupDiGetClassDevsW':
                assert (a, b, c, d) == (GUID, 0, 0, 0x12)
                if no_snapshot:
                    return 0xFFFFFFFFFFFFFFFF
                opens += 1
                live_handles.add(opens)
                return opens
            if name == 'SetupDiDestroyDeviceInfoList':
                live_handles.remove(a)
                closes += 1
                return 1
            if name == 'SetupDiEnumDeviceInterfaces':
                assert a in live_handles and (b, c) == (0, GUID)
                interface = int.from_bytes(uc.mem_read(sp + 40, 8), 'little')
                assert u32(interface) == 32
                if native_dll is None:
                    assert d == len(visited), ('index repeated or skipped', d, len(visited))
                visited.append(d)
                if d >= len(paths):
                    last_error = 259  # ERROR_NO_MORE_ITEMS
                    return 0
                uc.mem_write(interface + 24, struct.pack('<II', d, a))
                return 1
            if name == 'SetupDiGetDeviceInterfaceDetailW':
                assert a in live_handles and u32(b) == 32
                index, owner = struct.unpack('<II', uc.mem_read(b + 24, 8))
                assert owner == a, 'interface record came from a different snapshot'
                path = paths[index]
                if path is None:  # A device was removed after enumeration.
                    last_error = 1167  # ERROR_DEVICE_NOT_CONNECTED
                    return 0
                encoded = (path + '\0').encode('utf-16-le')
                required = 4 + len(encoded)
                size_out = int.from_bytes(uc.mem_read(sp + 40, 8), 'little')
                if size_out:
                    uc.mem_write(size_out, struct.pack('<I', required))
                if c == 0 or d < required:
                    last_error = 122  # ERROR_INSUFFICIENT_BUFFER
                    return 0
                assert u32(c) == 8 and d >= required
                uc.mem_write(c + 4, encoded)
                return 1
            if name == 'GetLastError':
                return last_error
            if name == 'SetLastError':
                last_error = a
                return 0
            if name == 'memcmp':
                lhs, rhs = bytes(uc.mem_read(a, c)), bytes(uc.mem_read(b, c))
                return (lhs > rhs) - (lhs < rhs)
            if name == 'memset':
                uc.mem_write(a, bytes([b & 255]) * c)
                return a
            if name in ('memcpy', 'memmove'):
                uc.mem_write(a, bytes(uc.mem_read(b, c)))
                return a
            if name == 'wcscpy_s':
                raw = bytes(uc.mem_read(c, 2 * b))
                length = next((i for i in range(0, len(raw), 2) if raw[i:i+2] == b'\0\0'), None)
                assert length is not None, 'unterminated or oversized path passed to wcscpy_s'
                uc.mem_write(a, raw[:length + 2])
                return 0
            assert name in ('EnterCriticalSection', 'LeaveCriticalSection'), name
            return 0

        def call(uc, address, size, name):
            result = mock(name)
            # Win64 gives callees ownership of these registers, including for successful calls.
            for register in (*ARG_REGS, reg.UC_X86_REG_R10, reg.UC_X86_REG_R11):
                uc.reg_write(register, 0xCCCCCCCCCCCCCCCC)
            uc.reg_write(reg.UC_X86_REG_RAX, result)

        names = ('SetupDiGetClassDevsW', 'SetupDiDestroyDeviceInfoList', 'SetupDiEnumDeviceInterfaces',
                 'SetupDiGetDeviceInterfaceDetailW', 'GetLastError', 'memset', 'memcpy', 'memmove',
                 'wcscpy_s', 'EnterCriticalSection', 'LeaveCriticalSection')
        if native_dll:
            names += ('SetLastError', 'memcmp')
        stubs = {}
        for i, name in enumerate(names):
            stub = STUBS + i * 16
            stubs[name] = stub
            if name in self.imports:
                uc.mem_write(self.imports[name], struct.pack('<Q', stub))
            uc.mem_write(stub, b'\xc3')
            uc.hook_add(UC_HOOK_CODE, call, user_data=name, begin=stub, end=stub)

        if native_dll:
            native_dll.prepare(uc, self, stubs)
        uc.emu_start(self.base + 0x2B8060, STOP, count=4_000_000)
        assert uc.reg_read(reg.UC_X86_REG_RIP) == STOP, 'collector did not return'
        assert uc.reg_read(reg.UC_X86_REG_RSP) == rsp + 8
        for i, register in enumerate(PRESERVED):
            assert uc.reg_read(register) == 0x4455667700 + i, ('clobbered nonvolatile register', register)
        assert not live_handles and opens == closes
        assert uc.mem_read(OUTPUT - len(GUARD), len(GUARD)) == GUARD
        assert uc.mem_read(OUTPUT + SIZE, len(GUARD)) == GUARD
        status = uc.reg_read(reg.UC_X86_REG_EAX)
        raw = bytes(uc.mem_read(OUTPUT, SIZE))
        if null_guid or null_output:
            assert status == INVALID and raw == b'\xcc' * SIZE and not visited
            return
        count = raw[-2]
        assert count <= CAPACITY and raw[-1] == 0 and status == (0 if count else EMPTY)
        result = []
        for i in range(count):
            slot = raw[SLOT*i:SLOT*(i+1)].decode('utf-16-le')
            path, separator, _ = slot.partition('\0')
            assert path and separator, ('invalid output path', i)
            result.append(path)
        return result, visited, opens


def check(original, installed):
    old, new = Collector(original), Collector(installed)
    for position in (1, 32, 33, 80, 257):
        target = hid(position, NATIVE)
        paths = [hid(i) for i in range(position-1)] + [target]
        before, _, _ = old.collect(paths)
        assert before == paths[:CAPACITY]
        after, indices, snapshots = new.collect(paths)
        assert after == [target] and indices[-1] == len(paths) and snapshots == 1
        print(f'Position {position}: original {"found" if target in before else "missed"}, installed found')

    fallback = [hid(i, 'VID_0CA3&PID_0021') for i in range(38)]
    extra = [hid(50, 'VID_0CA3&PID_1234')]
    native = [hid(60+i, NATIVE) for i in range(3)]
    none = [hid(i) for i in range(80)]
    # The path is case-insensitive for matching, but the returned path is used verbatim.
    mixed = hid(70, 'ViD_0Ca3&pId_0021&Mi_04&cOl01').replace('hid#', 'HID#')
    near = [hid(71, 'vid_0ca3&pid_0021&mi_04&col02'), hid(72, 'vid_0ca3&pid_0021&mi_05')]
    with_rev = hid(73, 'vid_0ca3&pid_0021&rev_0100&mi_04&col01')
    longest = hid(90, NATIVE).ljust(259, 'x')
    for title, paths, expected in (
            ('empty', [], []),
            ('absent', none, []),
            ('other native IO4 hardware ID', none + fallback[:1], fallback[:1]),
            ('SEGA fallback order', extra + near + fallback, (extra + near + fallback)[:CAPACITY]),
            ('native gets priority even with a full table', fallback + native, native + fallback[:29]),
            ('preserve mixed case', near + [mixed], [mixed] + near),
            ('optional hardware revision', near + [with_rev], [with_rev] + near),
            ('preserve repeated paths', [near[0], native[0], near[0], native[0]],
             [native[0], native[0], near[0], near[0]]),
            ('more native paths than slots', [hid(i, NATIVE) for i in range(35)],
             [hid(i, NATIVE) for i in range(32)]),
            ('device removed, 259- and 260-character paths', [None, longest + 'x', longest, None, native[0]],
             [longest, native[0]]),
            ('VID in instance or unrelated hardware ID', [hid(0) + '#vid_0ca3', hid(1, 'vid_0ca30&pid_0021'),
                                                         hid(2, 'xvid_0ca3&pid_0021'), native[0]], native[:1]),
    ):
        actual, visited, snapshots = new.collect(paths)
        assert actual == expected, (title, actual, expected)
        assert snapshots == 1 and visited[-1] == len(paths), title
        print(f'PASS {title}')
    for collector in (old, new):
        collector.collect([], null_guid=True)
        collector.collect([], null_output=True)
        assert collector.collect([], no_snapshot=True) == ([], [], 0)
    print('PASS invalid arguments, unavailable snapshot, ABI and output bounds')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('original', type=Path, help='Supported original amdaemon.exe (read only)')
    args = parser.parse_args()
    installer = Path(__file__).resolve().parents[1] / 'IO4Fix.ps1'
    with tempfile.TemporaryDirectory(prefix='io4-collector-') as tmp:
        installed = Path(tmp) / 'amdaemon.exe'
        shutil.copyfile(args.original, installed)
        subprocess.run(['powershell.exe', '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File',
                        str(installer), '-Action', 'Install', '-GameDirectory', tmp], check=True)
        check(args.original, installed)


if __name__ == '__main__':
    main()
