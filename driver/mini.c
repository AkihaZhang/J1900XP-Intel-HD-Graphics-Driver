/* J1900XP - Windows XP SP2/SP3 x86 PnP video miniport for Intel Valleyview.
 * Single primary adapter. Firmware sets the timing. No user mappings,
 * raw register IOCTLs, ring submission or writes to the PCI configuration.
 */
#include <ntdef.h>
#include <ddk/miniport.h>
#include <ddk/dderror.h>
#include <ddk/video.h>
#include <devioctl.h>
#include <ntddvdeo.h>

_Static_assert(sizeof(VIDEO_HW_INITIALIZATION_DATA)==84, "XP x86 video init ABI");
_Static_assert(sizeof(INT10_BIOS_ARGUMENTS)==32, "XP x86 BIOS ABI");
_Static_assert(sizeof(VIDEO_MODE_INFORMATION)==80, "XP video mode ABI");
#define MAX_MODES 64
#define MAX_IDS 256
#define MAX_MAPPINGS 4
#define INVALID_MODE ((ULONG)-1)
#define VLV_PCI_ID 0x0f318086u
#define VLV_DISPLAY 0x180000u
#define MMIO_BYTES 0x200000u
#define MONITOR_ID 1
typedef struct {
    ULONG base, bytes, pitch, w, h;
    USHORT id, bpp;
} Mode;
typedef struct {
    PUCHAR mmio;
    ULONG mmio_bytes, aperture, capacity;
    ULONG count, active;
    /* GDI may keep dormant PDEVs alive during DrvAssertMode switches. */
    PVOID mapping[MAX_MAPPINGS];
    ULONG mapped_mode[MAX_MAPPINGS];
    Mode mode[MAX_MODES];
    /* The serialized mode queries own this BIOS scratch. Do not put the 1 KiB query
     * and mode list on the calling thread's kernel stack. */
    UCHAR vbe[512];
    USHORT ids[MAX_IDS];
} Adapter;
typedef struct {
    VIDEO_PORT_INT10_INTERFACE bios;
    USHORT seg, off;
    BOOLEAN allocated;
} Session;
typedef VOID (NTAPI *Ref)(PVOID);

static USHORT le16(const UCHAR *p) { return (USHORT)(p[0] | (p[1] << 8)); }
static ULONG le32(const UCHAR *p) { return le16(p) | ((ULONG)le16(p+2) << 16); }
static VOID close_session(Session *s) {
    if (s->allocated) s->bios.Int10FreeBuffer(s->bios.Context, s->seg, s->off);
    ((Ref)s->bios.InterfaceDereference)(s->bios.Context);
}
static BOOLEAN open_session(Adapter *a, Session *s, BOOLEAN buffer) {
    ULONG n = 512;
    VideoPortZeroMemory(s, sizeof *s);
    s->bios.Size = sizeof s->bios;
    s->bios.Version = VIDEO_PORT_INT10_INTERFACE_VERSION_1;
    if (VideoPortQueryServices(a, VideoPortServicesInt10, (PINTERFACE)&s->bios) ||
        !s->bios.InterfaceReference || !s->bios.InterfaceDereference ||
        !s->bios.Int10CallBios || !s->bios.Int10ReadMemory || !s->bios.Int10WriteMemory ||
        !s->bios.Int10AllocateBuffer || !s->bios.Int10FreeBuffer) return FALSE;
    ((Ref)s->bios.InterfaceReference)(s->bios.Context);
    if (!buffer) return TRUE;
    s->allocated = !s->bios.Int10AllocateBuffer(s->bios.Context, &s->seg, &s->off, &n);
    if (!s->allocated || n < 512 || s->off > 0xfe00) {
        close_session(s);
        return FALSE;
    }
    return TRUE;
}
static BOOLEAN query_block(Session *s, USHORT ax, USHORT cx, UCHAR *b, ULONG n) {
    INT10_BIOS_ARGUMENTS r;
    VideoPortZeroMemory(&r, sizeof r);
    r.Eax = ax; r.Ecx = cx; r.SegEs = s->seg; r.Edi = s->off;
    VideoPortZeroMemory(b, n);
    if (ax == 0x4f00) { b[0]='V'; b[1]='B'; b[2]='E'; b[3]='2'; }
    return !s->bios.Int10WriteMemory(s->bios.Context, s->seg, s->off, b, n) &&
           !s->bios.Int10CallBios(s->bios.Context, &r) && (USHORT)r.Eax == 0x004f &&
           !s->bios.Int10ReadMemory(s->bios.Context, s->seg, s->off, b, n);
}

