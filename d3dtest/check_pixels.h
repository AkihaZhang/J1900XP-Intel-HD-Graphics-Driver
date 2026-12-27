/* Full ARGB readback for the 64x64 depth and shader cases. */
static BOOL check_pixels(const D3DLOCKED_RECT *r)
{
    UINT errors=0;
    line("  readback_pitch=%d",r->Pitch);
    if (!r->pBits || r->Pitch<SIDE*4 || r->Pitch>0x7fffffff/SIDE) {
        line("  invalid readback buffer");
        return FALSE;
    }
    for (UINT y=0;y<SIDE;y++) for (UINT x=0;x<SIDE;x++) {
        const BYTE *p=(const BYTE *)r->pBits+y*r->Pitch+4*x;
        DWORD got=p[0]|((DWORD)p[1]<<8)|((DWORD)p[2]<<16)|((DWORD)p[3]<<24);
        DWORD want=expected(x,y);
        if (got!=want && !errors++)
            line("  MISMATCH (%u,%u) ARGB=%08lX expected=%08lX",x,y,got,want);
    }
    line("  compared=4096 errors=%u %s",errors,errors?"FAIL":"OK");
    return !errors;
}
