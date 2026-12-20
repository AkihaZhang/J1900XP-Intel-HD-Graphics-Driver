/*
 * j19probe: x86 Windows XP host inventory, no CRT or kernel component.
 * Build instructions in README.md. Run in a writable directory.
 * Read-only hardware queries. Output is created exclusively, never replaced.
 */
#include <stddef.h>

/* Keep only standard numeric PCI fields. Never export an instance path,
 * subkey name, DeviceID, or arbitrary strings from the PnP enumerator. */
static wchar_t upper(wchar_t c) {
    return c >= L'a' && c <= L'z' ? c - 32 : c;
}
static int prefix(const wchar_t *s, const wchar_t *p) {
    while (*p) if (upper(*s++) != *p++) return 0;
    return 1;
}
static const wchar_t *hex_field(const wchar_t *s, const wchar_t *key, unsigned len) {
    unsigned i;
    while (*s) {
        if (prefix(s, key)) {
            const wchar_t *v = s;
            while (*key++) ++v;
            for (i = 0; i < len; ++i) {
                wchar_t c = upper(v[i]);
                if (!(c >= '0' && c <= '9') && !(c >= 'A' && c <= 'F')) return NULL;
            }
            return v[len] == 0 || v[len] == L'&' ? v : NULL;
        }
        ++s;
    }
    return NULL;
}
static int display_class(const wchar_t *ids) {
    const wchar_t *s;
    for (s = ids; *s; ++s) {
        do {
            if (prefix(s, L"PCI\\CC_03") || prefix(s, L"&CC_03")) return 1;
        } while (*++s);
    }
    return 0;
}

/* Return first detailed timing from a valid EDID base block, if present.
 * A timing is not necessarily the panel's native or currently selected mode. */
struct timing { unsigned width, height, hz100, interlaced; };
static int first_timing(const unsigned char *b, unsigned size, struct timing *t) {
    unsigned i, sum = 0;
    if (size < 128 || b[0] || b[7]) return -1;
    for (i = 1; i < 7; ++i) if (b[i] != 255) return -1;
    for (i = 0; i < 128; ++i) sum += b[i];
    if (sum & 255) return -1;
    for (i = 54; i <= 108; i += 18) {
        const unsigned char *d = b + i;
        unsigned clock = d[0] + (d[1] << 8); /* units of 10 kHz */
        unsigned ht, vt;
        if (!clock) continue;
        t->width = d[2] + ((d[4] & 0xf0) << 4);
        t->height = d[5] + ((d[7] & 0xf0) << 4);
        t->interlaced = (d[17] & 0x80) != 0;
        ht = t->width + d[3] + ((d[4] & 15) << 8);
        vt = t->height + d[6] + ((d[7] & 15) << 8);
        if (!t->width || !t->height || ht == t->width || vt == t->height) continue;
        /* Avoid 64-bit CRT division. For interlaced modes, omit refresh
         * because the descriptor encodes field geometry and half-lines. */
        if (t->interlaced) t->height *= 2;
        t->hz100 = 0;
        if (!t->interlaced) {
            unsigned total = ht * vt, freq = clock * 10000u;
            unsigned hz = freq / total, rem = freq % total;
            if (hz > 1000) continue;
            /* Extract two decimal places without overflowing 32 bits. */
            t->hz100 = (hz * 10 + rem * 10 / total) * 10
                     + ((rem * 10 % total) * 10 + total / 2) / total;
        }
        return 1;
    }
    return 0;
}

#ifndef J19_PARSER_TEST
#define _WIN32_WINNT 0x0501
#define WINVER 0x0501
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <setupapi.h>
#include <wbemidl.h>
#include <stdarg.h>

static HANDLE file;
static int failure;
static WCHAR outpath[MAX_PATH], *basename_ptr;
static WCHAR prop[1024];
static const GUID display_guid = {0x4d36e968,0xe325,0x11ce,{0xbf,0xc1,8,0,0x2b,0xe1,3,0x18}};
static const GUID monitor_guid = {0x4d36e96e,0xe325,0x11ce,{0xbf,0xc1,8,0,0x2b,0xe1,3,0x18}};

