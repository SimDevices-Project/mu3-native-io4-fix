/* Windows host regression. Link with the same native/io4_paths.c used by the DLL. */
#include "../native/io4_paths.h"
#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#ifdef NDEBUG
#error This regression requires active assertions.
#endif

#define PATH_FOR(id) L"\\\\?\\hid#" id L"#instance#{4d1e55b2-f16f-11cf-88cb-001111000030}"
#define ARRAY_COUNT(a) (sizeof(a) / sizeof((a)[0]))

static const GUID hid_guid = {0x4d1e55b2, 0xf16f, 0x11cf, {0x88,0xcb,0,0x11,0x11,0,0,0x30}};
static const wchar_t other[] = PATH_FOR(L"vid_1234&pid_0021");
static const wchar_t fallback[] = PATH_FOR(L"vid_0ca3&pid_1234");
static const wchar_t io4[] = PATH_FOR(L"vid_0ca3&pid_0021&mi_04&col01");
static const wchar_t mi05[] = PATH_FOR(L"ViD_0cA3&pID_0021&MI_05");
static const wchar_t col02[] = PATH_FOR(L"pid_0021&rev_0100&vid_0ca3&mi_04&col02");
static const wchar_t bare[] = PATH_FOR(L"vid_0ca3&pid_0021");

struct device {
    const wchar_t *path;
    enum { OK, BAD_SIZE, NO_TERMINATOR } malformed;
};

struct snapshot {
    struct device devices[260];
    DWORD count;
    DWORD error, error_index;
};

/* Reserved is deliberately valid only on the HDEVINFO that supplied it. */
static BOOL WINAPI mock_enum(HDEVINFO set, PSP_DEVINFO_DATA dev, const GUID *guid,
                             DWORD index, PSP_DEVICE_INTERFACE_DATA out)
{
    struct snapshot *s = set;
    assert(dev == NULL && IsEqualGUID(guid, &hid_guid));
    assert(out && out->cbSize == sizeof(*out));
    if (s->error && index == s->error_index) {
        SetLastError(s->error);
        return FALSE;
    }
    if (index >= s->count) {
        SetLastError(ERROR_NO_MORE_ITEMS);
        return FALSE;
    }
    out->InterfaceClassGuid = *guid;
    out->Flags = SPINT_ACTIVE;
    out->Reserved = (ULONG_PTR)&s->devices[index];
    return TRUE;
}