/* VBE 2.0 / 3.0 ModeInfoBlock. The BAR aperture is not a VRAM size.
 * Accept only packed linear RGB565 or XRGB8888 with explicit masks. */
static VOID add_mode(Adapter *a, USHORT id, const UCHAR *b, USHORT version, ULONG total) {
    ULONG i, bpp = b[25], w = le16(b+18), h = le16(b+20), addr = le32(b+40);
    BOOLEAN v3 = version >= 0x300 && le16(b+50) != 0;
    ULONG pitch = le16(b + (v3 ? 50 : 16)), bytes;
    const UCHAR *rgb = b + (v3 ? 54 : 31);
    Mode *m;
    if (bpp==16) {
        if (rgb[0]!=5 || rgb[1]!=11 || rgb[2]!=6 || rgb[3]!=5 || rgb[4]!=5 || rgb[5]) return;
    } else if (bpp==32) {
        if (rgb[0]!=8 || rgb[1]!=16 || rgb[2]!=8 || rgb[3]!=8 || rgb[4]!=8 || rgb[5]) return;
    } else return;
    if ((le16(b) & 0x99) != 0x99 || b[24]!=1 || b[27]!=6 ||
        w<640 || h<480 || w>2560 || h>1600 || pitch<w*(bpp/8) || pitch>16384 || (pitch&63) ||
        addr<a->aperture || (addr&4095)) return;
    bytes = pitch*h;
    if (bytes>total || bytes>a->capacity || addr-a->aperture>a->capacity-bytes) return;
    for (i=0; i<a->count; ++i)
        if (a->mode[i].w==w && a->mode[i].h==h && a->mode[i].bpp==bpp) return;
    if (a->count >= MAX_MODES) return;
    m = &a->mode[a->count++];
    m->w=w; m->h=h; m->pitch=pitch; m->bytes=bytes; m->base=addr; m->id=id; m->bpp=(USHORT)bpp;
}
static BOOLEAN enumerate(Adapter *a) {
    Session s;
    UCHAR *buf=a->vbe,pair[2];
    USHORT *ids=a->ids,ver;
    ULONG i, n, at, total;
    if (a->count) return TRUE;
    if (!open_session(a, &s, TRUE)) return FALSE;
    if (!query_block(&s, 0x4f00, 0, buf, 512) || le32(buf)!=0x41534556 ||
        (ver=le16(buf+4))<0x200 || !(total=(ULONG)le16(buf+18)*65536u)) goto done;
    /* The mode list can be inside the controller info block and is then
       destroyed by 4F01. Collect the complete, terminated list first. */
    at = (ULONG)le16(buf+16)*16u + le16(buf+14);
    if (at < 0x400) goto done;
    for (n=0; n<MAX_IDS; ++n, at+=2) {
        if (at>0xffffe || s.bios.Int10ReadMemory(s.bios.Context, (USHORT)(at>>4),
            (USHORT)(at&15), pair, 2)) goto done;
        ids[n]=le16(pair);
        if (ids[n]==0xffff) break;
    }
    if (n==MAX_IDS) goto done;
    for (i=0; i<n && a->count<MAX_MODES; ++i) {
        if (ids[i] < 0x100 || ids[i] > 0x1ff) continue;
        if (query_block(&s, 0x4f01, ids[i], buf, 256)) add_mode(a, ids[i], buf, ver, total);
    }
done:
    close_session(&s);
    return a->count!=0;
}

