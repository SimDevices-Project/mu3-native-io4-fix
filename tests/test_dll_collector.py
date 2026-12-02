"""Run the stock SDDT collector and the release DLL's initialized enumeration callback in Unicorn."""

import argparse
import hashlib
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

import pefile
from unicorn import UC_HOOK_CODE
from unicorn import x86_const as reg
from test_collector import Collector, GUID, NATIVE, STACK, STUBS, hid

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from tools.build_dll import build

ORIGINAL_SHA = '962c76331306d0839afd40808ea99d83e651d39c4708c448ade0c77e8bc0a1b0'


class NativeDll:
    def __init__(self, release, with_symbols):
        self.image = Collector(release)
        # Symbol names identify test entry/state. Execute only the release image below.
        with pefile.PE(str(release), fast_load=True) as dll, pefile.PE(str(with_symbols), fast_load=True) as debug:
            def text_section(pe):
                section = next(s for s in pe.sections if s.Name.rstrip(b'\0') == b'.text')
                return section.VirtualAddress, section.get_data()

            assert text_section(dll) == text_section(debug), 'DLL .text differs from the symbol build'
            debug_base = debug.OPTIONAL_HEADER.ImageBase
        nm = shutil.which('x86_64-w64-mingw32-nm') or 'nm'
        listing = subprocess.check_output([nm, str(with_symbols)], text=True)
        self.symbols = {}
        for line in listing.splitlines():
            columns = line.split()
            if len(columns) == 3 and columns[2] in (
                    'io4_enum', 'io4_get_guid', 'begin_discovery', 'game', 'hid_class',
                    'next_guid', 'next_enum', 'next_detail'):
                self.symbols[columns[2]] = int(columns[0], 16) - debug_base + self.image.base

    def check_guid_call(self, uc, game):
        """Stop at Win32's once-callback boundary and observe the callback the DLL requests."""
        calls = []
        guid_bytes = bytes(uc.mem_read(GUID, 16))

        def guid(uc, address, size, _):
            assert uc.reg_read(reg.UC_X86_REG_RCX) == GUID
            uc.mem_write(GUID, guid_bytes)
            calls.append('guid')

        def once(uc, address, size, _):
            assert uc.reg_read(reg.UC_X86_REG_RDX) == self.symbols['begin_discovery']
            assert uc.reg_read(reg.UC_X86_REG_R8) == GUID and uc.mem_read(GUID, 16) == guid_bytes
            calls.append('once')
            uc.reg_write(reg.UC_X86_REG_EAX, 1)

        for pointer, stub, callback in (
                (self.symbols['next_guid'], STUBS + 0x800, guid),
                (self.image.imports['InitOnceExecuteOnce'], STUBS + 0x810, once)):
            uc.mem_write(pointer, struct.pack('<Q', stub))
            uc.mem_write(stub, b'\xc3')
            uc.hook_add(UC_HOOK_CODE, callback, begin=stub, end=stub)
        uc.mem_write(game.imports['HidD_GetHidGuid'], struct.pack('<Q', self.symbols['io4_get_guid']))
        cpu = uc.context_save()
        uc.reg_write(reg.UC_X86_REG_RSP, STACK + 0x18000)
        uc.reg_write(reg.UC_X86_REG_RCX, GUID)
        uc.mem_write(GUID, bytes(16))
        uc.emu_start(game.base + 0x28ED87, game.base + 0x28ED8C, count=2000)
        assert uc.reg_read(reg.UC_X86_REG_RIP) == game.base + 0x28ED8C and calls == ['guid', 'once']
        uc.context_restore(cpu)

    def prepare(self, uc, game, stubs):
        dll = self.image
        uc.mem_map(dll.base, dll.size)
        uc.mem_write(dll.base, dll.image)
        for name in ('SetLastError', 'GetLastError', 'memcmp', 'memset'):
            uc.mem_write(dll.imports[name], struct.pack('<Q', stubs[name]))
        for name, address in [('game', game.base), ('next_enum', stubs['SetupDiEnumDeviceInterfaces']),
                              ('next_detail', stubs['SetupDiGetDeviceInterfaceDetailW'])]:
            uc.mem_write(self.symbols[name], struct.pack('<Q', address))
        self.check_guid_call(uc, game)
        uc.mem_write(self.symbols['hid_class'], bytes(uc.mem_read(GUID, 16)))
        # Model the already-initialized import in the emulator only. The original call instruction,
        # its return address and the check inside the release DLL are all executed as shipped.
        uc.mem_write(game.imports['SetupDiEnumDeviceInterfaces'], struct.pack('<Q', self.symbols['io4_enum']))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('original', type=Path, help='Original SDDT 1.50 amdaemon.exe, read only')
    parser.add_argument('--dll', type=Path, default=ROOT / 'dist' / 'mu3-native-io4-fix.dll')
    args = parser.parse_args()
    if hashlib.sha256(args.original.read_bytes()).hexdigest() != ORIGINAL_SHA:
        parser.error('SDDT 1.50 original executable required')
    game = Collector(args.original)
    with tempfile.TemporaryDirectory(prefix='io4-dll-symbols-') as tmp:
        with_symbols = Path(tmp) / args.dll.name
        build(with_symbols, strip=False)
        dll = NativeDll(args.dll, with_symbols)
        paths = [hid(i) for i in range(257)]
        paths[1] = hid(1, 'vid_0ca3&pid_0010')
        paths[2] = hid(2, 'vid_0ca3&pid_0011')
        paths[32] = hid(33, 'VID_0CA3&PID_0021&MI_05')
        paths[79] = hid(80, 'vid_0ca3&pid_0021&mi_04&col02')
        paths[256] = hid(257, NATIVE)
        assert game.collect(paths)[0] == paths[:32]
        found, _, snapshots = game.collect(paths, native_dll=dll)
        assert found == [paths[i] for i in (32, 79, 256, 1, 2)]
        assert snapshots == len(found) + 1, 'game must own a fresh snapshot for each index'
        virtual_io4 = [r'$io4\vid_0ca3', hid(1), paths[32], paths[1]]
        assert game.collect(virtual_io4, native_dll=dll)[0] == virtual_io4
        print('PASS release DLL: original HID GUID call requested native discovery')
        print('PASS release DLL: original collector found ranks 33/80/257, then both fallback boards in order')
        print('PASS release DLL: Segatools virtual path at index zero preserved every original interface in order')


if __name__ == '__main__':
    main()
