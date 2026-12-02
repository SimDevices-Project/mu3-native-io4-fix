#ifndef IO4_PATHS_H
#define IO4_PATHS_H

#include <windows.h>
#include <setupapi.h>

typedef BOOL (WINAPI *io4_enum_fn)(HDEVINFO, PSP_DEVINFO_DATA, const GUID *,
                                   DWORD, PSP_DEVICE_INTERFACE_DATA);
typedef BOOL (WINAPI *io4_detail_fn)(HDEVINFO, PSP_DEVICE_INTERFACE_DATA,
                                     PSP_DEVICE_INTERFACE_DETAIL_DATA_W, DWORD,
                                     PDWORD, PSP_DEVINFO_DATA);

/* The caller owns the set and supplies the original SetupAPI functions.
 * Success returns an interface from that same set, suitable for the caller's
 * subsequent detail query. Failure leaves out unchanged and sets LastError. */
BOOL io4_enum_path(HDEVINFO set, const GUID *guid, DWORD index,
                   PSP_DEVICE_INTERFACE_DATA out, io4_enum_fn enumerate,
                   io4_detail_fn detail);

#endif