static int new_file(void) {
    DWORD n = GetModuleFileNameW(NULL, outpath, MAX_PATH);
    unsigned i;
    if (!n || n >= MAX_PATH) return 0;
    while (n && outpath[n-1] != L'\\') --n;
    if (!n || n + 18 > MAX_PATH) return 0;
    basename_ptr = outpath + n;
    for (i = 0; i < 1000; ++i) {
        DWORD error;
        if (!i) lstrcpyW(basename_ptr, L"j19probe.txt");
        else wsprintfW(basename_ptr, L"j19probe-%03u.txt", i);
        file = CreateFileW(outpath, GENERIC_WRITE, 0, NULL, CREATE_NEW,
                           FILE_ATTRIBUTE_NORMAL, NULL);
        if (file != INVALID_HANDLE_VALUE) return 1;
        error = GetLastError();
        if (error != ERROR_FILE_EXISTS && error != ERROR_ALREADY_EXISTS) break;
    }
    return 0;
}

static void out(const WCHAR *s) {
    static char utf8[2048];
    DWORD written;
    int n;
    if (failure || !*s) return;
    n = WideCharToMultiByte(CP_UTF8, 0, s, -1, utf8, sizeof(utf8), NULL, NULL);
    if (!n || !WriteFile(file, utf8, (DWORD)(n-1), &written, NULL) ||
        written != (DWORD)(n-1)) failure = 1;
}
/* Only internal, fixed-width numbers and bounded literal labels here. */
static void numbers(const WCHAR *fmt, ...) {
    WCHAR buf[256];
    va_list ap;
    va_start(ap, fmt);
    wvsprintfW(buf, fmt, ap);
    va_end(ap);
    out(buf);
}
static void field(const WCHAR *name, const WCHAR *value) {
    unsigned i;
    out(name);
    out(L" = ");
    if (!value || !*value) value = L"unavailable";
    for (i = 0; value[i]; ++i) {
        if (i >= 180 || value[i] < 32 || value[i] == L'\\' || value[i] == L'@'
            || (value[i] == L':' && value[i+1] == L'/')) {
            value = L"[omitted]";
            break;
        }
    }
    out(value);
    out(L"\r\n");
}
static int read_string(HKEY key, const WCHAR *name) {
    DWORD type, size = sizeof(prop) - sizeof(WCHAR);
    prop[0] = 0;
    if (!key || RegQueryValueExW(key, name, NULL, &type, (BYTE *)prop, &size)
             != ERROR_SUCCESS || (type != REG_SZ && type != REG_MULTI_SZ)) return 0;
    prop[size/sizeof(WCHAR)] = 0;
    return !!prop[0];
}
static void reg_field(HKEY key, const WCHAR *label, const WCHAR *name) {
    field(label, read_string(key, name) ? prop : NULL);
}

static void platform(void) {
    static OSVERSIONINFOEXW v;
    SYSTEM_INFO info;
    typedef void (WINAPI *get_native_info)(LPSYSTEM_INFO);
    get_native_info native = (get_native_info)GetProcAddress(
        GetModuleHandleW(L"kernel32.dll"), "GetNativeSystemInfo");
    out(L"[OS]\r\n");
    v.dwOSVersionInfoSize = sizeof(v);
    if (GetVersionExW((OSVERSIONINFOW *)&v)) {
        numbers(L"Windows = %u.%u build %u SP%u.%u, product type %u\r\n",
                v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber,
                v.wServicePackMajor, v.wServicePackMinor, v.wProductType);
    }
    if (native) native(&info); else GetSystemInfo(&info);
    field(L"OS architecture", info.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_INTEL
          ? L"x86" : info.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_AMD64
          ? L"x64" : info.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_IA64
          ? L"IA64" : L"other");
}

/* Many XP installations lack HARDWARE\DESCRIPTION\System\BIOS. Query
 * individual local WMI properties instead of reading whole SMBIOS tables. */