static BOOL WINAPI mock_detail(HDEVINFO set, PSP_DEVICE_INTERFACE_DATA data,
                               PSP_DEVICE_INTERFACE_DETAIL_DATA_W detail, DWORD capacity,
                               PDWORD required, PSP_DEVINFO_DATA dev)
{
    struct snapshot *s = set;
    struct device *item = (void *)data->Reserved;
    const DWORD offset = offsetof(SP_DEVICE_INTERFACE_DETAIL_DATA_W, DevicePath);
    assert(dev == NULL && data->cbSize == sizeof(*data));
    assert(IsEqualGUID(&data->InterfaceClassGuid, &hid_guid) && data->Flags == SPINT_ACTIVE);
    assert(data->Reserved >= (ULONG_PTR)&s->devices[0] &&
           data->Reserved < (ULONG_PTR)&s->devices[s->count]);
    if (!item->path) {
        SetLastError(ERROR_DEVICE_NOT_CONNECTED);
        return FALSE;
    }
    DWORD bytes = (DWORD)((wcslen(item->path) + 1) * sizeof(wchar_t));
    if (required)
        *required = bytes + offset;
    if (!detail || capacity < offset + bytes) {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
    assert(detail->cbSize == sizeof(*detail));
    memcpy((BYTE *)detail + offset, item->path, bytes);
    if (item->malformed == BAD_SIZE && required)
        *required = capacity + sizeof(wchar_t);
    if (item->malformed == NO_TERMINATOR)
        memset((BYTE *)detail + offset + bytes - sizeof(wchar_t), 0x55,
               capacity - offset - bytes + sizeof(wchar_t));
    return TRUE;
}

static void append(struct snapshot *s, const wchar_t *path)
{
    assert(s->count < ARRAY_COUNT(s->devices));
    s->devices[s->count++].path = path;
}

static void expect(struct snapshot *s, DWORD requested, int original_index, DWORD error)
{
    struct {
        BYTE before[16];
        SP_DEVICE_INTERFACE_DATA data;
        BYTE after[16];
    } result, initial;
    memset(&result, 0xa5, sizeof(result));
    result.data.cbSize = sizeof(result.data);
    initial = result;
    SetLastError(ERROR_SUCCESS);
    BOOL ok = io4_enum_path(s, &hid_guid, requested, &result.data, mock_enum, mock_detail);
    DWORD last_error = GetLastError();
    assert(memcmp(result.before, initial.before, sizeof(result.before)) == 0);
    assert(memcmp(result.after, initial.after, sizeof(result.after)) == 0);
    if (original_index < 0) {
        assert(!ok && last_error == error);
        assert(memcmp(&result.data, &initial.data, sizeof(result.data)) == 0);
        return;
    }
    assert(ok && result.data.Reserved == (ULONG_PTR)&s->devices[original_index]);
    /* Repeat the caller's normal detail lookup using the same real-format interface record. */
    union {
        SP_DEVICE_INTERFACE_DETAIL_DATA_W detail;
        BYTE bytes[offsetof(SP_DEVICE_INTERFACE_DETAIL_DATA_W, DevicePath) + 260 * sizeof(wchar_t)];
    } path;
    path.detail.cbSize = sizeof(path.detail);
    assert(mock_detail(s, &result.data, &path.detail, sizeof(path), NULL, NULL));
    assert(wcscmp(path.detail.DevicePath, s->devices[original_index].path) == 0);
}

static void test_late_and_absent(void)
{
    const DWORD positions[] = {1, 32, 33, 80, 257};
    for (size_t n = 0; n < ARRAY_COUNT(positions); n++) {
        struct snapshot s = {0};
        while (s.count < positions[n] - 1)
            append(&s, other);
        append(&s, io4);
        expect(&s, 0, positions[n] - 1, 0);
        expect(&s, 1, -1, ERROR_NO_MORE_ITEMS);
    }
    struct snapshot absent = {0};
    expect(&absent, 0, -1, ERROR_NO_MORE_ITEMS);
    for (int i = 0; i < 80; i++)
        append(&absent, other);
    expect(&absent, 0, -1, ERROR_NO_MORE_ITEMS);
}

static void test_ranking_and_capacity(void)
{
    struct snapshot s = {0};
    for (int i = 0; i < 40; i++)
        append(&s, fallback);
    for (int i = 0; i < 32; i++)
        expect(&s, i, i, 0);
    append(&s, mi05);
    append(&s, col02);
    append(&s, io4);
    append(&s, bare);
    append(&s, mi05);
    for (int i = 0; i < 32; i++)
        expect(&s, i, i < 5 ? 40 + i : i - 5, 0);
    for (int i = 0; i < 40; i++)
        append(&s, io4);
    for (int i = 0; i < 32; i++)
        expect(&s, i, 40 + i, 0);
    expect(&s, 32, -1, ERROR_NO_MORE_ITEMS);
    expect(&s, MAXDWORD, -1, ERROR_NO_MORE_ITEMS);
}

static void test_details_and_errors(void)
{
    wchar_t longest[261];
    memcpy(longest, io4, sizeof(io4));
    for (size_t i = wcslen(io4); i < 259; i++)
        longest[i] = L'x';
    longest[259] = L'\0';
    wchar_t oversized[261];
    memcpy(oversized, longest, 260 * sizeof(wchar_t));
    oversized[259] = L'x';
    oversized[260] = L'\0';
    struct snapshot s = {0};
    append(&s, NULL);                 /* Disconnected between enum and detail. */
    append(&s, oversized);
    append(&s, bare);
    s.devices[2].malformed = BAD_SIZE;
    append(&s, bare);
    s.devices[3].malformed = NO_TERMINATOR;
    append(&s, longest);
    append(&s, fallback);
    expect(&s, 0, 4, 0);
    expect(&s, 1, 5, 0);
    expect(&s, 2, -1, ERROR_NO_MORE_ITEMS);
    s.error = ERROR_ACCESS_DENIED;
    s.error_index = 1;
    expect(&s, 0, -1, ERROR_ACCESS_DENIED);
}

static void test_hardware_tokens_and_snapshot_identity(void)
{
    struct snapshot a = {0}, b = {0};
    append(&a, L"\\\\?\\hid#vid_1234&pid_abcd#vid_0ca3&pid_0021#guid");
    append(&a, PATH_FOR(L"vid_0ca30&pid_0021"));
    append(&a, PATH_FOR(L"xvid_0ca3&pid_0021"));
    append(&a, PATH_FOR(L"vid_0ca3&pid_00210"));
    append(&a, col02);
    append(&b, io4);
    append(&b, fallback);
    expect(&a, 0, 4, 0);
    expect(&b, 0, 0, 0);
    expect(&a, 1, 3, 0);
    expect(&b, 1, 1, 0);
    expect(&a, 2, -1, ERROR_NO_MORE_ITEMS);
    /* Windows may recycle the same numeric HDEVINFO for a different snapshot. */
    a.devices[4].path = other;
    a.devices[2].path = bare;
    expect(&a, 0, 2, 0);
}

static void test_virtual_io4_keeps_provider_order(void)
{
    struct snapshot s = {0};
    append(&s, L"$io4\\vid_0ca3");
    expect(&s, 0, 0, 0);
    expect(&s, 1, -1, ERROR_NO_MORE_ITEMS);

    append(&s, other);
    append(&s, fallback);
    append(&s, io4);
    for (DWORD i = 0; i < s.count; ++i)
        expect(&s, i, i, 0);
    expect(&s, s.count, -1, ERROR_NO_MORE_ITEMS);

    s.devices[0].path = L"$io4\\vid_0ca30";
    expect(&s, 0, 3, 0);   /* A lookalike must not disable native filtering. */
}

static void test_invalid_arguments(void)
{
    struct snapshot s = {0};
    SP_DEVICE_INTERFACE_DATA out = { .cbSize = sizeof(out) };
    assert(!io4_enum_path(INVALID_HANDLE_VALUE, &hid_guid, 0, &out, mock_enum, mock_detail));
    assert(GetLastError() == ERROR_INVALID_HANDLE);
    assert(!io4_enum_path(&s, NULL, 0, &out, mock_enum, mock_detail));
    assert(GetLastError() == ERROR_INVALID_PARAMETER);
    assert(!io4_enum_path(&s, &hid_guid, 0, NULL, mock_enum, mock_detail));
    assert(GetLastError() == ERROR_INVALID_USER_BUFFER);
    out.cbSize--;
    SP_DEVICE_INTERFACE_DATA untouched = out;
    assert(!io4_enum_path(&s, &hid_guid, 0, &out, mock_enum, mock_detail));
    assert(GetLastError() == ERROR_INVALID_USER_BUFFER);
    assert(memcmp(&out, &untouched, sizeof(out)) == 0);
}

int main(void)
{
    test_late_and_absent();
    test_ranking_and_capacity();
    test_details_and_errors();
    test_hardware_tokens_and_snapshot_identity();
    test_virtual_io4_keeps_provider_order();
    test_invalid_arguments();
    puts("PASS IO4 paths: HID ranks 1/32/33/80/257, PID priority, fallbacks, errors, bounds and HDEVINFO");
    return 0;
}
