/* Windows XP x86 Direct3D 9 functional test. No CRT, no installation, no
 * display mode change. A passing HAL can still be implemented in software. */
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0501
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d9.h>
#include <stdarg.h>

enum { SIDE = 64, OK_CANDIDATE = 0, TEST_FAILED = 1, OTHER = 2, SETUP_ERROR = 3 };
static HANDLE report;
static BOOL log_error;
static BOOL suspect_runtime;

/* Only fixed format strings. Each untrusted text parameter is at most 512
 * bytes, and no line includes more than one such parameter. */
static void line(const char *fmt, ...)
{
    char buf[1026];
    DWORD n, written;
    va_list args;
    va_start(args, fmt);
    n = (DWORD)wvsprintfA(buf, fmt, args);
    va_end(args);
    if (n > 1023) { log_error = TRUE; return; }
    buf[n++] = '\r';
    buf[n++] = '\n';
    if (report != INVALID_HANDLE_VALUE &&
        (!WriteFile(report, buf, n, &written, NULL) || written != n))
        log_error = TRUE;
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), buf, n, &written, NULL);
}

static BOOL checked(const char *op, HRESULT hr)
{
    line("  %s hr=0x%08lX", op, (DWORD)hr);
    return SUCCEEDED(hr);
}

/* Avoid exposing paths or letting driver-supplied strings insert log lines. */
static char *basename_only(char *s, UINT size)
{
    char *base = s;
    s[size - 1] = 0;
    for (; *s; ++s) {
        if (*s == '/' || *s == '\\' || *s == ':') base = s + 1;
        if ((unsigned char)*s < 32) *s = '?';
    }
    return base;
}

static const char *software_hint(const char *s)
{
    static const char *const markers[] = {
        "winvbe", "vbemp", "software", "swiftshader", "llvmpipe", "softpipe",
        "swrast", "wine", "dxvk", "dgvoodoo", "d3dref", "virtualbox", "vbox",
        "vmware", "virtio", "qemu", "parallels", "basic render", NULL
    };
    for (; *s; ++s) {
        for (UINT i = 0; markers[i]; ++i) {
            const char *t = markers[i], *p = s;
            while (*t && *p) {
                char ch = *p++;
                if (ch >= 'A' && ch <= 'Z') ch += 'a' - 'A';
                if (ch != *t) break;
                ++t;
            }
            if (!*t) return markers[i];
        }
    }
    return NULL;
}

/* XY are untransformed coordinates. Identity world, view and projection
 * matrices are the Direct3D defaults. The 64x64 viewport maps these to
 * (8,56), (32,8), (56,56). Keep every sample well away from the edges. */
#define GREEN   0xff00ff00UL
#define MAGENTA 0xffff00ffUL
struct vertex { float x, y, z; DWORD diffuse; };
static const struct vertex triangle[] = {
    { -0.75f, -0.75f, 0.5f, GREEN },
    {  0.00f,  0.75f, 0.5f, GREEN },
    {  0.75f, -0.75f, 0.5f, GREEN }
};

static BOOL check_pixels(const D3DLOCKED_RECT *r)
{
    static const struct { UINT x, y; DWORD color; } samples[] = {
        {32,32,GREEN}, {32,16,GREEN}, {20,48,GREEN}, {44,48,GREEN},
        { 6, 6,MAGENTA}, {12,24,MAGENTA}, {52,24,MAGENTA}, {32,60,MAGENTA}
    };
    BOOL ok = TRUE;
    line("  readback_pitch=%d", r->Pitch);
    if (!r->pBits || r->Pitch < SIDE * 4 || r->Pitch > 0x7fffffff / SIDE) {
        line("  invalid readback buffer");
        return FALSE;
    }
    for (UINT i = 0; i < sizeof(samples) / sizeof(samples[0]); ++i) {
        UINT x = samples[i].x, y = samples[i].y;
        const BYTE *p = (const BYTE *)r->pBits + y * r->Pitch + x * 4;
        DWORD rgb = (DWORD)p[0] | ((DWORD)p[1] << 8) | ((DWORD)p[2] << 16);
        DWORD expected = samples[i].color & 0x00ffffffUL;
        line("  %s (%u,%u) RGB=%06lX expected=%06lX %s",
             samples[i].color == GREEN ? "inside" : "outside", x, y,
             rgb, expected, rgb == expected ? "OK" : "MISMATCH");
        if (rgb != expected) ok = FALSE;
    }
    return ok;
}

#define STEP(op, call) do { if (!checked(op, (call))) goto done; } while (0)

