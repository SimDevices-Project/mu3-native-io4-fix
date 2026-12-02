/* SDDT 1.50 x64: adapt only the native IO4 discovery calls in this image. */
#include "io4_paths.h"
#include <stdint.h>
#include <string.h>
#include <wincrypt.h>

#if !defined(__x86_64__)
#error This Mod is for x64 amdaemon only.
#endif

enum {
    IO4_GUID_RETURN = 0x28ed8c,
    IO4_ENUM_RETURN = 0x2d35c8,
    HID_GUID_IMPORT = 0x53d198,
    ENUM_IMPORT = 0x53e1b8,
    DETAIL_IMPORT = 0x53e1c0
};
static BYTE *game;
static void (WINAPI *next_guid)(GUID *);
static io4_enum_fn next_enum;
static io4_detail_fn next_detail;
static GUID hid_class;
static INIT_ONCE discovery_once = INIT_ONCE_STATIC_INIT;

static BOOL original_on_disk(void)
{
    static const BYTE expected[] = {
        0x96,0x2c,0x76,0x33,0x13,0x06,0xd0,0x83,0x9a,0xfd,0x40,0x80,0x8e,0xa9,0x9d,0x83,
        0xe6,0x51,0xd3,0x9c,0x47,0x08,0xc4,0x48,0xad,0xe0,0xc7,0x7e,0x8b,0xc0,0xa1,0xb0
    };
    WCHAR path[32768];
    DWORD length = GetModuleFileNameW(NULL, path, ARRAYSIZE(path));
    if (!length || length >= ARRAYSIZE(path)) return FALSE;
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                              NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) return FALSE;
    LARGE_INTEGER size;
    HANDLE mapping = NULL;
    if (GetFileSizeEx(file, &size) && size.QuadPart == 11468800)
        mapping = CreateFileMappingW(file, NULL, PAGE_READONLY, 0, 0, NULL);
    CloseHandle(file);
    if (!mapping) return FALSE;
    const BYTE *view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
    CloseHandle(mapping);
    if (!view) return FALSE;
    BYTE digest[sizeof(expected)];
    DWORD digest_size = sizeof(digest);
    BOOL valid = CryptHashCertificate2(L"SHA256", 0, NULL, view, size.LowPart, digest, &digest_size)
                 && digest_size == sizeof(expected) && !memcmp(digest, expected, sizeof(expected));
    UnmapViewOfFile(view);
    return valid;
}

/* Both slots are aligned data imports in the known game's read-only IAT. */
static BOOL set_import(void *volatile *slot, void *before, void *after)
{
    DWORD protection, ignored;
    if (!before || !VirtualProtect((void *)slot, sizeof(*slot), PAGE_READWRITE, &protection))
        return FALSE;
    void *previous = InterlockedCompareExchangePointer(slot, after, before);
    VirtualProtect((void *)slot, sizeof(*slot), protection, &ignored);
    return previous == before;
}

static BOOL WINAPI io4_enum(HDEVINFO set, PSP_DEVINFO_DATA device, const GUID *guid,
                            DWORD index, PSP_DEVICE_INTERFACE_DATA result)
{
    if (__builtin_return_address(0) == game + IO4_ENUM_RETURN && !device && guid
        && IsEqualGUID(guid, &hid_class))
        return io4_enum_path(set, guid, index, result, next_enum, next_detail);
    return next_enum(set, device, guid, index, result);
}

static BOOL CALLBACK begin_discovery(PINIT_ONCE once, PVOID parameter, PVOID *context)
{
    (void)once;
    (void)context;
    if (!original_on_disk()) {
        OutputDebugStringA("[mu3-native-io4] unsupported amdaemon SHA-256; using original discovery\n");
        return TRUE;
    }
    hid_class = *(const GUID *)parameter;
    /* mu3hook's startup has finished. Preserve its current SetupAPI chain. */
    next_enum = *(io4_enum_fn *)(game + ENUM_IMPORT);
    next_detail = *(io4_detail_fn *)(game + DETAIL_IMPORT);
    if (next_detail && set_import((void *volatile *)(game + ENUM_IMPORT), next_enum, io4_enum))
        OutputDebugStringA("[mu3-native-io4] native IO4 discovery active\n");
    else
        OutputDebugStringA("[mu3-native-io4] could not enable native IO4 discovery\n");
    return TRUE;
}

static void WINAPI io4_get_guid(GUID *guid)
{
    next_guid(guid);
    if (guid && __builtin_return_address(0) == game + IO4_GUID_RETURN) {
        DWORD saved = GetLastError();
        InitOnceExecuteOnce(&discovery_once, begin_discovery, guid, NULL);
        SetLastError(saved);
    }
}

static BOOL supported_layout(void)
{
    if (!game || GetModuleHandleW(L"amdaemon.exe") != (HMODULE)game) return FALSE;
    const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)game;
    const IMAGE_NT_HEADERS64 *nt = (const IMAGE_NT_HEADERS64 *)(game + dos->e_lfanew);
    return nt->Signature == IMAGE_NT_SIGNATURE && nt->FileHeader.Machine == IMAGE_FILE_MACHINE_AMD64
        && nt->FileHeader.TimeDateStamp == 0x5f6d9791 && nt->OptionalHeader.SizeOfImage == 0xaf0000
        && !memcmp(game + IO4_GUID_RETURN - 5, "\xe8\x80\x28\x12\x00", 5)
        && !memcmp(game + 0x3b160c, "\xff\x25\x86\xbb\x18\x00", 6)
        && !memcmp(game + IO4_ENUM_RETURN - 6, "\xff\x15\xf0\xab\x26\x00", 6)
        && !memcmp(game + 0x2b80dd, "\x85\xc0\x75\x07\xfe\xc3\x80\xfb\x20\x72\xd8", 11);
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    game = (BYTE *)GetModuleHandleW(NULL);
    if (!supported_layout()) {
        OutputDebugStringA("[mu3-native-io4] unsupported host; inactive\n");
        return TRUE;
    }
    /* Keep callback addresses valid for the lifetime of this process. */
    HMODULE pinned;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                            (LPCWSTR)instance, &pinned)) return TRUE;
    next_guid = *(void (WINAPI **)(GUID *))(game + HID_GUID_IMPORT);
    if (set_import((void *volatile *)(game + HID_GUID_IMPORT), next_guid, io4_get_guid))
        OutputDebugStringA("[mu3-native-io4] loaded; waiting for native IO4 discovery\n");
    return TRUE;
}
