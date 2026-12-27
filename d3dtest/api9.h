/* Shared XP x86 adapter selection and HAL/HWVP-only test harness. */
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0501
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d9.h>
#include <stdarg.h>

#include "diagnostic.h"

#define STEP(op, call) do { if (!checked(op, (call))) goto done; } while (0)

static BOOL render(IDirect3DDevice9 *);

static int test_adapter(IDirect3D9 *api, UINT index, HWND wnd)
{
    D3DADAPTER_IDENTIFIER9 id;
    D3DCAPS9 caps;
    D3DDEVICE_CREATION_PARAMETERS cp;
    D3DPRESENT_PARAMETERS pp = {0};
    IDirect3DDevice9 *d = NULL;
    BOOL target = FALSE, suspect = suspect_runtime, passed = FALSE;
    BOOL swvp, hwvp, hw_tnl, hw_raster;
    const DWORD vp_mask = D3DCREATE_HARDWARE_VERTEXPROCESSING |
        D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_MIXED_VERTEXPROCESSING;
    const char *name, *driver, *hint;

    line("[adapter %u]", index);
    STEP("GetAdapterIdentifier", IDirect3D9_GetAdapterIdentifier(api, index, 0, &id));
    target = (id.VendorId == 0x8086 && id.DeviceId == 0x0f31);
    name = basename_only(id.Description, sizeof(id.Description));
    driver = basename_only(id.Driver, sizeof(id.Driver));
    line("  pci=%04lX:%04lX revision=%02lX target_id=%u", id.VendorId, id.DeviceId,
         id.Revision, target);
    line("  description=%s", name);
    line("  driver=%s", driver);
    line("  driver_version=%u.%u.%u.%u", HIWORD(id.DriverVersion.HighPart),
         LOWORD(id.DriverVersion.HighPart), HIWORD(id.DriverVersion.LowPart),
         LOWORD(id.DriverVersion.LowPart));
    hint = software_hint(driver);
    if (!hint) hint = software_hint(name);
    if (hint || !*driver || !*name) suspect = TRUE;
    line("  software_or_vm_name_hint=%s", hint ? hint : "none");

    STEP("GetDeviceCaps(HAL)", IDirect3D9_GetDeviceCaps(api, index, D3DDEVTYPE_HAL, &caps));
    hw_tnl = !!(caps.DevCaps & D3DDEVCAPS_HWTRANSFORMANDLIGHT);
    hw_raster = !!(caps.DevCaps & D3DDEVCAPS_HWRASTERIZATION);
    line("  DevCaps=0x%08lX HW_TnL=%u HW_raster=%u PUREDEVICE_cap=%u",
         caps.DevCaps, hw_tnl, hw_raster, !!(caps.DevCaps & D3DDEVCAPS_PUREDEVICE));
    line("  VS=0x%08lX PS=0x%08lX MaxTexture=%lux%lu", caps.VertexShaderVersion,
         caps.PixelShaderVersion, caps.MaxTextureWidth, caps.MaxTextureHeight);
    if (!hw_tnl || !hw_raster) suspect = TRUE;
#ifdef REQUIRE_SHADER_20
    if ((caps.VertexShaderVersion>>16)!=0xfffe || (caps.VertexShaderVersion&0xffff)<0x0200 ||
        (caps.PixelShaderVersion>>16)!=0xffff || (caps.PixelShaderVersion&0xffff)<0x0200) {
        line("  Both vs_2_0 and ps_2_0 capabilities required. Rendering skipped.");
        goto done;
    }
#endif

    pp.Windowed = TRUE;
    pp.hDeviceWindow = wnd;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.BackBufferWidth = pp.BackBufferHeight = SIDE;
    pp.BackBufferFormat = D3DFMT_UNKNOWN;
    pp.BackBufferCount = 1;
    pp.MultiSampleType = D3DMULTISAMPLE_NONE;
    STEP("CreateDevice(HAL,HWVP)", IDirect3D9_CreateDevice(
        api, index, D3DDEVTYPE_HAL, wnd, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &d));
    STEP("GetCreationParameters", IDirect3DDevice9_GetCreationParameters(d, &cp));
    swvp = IDirect3DDevice9_GetSoftwareVertexProcessing(d);
    hwvp = !swvp && (cp.BehaviorFlags & vp_mask) == D3DCREATE_HARDWARE_VERTEXPROCESSING;
    line("  actual_adapter=%u type=%u flags=0x%08lX SWVP=%u HWVP_only=%u PUREDEVICE=%u",
         cp.AdapterOrdinal, cp.DeviceType, cp.BehaviorFlags, swvp, hwvp,
         !!(cp.BehaviorFlags & D3DCREATE_PUREDEVICE));
    if (!hwvp || cp.DeviceType != D3DDEVTYPE_HAL || cp.AdapterOrdinal != index) {
        line("  Device does not match requested HAL/HWVP. Rendering skipped.");
        goto done;
    }
    passed = render(d);
done:
    if (d) IDirect3DDevice9_Release(d);
    line("  " REPORT_CASE "=%s target_id=%u suspect_or_inconsistent=%u",
         passed ? "PASS" : "FAIL", target, suspect);
    if (!target) return OTHER;
    if (!passed) return TEST_FAILED;
    return suspect ? OTHER : OK_CANDIDATE;
}