static int wmi_pair(IWbemServices *svc, const WCHAR *sql, const WCHAR *a,
                    const WCHAR *b, const WCHAR *la, const WCHAR *lb) {
    BSTR lang = SysAllocString(L"WQL"), query = SysAllocString(sql);
    IEnumWbemClassObject *rows = NULL;
    IWbemClassObject *obj = NULL;
    ULONG count = 0;
    unsigned i;
    int got = 0;
    if (lang && query && SUCCEEDED(IWbemServices_ExecQuery(svc, lang, query,
        WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, NULL, &rows))) {
        if (SUCCEEDED(IEnumWbemClassObject_Next(rows, 3500, 1, &obj, &count)) && count) {
            for (i = 0; i < 2; ++i) {
                VARIANT v;
                VariantInit(&v);
                if (SUCCEEDED(IWbemClassObject_Get(obj, i ? b : a, 0, &v, NULL, NULL))
                    && V_VT(&v) == VT_BSTR && V_BSTR(&v) && *V_BSTR(&v)) {
                    field(i ? lb : la, V_BSTR(&v));
                    got |= 1 << i;
                }
                VariantClear(&v);
            }
            IWbemClassObject_Release(obj);
        }
        IEnumWbemClassObject_Release(rows);
    }
    SysFreeString(query);
    SysFreeString(lang);
    return got;
}
static void board(void) {
    HKEY key = NULL;
    int mainboard = 0, bios = 0;
    out(L"\r\n[Board and firmware]\r\n");
    if (SUCCEEDED(CoInitializeEx(NULL, COINIT_MULTITHREADED))) {
        IWbemLocator *locator = NULL;
        IWbemServices *svc = NULL;
        BSTR ns = SysAllocString(L"ROOT\\CIMV2");
        CoInitializeSecurity(NULL, -1, NULL, NULL, RPC_C_AUTHN_LEVEL_DEFAULT,
                             RPC_C_IMP_LEVEL_IMPERSONATE, NULL, EOAC_NONE, NULL);
        if (ns && SUCCEEDED(CoCreateInstance(&CLSID_WbemLocator, NULL,
                            CLSCTX_INPROC_SERVER, &IID_IWbemLocator, (void **)&locator))) {
            if (SUCCEEDED(IWbemLocator_ConnectServer(locator, ns, NULL, NULL, NULL,
                               WBEM_FLAG_CONNECT_USE_MAX_WAIT, NULL, NULL, &svc))) {
                CoSetProxyBlanket((IUnknown *)svc, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE,
                   NULL, RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, NULL, EOAC_NONE);
                mainboard = wmi_pair(svc, L"SELECT Manufacturer, Product FROM Win32_BaseBoard",
                                   L"Manufacturer", L"Product", L"Board vendor", L"Board model");
                bios = wmi_pair(svc, L"SELECT Manufacturer, SMBIOSBIOSVersion FROM Win32_BIOS",
                              L"Manufacturer", L"SMBIOSBIOSVersion", L"BIOS vendor", L"BIOS version");
                IWbemServices_Release(svc);
            }
            IWbemLocator_Release(locator);
        }
        SysFreeString(ns);
        CoUninitialize();
    }
    RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\BIOS",
                  0, KEY_QUERY_VALUE, &key);
    if (!(mainboard & 1)) reg_field(key, L"Board vendor", L"BaseBoardManufacturer");
    if (!(mainboard & 2)) reg_field(key, L"Board model", L"BaseBoardProduct");
    if (!(bios & 1)) reg_field(key, L"BIOS vendor", L"BIOSVendor");
    if (!(bios & 2) && read_string(key, L"BIOSVersion")) {
        field(L"BIOS version", prop);
        bios |= 2;
    }
    if (key) RegCloseKey(key);
    if (!(bios & 2)) {
        key = NULL;
        RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System", 0,
                      KEY_QUERY_VALUE, &key);
        reg_field(key, L"BIOS version", L"SystemBiosVersion");
        if (key) RegCloseKey(key);
    }
}

