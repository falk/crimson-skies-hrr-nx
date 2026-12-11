#pragma once
// Win32 names the SDK's portable sources still use, on Horizon (with the harness's compat/windows.h)
#include <strings.h>
#ifdef __cplusplus
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#define _stricmp strcasecmp
#define _strnicmp strncasecmp

enum : unsigned { MB_ICONERROR = 0x10, MB_ICONWARNING = 0x30, MB_TOPMOST = 0x40000, MB_YESNO = 0x4, IDYES = 6, IDNO = 7 };

// no window to ask in: log the text, answer no
inline int MessageBoxW(void*, const wchar_t* text, const wchar_t*, unsigned) {
    std::fprintf(stderr, "MessageBox: %ls\n", text);
    return IDNO;
}
#endif