typedef IDirect3D9 *(WINAPI *create9_fn)(UINT);

static int run(void)
{
    static OSVERSIONINFOEXW os;
    SYSTEM_INFO sys;
    WCHAR path[MAX_PATH], loaded[MAX_PATH];
    HMODULE lib;
    create9_fn create9;
    HWND wnd = NULL;
    IDirect3D9 *api = NULL;
    int result = SETUP_ERROR;
    UINT n = GetSystemDirectoryW(path, MAX_PATH);
    if (!n || n > MAX_PATH - 10) {
        line("GetSystemDirectory length=%u error=%lu", n, GetLastError());
        return SETUP_ERROR;
    }
    lstrcatW(path, L"\\d3d9.dll");
    lib = LoadLibraryW(path);
    if (!lib) {
        line("LoadLibrary(system d3d9.dll) error=%lu", GetLastError());
        return SETUP_ERROR;
    }
    n = GetModuleFileNameW(lib, loaded, MAX_PATH);
    BOOL system_path = n && n < MAX_PATH && !lstrcmpiW(path, loaded);
    BOOL wine = GetProcAddress(GetModuleHandleA("ntdll.dll"), "wine_get_version") != NULL;
    BOOL remote = !!GetSystemMetrics(SM_REMOTESESSION);
    GetNativeSystemInfo(&sys);
    os.dwOSVersionInfoSize = sizeof(os);
    BOOL version_ok = GetVersionExW((OSVERSIONINFOW *)&os);
    if (!version_ok) line("GetVersionEx error=%lu", GetLastError());
    /* Version reporting can be shimmed. Check the native OS architecture
       separately so a 32-bit process on WOW64 cannot qualify by version alone. */
    BOOL xp = version_ok && os.dwPlatformId == VER_PLATFORM_WIN32_NT &&
        os.wProductType == VER_NT_WORKSTATION && os.dwMajorVersion == 5 &&
        os.dwMinorVersion == 1 && os.dwBuildNumber == 2600 &&
        (os.wServicePackMajor == 2 || os.wServicePackMajor == 3) &&
        sys.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_INTEL;
    line("reported_os=%lu.%lu build=%lu SP=%u native_arch=%u XP_SP2_OR_SP3_X86=%u",
         os.dwMajorVersion, os.dwMinorVersion, os.dwBuildNumber, os.wServicePackMajor,
         sys.wProcessorArchitecture, xp);
    suspect_runtime = !system_path || wine || remote || !xp;
    line("system_d3d9_path=%u wine_hint=%u remote_session=%u", system_path, wine, remote);
    create9 = (create9_fn)(void *)GetProcAddress(lib, "Direct3DCreate9");
    if (!create9) {
        line("GetProcAddress(Direct3DCreate9) error=%lu", GetLastError());
        goto done;
    }
    api = create9(D3D_SDK_VERSION);
    if (!api) {
        line("Direct3DCreate9(sdk=%u) returned NULL", D3D_SDK_VERSION);
        goto done;
    }
    n = IDirect3D9_GetAdapterCount(api);
    line("adapter_count=%u", n);
    if (!n) goto done;
    wnd = CreateWindowExW(0, L"STATIC", L"J1900XP D3D9", WS_POPUP, 0, 0, SIDE, SIDE,
                          NULL, NULL, GetModuleHandleW(NULL), NULL);
    if (!wnd) {
        line("CreateWindow error=%lu", GetLastError());
        goto done;
    }
    result = OTHER;
    for (UINT i = 0; i < n; ++i) {
        int status = test_adapter(api, i, wnd);
        if (status < result) result = status;
    }
done:
    if (wnd) DestroyWindow(wnd);
    if (api) IDirect3D9_Release(api);
    FreeLibrary(lib);
    return result;
}
