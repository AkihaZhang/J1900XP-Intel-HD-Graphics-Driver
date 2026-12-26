/* Shared XP Win32 diagnostics. A single translation unit per tool. */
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

static int run(void);
void __cdecl start(void)
{
    static char name[]=REPORT_BASE "-000.txt";
    const char *file=REPORT_BASE ".txt";
    for (UINT i=0; i<1000; ++i) {
        if (i) {
            name[sizeof(REPORT_BASE)+0]=(char)('0'+i/100);
            name[sizeof(REPORT_BASE)+1]=(char)('0'+i/10%10);
            name[sizeof(REPORT_BASE)+2]=(char)('0'+i%10);
            file=name;
        }
        report=CreateFileA(file, GENERIC_WRITE, FILE_SHARE_READ, NULL,
                           CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        if (report!=INVALID_HANDLE_VALUE || GetLastError()!=ERROR_FILE_EXISTS) break;
    }
    if (report == INVALID_HANDLE_VALUE) {
        line("Cannot write " REPORT_BASE ".txt error=%lu", GetLastError());
        ExitProcess(SETUP_ERROR);
    }
    line("report=%s",file);
    line(REPORT_TITLE);
    line("GPU execution=UNVERIFIED. A wrapper can expose hardware interfaces and spoof IDs.");
    int status = run();
    line("result=%u (0=candidate pass, 1=target failure, 2=other or suspect, 3=setup error)", status);
    if (!FlushFileBuffers(report)) log_error = TRUE;
    if (!CloseHandle(report)) log_error = TRUE;
    ExitProcess(log_error ? SETUP_ERROR : (UINT)status);
}
