/* Native tests for the actual parsers in j19probe.c, no Win32 APIs needed. */
#define J19_PARSER_TEST
#include "j19probe.c"
#include <assert.h>
#include <stdio.h>
#include <wchar.h>

static void fix_checksum(unsigned char *b) {
    unsigned i, sum = 0;
    for (i = 0; i < 127; ++i) sum += b[i];
    b[127] = (unsigned char)(0u - sum);
}

int main(void) {
    const wchar_t *id = L"PCI\\VEN_8086&DEV_0f31&SUBSYS_1234ABCD&REV_0E";
    const wchar_t *classes = L"PCI\\VEN_8086&DEV_0F31\0PCI\\CC_030000\0";
    unsigned char edid[128] = {0,255,255,255,255,255,255,0};
    unsigned char *d = edid + 54;
    struct timing t;
    assert(display_class(classes));
    assert(display_class(L"pci\\ven_8086&cc_0300\0"));
    assert(!display_class(L"PCI\\CC_0200\0PCI\\CC_0C03\0"));
    assert(!display_class(L"\0"));
    assert(!wcsncmp(hex_field(id,L"VEN_",4),L"8086",4));
    assert(!wcsncmp(hex_field(id,L"&DEV_",4),L"0f31",4));
    assert(!wcsncmp(hex_field(id,L"&SUBSYS_",8),L"1234ABCD",8));
    assert(!wcscmp(hex_field(id,L"&REV_",2),L"0E"));
    assert(!hex_field(L"&DEV_0F31\\private",L"&DEV_",4));
    assert(!hex_field(L"&DEV_0F3",L"&DEV_",4));
    assert(!hex_field(L"&DEV_0F3Z",L"&DEV_",4));
    assert(!hex_field(L"&DEV_0F311",L"&DEV_",4));
    assert(first_timing(edid,127,&t) < 0);
    assert(first_timing(edid,128,&t) < 0);
    fix_checksum(edid);
    assert(first_timing(edid,128,&t) == 0);
    /* 148.5 MHz, horizontal 1920+280, vertical 1080+45 */
    d[0]=0x02; d[1]=0x3a; d[2]=0x80; d[3]=0x18; d[4]=0x71;
    d[5]=0x38; d[6]=0x2d; d[7]=0x40;
    fix_checksum(edid);
    assert(first_timing(edid,128,&t)==1 && t.width==1920 && t.height==1080);
    assert(!t.interlaced && t.hz100==6000);
    d[0]=0xf3; d[1]=0x39;
    fix_checksum(edid);
    assert(first_timing(edid,128,&t)==1 && t.hz100==5994);
    d[17]=0x80; d[5]=0x1c; d[7]=0x20;
    fix_checksum(edid);
    assert(first_timing(edid,128,&t)==1 && t.interlaced && t.height==1080 && !t.hz100);
    edid[7]=1;
    fix_checksum(edid);
    assert(first_timing(edid,128,&t) < 0);
    puts("j19probe PCI/EDID parser tests passed");
    return 0;
}
