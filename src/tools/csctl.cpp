// csctl: switch Center Stage (auto framing) and zoom of the Studio Display camera source
//   csctl auto on|off     csctl zoom 100..600 (0 = device default)     csctl status
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool Get(HKEY k, const wchar_t* n, DWORD* v) { DWORD t = 0, s = sizeof(*v); return RegQueryValueExW(k, n, NULL, &t, (BYTE*)v, &s) == ERROR_SUCCESS && t == REG_DWORD; }

// a global command applies to every display: drop the per-display values Settings may have stored
static void ClearPerDisplay(HKEY k, const wchar_t* prefix) {
    for (;;) {
        wchar_t nm[200]; bool del = false;
        for (DWORD i = 0; ; i++) { DWORD n = 200; if (RegEnumValueW(k, i, nm, &n, NULL, NULL, NULL, NULL) != ERROR_SUCCESS) break; if (!wcsncmp(nm, prefix, wcslen(prefix))) { RegDeleteValueW(k, nm); del = true; break; } }
        if (!del) break;
    }
}

int wmain(int argc, wchar_t** argv)
{
    HKEY k;
    LONG r = RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\XdrCam", 0, KEY_SET_VALUE | KEY_QUERY_VALUE, &k);
    if (r != ERROR_SUCCESS) { printf("cannot open HKLM\\SOFTWARE\\XdrCam (error %ld) - is the camera package installed?\n", r); return 1; }
    if (argc >= 3 && !_wcsicmp(argv[1], L"auto")) {
        DWORD v = !_wcsicmp(argv[2], L"on") || !wcscmp(argv[2], L"1");
        ClearPerDisplay(k, L"AutoFraming_"); RegSetValueExW(k, L"AutoFraming", 0, REG_DWORD, (BYTE*)&v, sizeof(v)); printf("auto framing %s\n", v ? "on" : "off");
    } else if (argc >= 3 && !_wcsicmp(argv[1], L"zoom")) {
        DWORD v = (DWORD)_wtoi(argv[2]);
        if (v != 0 && (v < 100 || v > 600)) { printf("zoom must be 0 or 100..600\n"); return 2; }
        ClearPerDisplay(k, L"Zoom_"); RegSetValueExW(k, L"Zoom", 0, REG_DWORD, (BYTE*)&v, sizeof(v)); printf("zoom %lu\n", v);
    } else {
        DWORD a = 0, z = 0;
        printf("auto framing: %s, zoom: %lu\n", Get(k, L"AutoFraming", &a) ? (a ? "on" : "off") : "(default)", Get(k, L"Zoom", &z) ? z : 0);
        printf("usage: csctl auto on|off | csctl zoom 100..600 | csctl status\n");
    }
    RegCloseKey(k);
    return 0;
}