static ULONG reg32(PUCHAR mm, ULONG offset) {
    return VideoPortReadRegisterUlong((PULONG)(mm+VLV_DISPLAY+offset));
}
/* A firmware success code is insufficient. Cross-check the programmed VLV
 * primary plane against the mode and the GTT aperture before mapping it.
 * Read only, after a successful mode set, while the display is enabled. */
static BOOLEAN matching_plane(Adapter *a, const Mode *m) {
    ULONG pipe, delta, ctl, src, stride, surf, offset;
    PUCHAR mm=a->mmio;
    BOOLEAN matched = FALSE;
    if (!mm || a->mmio_bytes < MMIO_BYTES) return FALSE;
    for (pipe=0; pipe<2; ++pipe) {
        delta = pipe*0x1000;
        ctl = reg32(mm, 0x70008+delta);
        if (ctl==0xffffffffu || (ctl&0xc0000000u)!=0xc0000000u) continue;
        ctl = reg32(mm, 0x70180+delta);
        if (!(ctl & 0x80000000u) || (ctl & 0x8400u) || ((ctl>>26)&15)!=(m->bpp==16 ? 5u : 6u)) continue;
        src = reg32(mm, 0x6001c+delta);
        stride = reg32(mm, 0x70188+delta);
        surf = reg32(mm, 0x7019c+delta) & 0xfffff000u;
        offset = reg32(mm, 0x70184+delta);
        if ((src>>16)+1==m->w && (src&0xffff)+1==m->h && stride==m->pitch &&
            surf==m->base-a->aperture && offset==0) { matched = TRUE; break; }
    }
    return matched;
}
static VP_STATUS set_mode(Adapter *a, ULONG index, BOOLEAN keep) {
    INT10_BIOS_ARGUMENTS r;
    Session s;
    BOOLEAN ok;
    if (index>=a->count) return ERROR_INVALID_PARAMETER;
    if (a->active!=INVALID_MODE && a->active!=index) {
        ULONG slot;
        for (slot=0; slot<MAX_MAPPINGS; ++slot)
            if (a->mapping[slot] && a->mapped_mode[slot]==a->active) return ERROR_BUSY;
    }
    if (!open_session(a, &s, FALSE)) return ERROR_DEV_NOT_EXIST;
    VideoPortZeroMemory(&r, sizeof r);
    r.Eax=0x4f02;
    r.Ebx=a->mode[index].id | 0x4000 | (keep ? 0x8000 : 0);
    a->active = INVALID_MODE;
    ok = !s.bios.Int10CallBios(s.bios.Context, &r) && (USHORT)r.Eax==0x4f;
    if (ok) ok = matching_plane(a, &a->mode[index]);
    if (!ok) {
        VideoPortZeroMemory(&r, sizeof r);
        r.Eax=3;
        s.bios.Int10CallBios(s.bios.Context, &r);
    }
    close_session(&s);
    if (!ok) return ERROR_DEV_NOT_EXIST;
    a->active=index;
    return NO_ERROR;
}
static VP_STATUS reset(Adapter *a) {
    Session s;
    INT10_BIOS_ARGUMENTS r;
    VP_STATUS status;
    if (a->active==INVALID_MODE) return NO_ERROR;
    if (!open_session(a, &s, FALSE)) return ERROR_DEV_NOT_EXIST;
    VideoPortZeroMemory(&r,sizeof r);
    r.Eax=3;
    status=s.bios.Int10CallBios(s.bios.Context, &r);
    close_session(&s);
    if (!status) a->active=INVALID_MODE;
    return status;
}
static VOID describe(Adapter *a, ULONG i, PVIDEO_MODE_INFORMATION o) {
    const Mode *m=&a->mode[i];
    VideoPortZeroMemory(o,sizeof *o);
    o->Length=sizeof *o; o->ModeIndex=i;
    o->VisScreenWidth=o->VideoMemoryBitmapWidth=m->w;
    o->VisScreenHeight=o->VideoMemoryBitmapHeight=m->h;
    o->ScreenStride=m->pitch; o->NumberOfPlanes=1; o->BitsPerPlane=m->bpp;
    o->Frequency=1; /* Firmware default, refresh not programmable */
    o->XMillimeter=m->w*254/960; o->YMillimeter=m->h*254/960;
    if (m->bpp==16) {
        o->NumberRedBits=o->NumberBlueBits=5; o->NumberGreenBits=6;
        o->RedMask=0xf800; o->GreenMask=0x07e0; o->BlueMask=0x001f;
    } else {
        o->NumberRedBits=o->NumberGreenBits=o->NumberBlueBits=8;
        o->RedMask=0xff0000; o->GreenMask=0xff00; o->BlueMask=0xff;
    }
    o->AttributeFlags=VIDEO_MODE_LINEAR|VIDEO_MODE_COLOR|VIDEO_MODE_GRAPHICS|VIDEO_MODE_NO_OFF_SCREEN;
}
static VP_STATUS dispatch(Adapter *a, PVIDEO_REQUEST_PACKET p) {
    ULONG i, n, flags, len;
    PHYSICAL_ADDRESS pa;
    VP_STATUS st;
    PVOID va = NULL;
    PVIDEO_MEMORY_INFORMATION info;
    PVIDEO_NUM_MODES count;
    const Mode *m;
    #define NEED_IN(t) if (!p->InputBuffer || p->InputBufferLength < sizeof(t)) return ERROR_INSUFFICIENT_BUFFER
    #define NEED_OUT(sz) if (!p->OutputBuffer || p->OutputBufferLength < (sz)) return ERROR_INSUFFICIENT_BUFFER
    #define RETURN_SIZE(sz) do {p->StatusBlock->Information=(sz); return NO_ERROR;} while(0)
    switch (p->IoControlCode) {
    case IOCTL_VIDEO_QUERY_NUM_AVAIL_MODES:
        NEED_OUT(sizeof(VIDEO_NUM_MODES));
        if (!enumerate(a)) return ERROR_DEV_NOT_EXIST;
        count=p->OutputBuffer;
        count->NumModes=a->count; count->ModeInformationLength=sizeof(VIDEO_MODE_INFORMATION);
        RETURN_SIZE(sizeof *count);
    case IOCTL_VIDEO_QUERY_AVAIL_MODES:
        if (!enumerate(a)) return ERROR_DEV_NOT_EXIST;
        n=a->count*sizeof(VIDEO_MODE_INFORMATION);
        NEED_OUT(n);
        for(i=0; i<a->count; ++i) describe(a,i,(PVIDEO_MODE_INFORMATION)p->OutputBuffer+i);
        RETURN_SIZE(n);
    case IOCTL_VIDEO_QUERY_CURRENT_MODE:
        NEED_OUT(sizeof(VIDEO_MODE_INFORMATION));
        if (a->active>=a->count) return ERROR_INVALID_FUNCTION;
        describe(a,a->active,p->OutputBuffer);
        RETURN_SIZE(sizeof(VIDEO_MODE_INFORMATION));
    case IOCTL_VIDEO_SET_CURRENT_MODE:
        NEED_IN(VIDEO_MODE);
        n=((PVIDEO_MODE)p->InputBuffer)->RequestedMode;
        if (!enumerate(a)) return ERROR_DEV_NOT_EXIST;
        return set_mode(a,n&~(VIDEO_MODE_NO_ZERO_MEMORY|VIDEO_MODE_MAP_MEM_LINEAR),
                        (n&VIDEO_MODE_NO_ZERO_MEMORY)!=0);
    case IOCTL_VIDEO_RESET_DEVICE:
        return reset(a);
    case IOCTL_VIDEO_MAP_VIDEO_MEMORY:
        NEED_IN(VIDEO_MEMORY);
        NEED_OUT(sizeof(VIDEO_MEMORY_INFORMATION));
        if (((PVIDEO_MEMORY)p->InputBuffer)->RequestedVirtualAddress || a->active>=a->count)
            return ERROR_INVALID_PARAMETER;
        n=MAX_MAPPINGS;
        for (i=0; i<MAX_MAPPINGS; ++i) {
            if (!a->mapping[i]) n=i;
            else if (a->mapped_mode[i]==a->active) return ERROR_BUSY;
        }
        if (n==MAX_MAPPINGS) return ERROR_BUSY;
        m=&a->mode[a->active];
        pa.QuadPart=m->base; len=m->bytes;
        flags=VIDEO_MEMORY_SPACE_MEMORY;
        st=VideoPortMapMemory(a,pa,&len,&flags,&va);
        if (st) return st;
        if (!va || len<m->bytes || flags&VIDEO_MEMORY_SPACE_IO) {
            if (va) VideoPortUnmapMemory(a,va,NULL);
            return ERROR_NOT_ENOUGH_MEMORY;
        }
        for (i=0; i<MAX_MAPPINGS; ++i) {
            if (a->mapping[i]==va) {
                VideoPortUnmapMemory(a,va,NULL);
                return ERROR_BUSY;
            }
        }
        a->mapping[n]=va; a->mapped_mode[n]=a->active;
        info=p->OutputBuffer;
        info->VideoRamBase=info->FrameBufferBase=va;
        info->VideoRamLength=info->FrameBufferLength=m->bytes;
        RETURN_SIZE(sizeof *info);
    case IOCTL_VIDEO_UNMAP_VIDEO_MEMORY:
        NEED_IN(VIDEO_MEMORY);
        va=((PVIDEO_MEMORY)p->InputBuffer)->RequestedVirtualAddress;
        if (!va) return ERROR_INVALID_PARAMETER;
        for (i=0; i<MAX_MAPPINGS && va!=a->mapping[i]; ++i) { }
        if (i==MAX_MAPPINGS) return ERROR_INVALID_PARAMETER;
        st=VideoPortUnmapMemory(a,va,NULL);
        if (!st) { a->mapping[i]=NULL; a->mapped_mode[i]=INVALID_MODE; }
        return st;
    default:
        return ERROR_INVALID_FUNCTION;
    }
}
static BOOLEAN NTAPI start_io(PVOID hw, PVIDEO_REQUEST_PACKET p) {
    p->StatusBlock->Information=0;
    p->StatusBlock->Status=dispatch(hw,p);
    return TRUE;
}
static BOOLEAN NTAPI initialize(PVOID hw) { (void)hw; return TRUE; }
static VP_STATUS NTAPI get_power(PVOID hw, ULONG id, PVIDEO_POWER_MANAGEMENT pm) {
    (void)hw;
    if (pm && (id==DISPLAY_ADAPTER_HW_ID || id==MONITOR_ID) &&
        pm->PowerState==VideoPowerOn) return NO_ERROR;
    return ERROR_DEVICE_REINITIALIZATION_NEEDED;
}
static VP_STATUS NTAPI set_power(PVOID hw, ULONG id, PVIDEO_POWER_MANAGEMENT pm) {
    /* No DPMS or S3 resume support. Do not touch unpowered registers. */
    Adapter *a=hw;
    if (id==DISPLAY_ADAPTER_HW_ID && pm && pm->PowerState!=VideoPowerOn)
        a->active=INVALID_MODE;
    return NO_ERROR;
}
static VP_STATUS NTAPI child(PVOID hw, PVIDEO_CHILD_ENUM_INFO c, PVIDEO_CHILD_TYPE kind,
                             PUCHAR desc, PULONG uid, PULONG reserved) {
    (void)hw; (void)desc;
    if (reserved) *reserved=0;
    if (c->ChildIndex==DISPLAY_ADAPTER_HW_ID) {
        *kind=VideoChip; *uid=DISPLAY_ADAPTER_HW_ID;
        return VIDEO_ENUM_MORE_DEVICES;
    }
    if (!c->ChildIndex) return VIDEO_ENUM_INVALID_DEVICE;
    if (c->ChildIndex!=1) return VIDEO_ENUM_NO_MORE_DEVICES;
    *kind=Monitor; *uid=MONITOR_ID;
    return VIDEO_ENUM_MORE_DEVICES;
}
static VP_STATUS NTAPI find_adapter(PVOID hw, PVOID ctx, PWSTR arg,
                                    PVIDEO_PORT_CONFIG_INFO ci, PUCHAR again) {
    Adapter *a=hw;
    ULONG pci[8], i, bar0=0, bar2=0, vga=0;
    PHYSICAL_ADDRESS pa;
    VIDEO_ACCESS_RANGE ranges[16];
    (void)ctx; (void)arg;
    *again=FALSE;
    if (ci->Length<SIZE_OF_NT4_VIDEO_PORT_CONFIG_INFO ||
        VideoPortGetBusData(hw,PCIConfiguration,0,pci,0,sizeof pci)!=sizeof pci ||
        pci[0]!=VLV_PCI_ID || !(pci[1]&2) || (pci[2]>>16)!=0x0300 ||
        (pci[4]&1) || (pci[6]&1) || pci[5] || pci[7] ||
        VideoPortGetVgaStatus(hw,&vga) || !(vga&DEVICE_VGA_ENABLED)) return ERROR_DEV_NOT_EXIST;
    VideoPortZeroMemory(a,sizeof *a);
    VideoPortZeroMemory(ranges,sizeof ranges);
    if (VideoPortGetAccessRanges(hw,0,NULL,16,ranges,NULL,NULL,NULL)) return ERROR_DEV_NOT_EXIST;
    for (i=0;i<16;++i) {
        ULONG base=ranges[i].RangeStart.LowPart, bytes=ranges[i].RangeLength;
        if (ranges[i].RangeInIoSpace || ranges[i].RangeStart.HighPart || !base ||
            !bytes || bytes-1>0xffffffffu-base) continue;
        if (base==(pci[4]&~15u) && bytes>=MMIO_BYTES) bar0=base;
        if (base==(pci[6]&~15u) && bytes>=0x200000u) {bar2=base; a->capacity=bytes;}
    }
    if (!bar0 || !bar2 || (bar0>=bar2 ? bar0-bar2<a->capacity : bar2-bar0<MMIO_BYTES)) {
        VideoPortVerifyAccessRanges(hw,0,NULL);
        return ERROR_DEV_NOT_EXIST;
    }
    pa.QuadPart=bar0;
    a->mmio=VideoPortGetDeviceBase(hw,pa,MMIO_BYTES,VIDEO_MEMORY_SPACE_MEMORY);
    if (!a->mmio) {
        VideoPortVerifyAccessRanges(hw,0,NULL);
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    a->mmio_bytes=MMIO_BYTES;
    a->aperture=bar2;
    a->active=INVALID_MODE;
    ci->VdmPhysicalVideoMemoryAddress.QuadPart=0;
    ci->VdmPhysicalVideoMemoryLength=0;
    ci->HardwareStateSize=0;
    return NO_ERROR;
}
ULONG NTAPI DriverEntry(PVOID driver, PVOID path) {
    VIDEO_HW_INITIALIZATION_DATA d;
    VideoPortZeroMemory(&d,sizeof d);
    d.HwInitDataSize=SIZE_OF_WXP_VIDEO_HW_INITIALIZATION_DATA;
    d.AdapterInterfaceType=PCIBus;
    d.HwFindAdapter=find_adapter;
    d.HwInitialize=initialize;
    d.HwStartIO=start_io;
    d.HwDeviceExtensionSize=sizeof(Adapter);
    d.HwGetPowerState=get_power; d.HwSetPowerState=set_power;
    d.HwGetVideoChildDescriptor=child;
    return VideoPortInitialize(driver,path,&d,NULL);
}
