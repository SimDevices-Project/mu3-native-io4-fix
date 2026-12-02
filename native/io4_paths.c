#include "io4_paths.h"

#include <stddef.h>
#include <wchar.h>

enum { IO4_SLOTS = 32, IO4_PATH_CHARS = 260 };
enum path_rank { UNRELATED, SEGA, PREFERRED, VIRTUAL_IO4 };

/* DevicePath begins at offset 4 even on x64, where SetupAPI requires cbSize=8. */
struct detail_buffer {
    DWORD cbSize;
    WCHAR path[IO4_PATH_CHARS];
};
_Static_assert(offsetof(struct detail_buffer, path) ==
               offsetof(SP_DEVICE_INTERFACE_DETAIL_DATA_W, DevicePath),
               "unexpected SetupAPI device path layout");

static BOOL field_equals(const WCHAR *field, const WCHAR *end, const WCHAR *key)
{
    while (field != end && *key) {
        WCHAR c = *field++;
        if (c >= L'A' && c <= L'Z')
            c += L'a' - L'A';
        if (c != *key++)
            return FALSE;
    }
    return field == end && !*key;
}

static enum path_rank rank_path(HDEVINFO set, SP_DEVICE_INTERFACE_DATA *item,
                                io4_detail_fn detail)
{
    struct detail_buffer data = { .cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W) };
    DWORD size = 0;
    const size_t offset = offsetof(struct detail_buffer, path);
    if (!detail(set, item, (PSP_DEVICE_INTERFACE_DETAIL_DATA_W)&data,
                sizeof(data), &size, NULL) ||
        size < offset + sizeof(WCHAR) || size > sizeof(data) ||
        (size - offset) % sizeof(WCHAR) != 0)
        return UNRELATED;

    size_t length = (size - offset) / sizeof(WCHAR);
    const WCHAR *end = wmemchr(data.path, L'\0', length);
    if (!end)
        return UNRELATED;
    const WCHAR *separator = wmemchr(data.path, L'#', end - data.path);
    if (!separator)
        return field_equals(data.path, end, L"$io4\\vid_0ca3") ? VIRTUAL_IO4 : UNRELATED;

    /* Match whole fields inside the hardware ID. Instance IDs may contain
     * the same text, and a longer VID/PID can also start with our digits. */
    BOOL sega = FALSE, preferred_pid = FALSE;
    const WCHAR *field = separator + 1;
    for (;;) {
        const WCHAR *next = field;
        while (next != end && *next != L'&' && *next != L'#')
            ++next;
        if (field_equals(field, next, L"vid_0ca3"))
            sega = TRUE;
        if (field_equals(field, next, L"pid_0021"))
            preferred_pid = TRUE;
        if (sega && preferred_pid)
            return PREFERRED;
        if (next == end || *next == L'#')
            return sega ? SEGA : UNRELATED;
        field = next + 1;
    }
}

BOOL io4_enum_path(HDEVINFO set, const GUID *guid, DWORD index,
                   PSP_DEVICE_INTERFACE_DATA out, io4_enum_fn enumerate,
                   io4_detail_fn detail)
{
    if (set == NULL || set == INVALID_HANDLE_VALUE) {
        SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }
    if (!guid || !enumerate || !detail) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if (!out || out->cbSize != sizeof(*out)) {
        SetLastError(ERROR_INVALID_USER_BUFFER);
        return FALSE;
    }
    if (index >= IO4_SLOTS) {
        SetLastError(ERROR_NO_MORE_ITEMS);
        return FALSE;
    }

    /* The stock game creates a new set for each index. Reserved fields and
     * positions from a previous snapshot cannot be reused, even if Windows
     * gives the new set the same numeric handle. */
    SP_DEVICE_INTERFACE_DATA ordinary[IO4_SLOTS];
    DWORD ordinary_count = 0, preferred_count = 0;
    for (ULONGLONG raw = 0; raw <= MAXDWORD; ++raw) {
        SP_DEVICE_INTERFACE_DATA item = { .cbSize = sizeof(item) };
        if (!enumerate(set, NULL, guid, (DWORD)raw, &item)) {
            if (GetLastError() != ERROR_NO_MORE_ITEMS)
                return FALSE;
            break;
        }

        enum path_rank rank = rank_path(set, &item, detail);
        /* Segatools puts its emulated IO4 first. Let its provider serve the
         * original indexes so the game keeps selecting that board. */
        if (raw == 0 && rank == VIRTUAL_IO4) {
            if (index != 0 && !enumerate(set, NULL, guid, index, &item))
                return FALSE;
            *out = item;
            return TRUE;
        }
        if (rank == PREFERRED) {
            if (preferred_count == index) {
                *out = item;
                return TRUE;
            }
            ++preferred_count;
        } else if (rank == SEGA && ordinary_count <= index) {
            ordinary[ordinary_count++] = item;
        }
    }

    DWORD remaining = index - preferred_count;
    if (remaining < ordinary_count) {
        *out = ordinary[remaining];
        return TRUE;
    }
    SetLastError(ERROR_NO_MORE_ITEMS);
    return FALSE;
}