static void ids(HDEVINFO devs, SP_DEVINFO_DATA *d, DWORD kind, WCHAR *buf, DWORD size) {
    DWORD type = 0, n = 0;
    if (!SetupDiGetDeviceRegistryPropertyW(devs, d, kind, &type, (BYTE *)buf,
                 size - 2 * sizeof(WCHAR), &n) || type != REG_MULTI_SZ) n = 0;
    buf[n/sizeof(WCHAR)] = buf[n/sizeof(WCHAR)+1] = 0;
}
static void pci_id(const WCHAR *list) {
    const WCHAR *s, *ven = NULL, *dev = NULL, *sub = NULL, *rev = NULL;
    for (s = list; *s; s += lstrlenW(s) + 1) {
        if (!prefix(s, L"PCI\\VEN_")) continue;
        if (!ven) ven = hex_field(s, L"VEN_", 4);
        if (!dev) dev = hex_field(s, L"&DEV_", 4);
        if (!sub) sub = hex_field(s, L"&SUBSYS_", 8);
        if (!rev) rev = hex_field(s, L"&REV_", 2);
    }
    out(L"Hardware ID = ");
    if (ven && dev) {
        WCHAR v[5], d[5], u[9], r[3];
        out(L"PCI\\VEN_"); out(lstrcpynW(v, ven, 5));
        out(L"&DEV_"); out(lstrcpynW(d, dev, 5));
        if (sub) { out(L"&SUBSYS_"); out(lstrcpynW(u, sub, 9)); }
        if (rev) { out(L"&REV_"); out(lstrcpynW(r, rev, 3)); }
    } else out(L"unavailable");
    out(L"\r\n");
}
static int is_display(const GUID *id) {
    const BYTE *a = (const BYTE *)id, *b = (const BYTE *)&display_guid;
    unsigned i;
    for (i = 0; i < sizeof(*id); ++i) if (a[i] != b[i]) return 0;
    return 1;
}
static void pci(void) {
    static WCHAR hw[8192], compat[8192];
    SP_DEVINFO_DATA d;
    DWORD index, found = 0;
    HDEVINFO devs;
    out(L"\r\n[Present PCI display controllers]\r\n");
    devs = SetupDiGetClassDevsW(NULL, L"PCI", NULL, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    if (devs == INVALID_HANDLE_VALUE) { numbers(L"SetupAPI error %u\r\n",GetLastError()); return; }
    d.cbSize = sizeof(d);
    for (index = 0; SetupDiEnumDeviceInfo(devs, index, &d); ++index) {
        HKEY driver;
        ids(devs, &d, SPDRP_HARDWAREID, hw, sizeof(hw));
        ids(devs, &d, SPDRP_COMPATIBLEIDS, compat, sizeof(compat));
        if (!is_display(&d.ClassGuid) && !display_class(compat) &&
            !display_class(hw) && !prefix(hw, L"PCI\\VEN_8086&DEV_0F31&")) continue;
        numbers(L"Controller %u\r\n", ++found);
        pci_id(hw);
        driver = SetupDiOpenDevRegKey(devs, &d, DICS_FLAG_GLOBAL, 0, DIREG_DRV, KEY_READ);
        if (driver != INVALID_HANDLE_VALUE) {
            reg_field(driver, L"Driver name", L"DriverDesc");
            reg_field(driver, L"Driver provider", L"ProviderName");
            reg_field(driver, L"Driver version", L"DriverVersion");
            reg_field(driver, L"Driver date", L"DriverDate");
            RegCloseKey(driver);
        } else out(L"Driver key unavailable (possibly unbound)\r\n");
    }
    if (!found) out(L"No PCI display controller identified\r\n");
    SetupDiDestroyDeviceInfoList(devs);
}
static void mode_line(const DEVMODEW *m) {
    numbers(L"%ux%u %u bpp ", m->dmPelsWidth, m->dmPelsHeight, m->dmBitsPerPel);
    if (m->dmDisplayFrequency > 1) numbers(L"%u Hz", m->dmDisplayFrequency);
    else out(L"default refresh");
    if (m->dmDisplayFlags & DM_INTERLACED) out(L" interlaced");
    out(L"\r\n");
}
static void adapter_modes(const WCHAR *name) {
    static DEVMODEW m;
    DWORD n;
    m.dmSize = sizeof(m);
    m.dmDriverExtra = 0;
    out(L"Current = ");
    if (EnumDisplaySettingsW(name, ENUM_CURRENT_SETTINGS, &m)) mode_line(&m);
    else out(L"unavailable\r\n");
    out(L"Available modes\r\n");
    for (n = 0; n < 4096; ++n) {
        m.dmSize = sizeof(m);
        m.dmDriverExtra = 0;
        if (!EnumDisplaySettingsW(name, n, &m)) break;
        mode_line(&m);
    }
    if (!n) out(L"unavailable\r\n");
    if (n == 4096) out(L"[list truncated]\r\n");
}
static void modes(void) {
    static DISPLAY_DEVICEW a;
    DWORD index, count = 0;
    out(L"\r\n[Modes exposed by Windows, not a VBE or GPU capability list]\r\n");
    a.cb = sizeof(a);
    for (index = 0; EnumDisplayDevicesW(NULL, index, &a, 0); ++index) {
        if (a.StateFlags & DISPLAY_DEVICE_MIRRORING_DRIVER) continue;
        numbers(L"Adapter %u", ++count);
        if (a.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) out(L" primary");
        if (!(a.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP)) out(L" detached");
        out(L"\r\n");
        field(L"Description", a.DeviceString);
        adapter_modes(a.DeviceName);
    }
    if (!count) {
        out(L"Default display\r\n");
        adapter_modes(NULL);
    }
}
static void monitors(void) {
    static BYTE data[32768];
    SP_DEVINFO_DATA d;
    DWORD i;
    HDEVINFO set = SetupDiGetClassDevsW(&monitor_guid, NULL, NULL, DIGCF_PRESENT);
    out(L"\r\n[Cached EDID, first detailed timing only]\r\n");
    if (set == INVALID_HANDLE_VALUE) { out(L"unavailable\r\n"); return; }
    d.cbSize = sizeof(d);
    for (i = 0; SetupDiEnumDeviceInfo(set, i, &d); ++i) {
        HKEY k = SetupDiOpenDevRegKey(set, &d, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_QUERY_VALUE);
        DWORD type, len = sizeof(data);
        struct timing t;
        int got = -1;
        if (k != INVALID_HANDLE_VALUE) {
            if (RegQueryValueExW(k,L"EDID",NULL,&type,data,&len) == ERROR_SUCCESS &&
                type == REG_BINARY) got = first_timing(data, len, &t);
            RegCloseKey(k);
        }
        numbers(L"Monitor %u = ", i+1);
        if (got == 1) {
            numbers(L"%ux%u", t.width, t.height);
            if (t.interlaced) out(L" interlaced");
            if (t.hz100) numbers(L" %u.%02u Hz",t.hz100/100,t.hz100%100);
        } else out(got ? L"missing or invalid EDID" : L"no detailed timing");
        out(L"\r\n");
    }
    if (!i) out(L"No PnP monitor enumerated\r\n");
    SetupDiDestroyDeviceInfoList(set);
}

void __cdecl start(void) {
    WCHAR result[128];
    if (!new_file()) {
        MessageBoxW(NULL,L"Cannot create a new report. Run from a writable folder with a short path.",
                    L"j19probe", MB_ICONERROR);
        ExitProcess(1);
    }
    out(L"\xfeff" L"J19Probe 1.0 (x86)\r\n");
    platform();
    pci();
    modes();
    monitors();
    board();
    out(L"\r\n[End of report]\r\n");
    if (!CloseHandle(file)) failure = 1;
    if (failure) lstrcpyW(result, L"Write failed. The new report is incomplete.");
    else wsprintfW(result,L"Saved %s beside j19probe.exe.",basename_ptr);
    MessageBoxW(NULL,result,L"j19probe",failure ? MB_ICONERROR : MB_ICONINFORMATION);
    ExitProcess(failure ? 2 : 0);
}
#endif