static BOOL render(IDirect3DDevice9 *d)
{
    IDirect3DSurface9 *rt = NULL, *cpu = NULL;
    D3DVIEWPORT9 vp = {0, 0, SIDE, SIDE, 0.0f, 1.0f};
    D3DLOCKED_RECT rect;
    BOOL ok = FALSE, drawn, pixels;

    line("  target=64x64 A8R8G8B8 samples=NONE FVF=XYZ|DIFFUSE");
    STEP("CreateRenderTarget", IDirect3DDevice9_CreateRenderTarget(
        d, SIDE, SIDE, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &rt, NULL));
    STEP("CreateOffscreenPlainSurface", IDirect3DDevice9_CreateOffscreenPlainSurface(
        d, SIDE, SIDE, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &cpu, NULL));
    STEP("SetRenderTarget", IDirect3DDevice9_SetRenderTarget(d, 0, rt));
    STEP("SetViewport", IDirect3DDevice9_SetViewport(d, &vp));
    STEP("SetFVF", IDirect3DDevice9_SetFVF(d, D3DFVF_XYZ | D3DFVF_DIFFUSE));
    STEP("Lighting off", IDirect3DDevice9_SetRenderState(d, D3DRS_LIGHTING, FALSE));
    STEP("Cull off", IDirect3DDevice9_SetRenderState(d, D3DRS_CULLMODE, D3DCULL_NONE));
    STEP("Z off", IDirect3DDevice9_SetRenderState(d, D3DRS_ZENABLE, D3DZB_FALSE));
    STEP("Diffuse", IDirect3DDevice9_SetTextureStageState(d, 0, D3DTSS_COLORARG1, D3DTA_DIFFUSE));
    STEP("SelectArg1", IDirect3DDevice9_SetTextureStageState(d, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1));
    STEP("Clear", IDirect3DDevice9_Clear(d, 0, NULL, D3DCLEAR_TARGET, MAGENTA, 1.0f, 0));
    STEP("BeginScene", IDirect3DDevice9_BeginScene(d));
    drawn = checked("DrawPrimitiveUP", IDirect3DDevice9_DrawPrimitiveUP(
        d, D3DPT_TRIANGLELIST, 1, triangle, sizeof(triangle[0])));
    STEP("EndScene", IDirect3DDevice9_EndScene(d));
    if (!drawn) goto done;
    STEP("GetRenderTargetData", IDirect3DDevice9_GetRenderTargetData(d, rt, cpu));
    STEP("LockRect", IDirect3DSurface9_LockRect(cpu, &rect, NULL, D3DLOCK_READONLY));
    pixels = check_pixels(&rect);
    STEP("UnlockRect", IDirect3DSurface9_UnlockRect(cpu));
    ok = pixels;
done:
    if (cpu) IDirect3DSurface9_Release(cpu);
    if (rt) IDirect3DSurface9_Release(rt);
    return ok;
}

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
    line("  hal_hwvp_triangle=%s target_id=%u suspect_or_inconsistent=%u",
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
    wnd = CreateWindowExW(0, L"STATIC", L"J19D3D", WS_POPUP, 0, 0, SIDE, SIDE,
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

void __cdecl start(void)
{
    char name[]="j19d3d-000.txt";
    const char *file="j19d3d.txt";
    for (UINT i=0; i<1000; ++i) {
        if (i) {
            name[7]=(char)('0'+i/100);
            name[8]=(char)('0'+i/10%10);
            name[9]=(char)('0'+i%10);
            file=name;
        }
        report=CreateFileA(file, GENERIC_WRITE, FILE_SHARE_READ, NULL,
                           CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        if (report!=INVALID_HANDLE_VALUE || GetLastError()!=ERROR_FILE_EXISTS) break;
    }
    if (report == INVALID_HANDLE_VALUE) {
        line("Cannot write j19d3d.txt error=%lu", GetLastError());
        ExitProcess(SETUP_ERROR);
    }
    line("report=%s",file);
    line("J19D3D v1 / XP SP2 or SP3 x86 / target 8086:0F31 / HAL hardware VP only");
    line("GPU execution=UNVERIFIED. A software wrapper can expose HAL and spoof IDs.");
    int status = run();
    line("result=%u (0=candidate pass, 1=target failure, 2=other or suspect, 3=setup error)", status);
    if (!FlushFileBuffers(report)) log_error = TRUE;
    if (!CloseHandle(report)) log_error = TRUE;
    ExitProcess(log_error ? SETUP_ERROR : (UINT)status);
}
