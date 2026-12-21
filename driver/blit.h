/* Synchronous CPU path for the active, GDI-managed primary bitmap.
 * Return -1 for Eng fallback, 0 on a dormant primary, 1 on completion.
 * All coordinates are checked before forming offsets into the mapping. */
static int primary_blt(SURFOBJ *dst, SURFOBJ *src, CLIPOBJ *clip, XLATEOBJ *xlate,
                       RECTL *target, POINTL *point, ULONG color, BOOL move) {
    Screen *s;
    RECTL r;
    LONG w,h,pitch,bpp,dx=0,dy=0,x,y,step=1;
    if (!dst || !target || !dst->dhpdev || dst->iType!=STYPE_BITMAP ||
        (move && (src!=dst || !point || (xlate && !(xlate->flXlate & XO_TRIVIAL)))) ||
        (!move && src)) return -1;
    s=(Screen *)dst->dhpdev;
    if (!s->screen || s->screen!=dst->hsurf || s->dev!=dst->hdev ||
        !dst->pvScan0 || dst->pvScan0!=s->map.RequestedVirtualAddress) return -1;
    if (!s->active) return 0;
    w=s->mode.VisScreenWidth; h=s->mode.VisScreenHeight;
    pitch=s->mode.ScreenStride; bpp=s->mode.BitsPerPlane/8;
    r=*target;
    if (dst->sizlBitmap.cx!=w || dst->sizlBitmap.cy!=h || dst->lDelta!=pitch ||
        dst->cjBits<(ULONG)(pitch*h) ||
        dst->iBitmapFormat!=(bpp==2 ? BMF_16BPP : BMF_32BPP) ||
        r.left<0 || r.top<0 || r.right>w || r.bottom>h ||
        r.left>=r.right || r.top>=r.bottom) return -1;
    if (move) {
        if (point->x<0 || point->y<0 || point->x>w-(r.right-r.left) ||
            point->y>h-(r.bottom-r.top)) return -1;
        dx=point->x-r.left; dy=point->y-r.top;
        if (dy<0) step=-1;
    }
    if (clip && clip->iDComplexity!=DC_TRIVIAL) {
        if (clip->iDComplexity!=DC_RECT) return -1;
        if (r.left<clip->rclBounds.left) r.left=clip->rclBounds.left;
        if (r.top<clip->rclBounds.top) r.top=clip->rclBounds.top;
        if (r.right>clip->rclBounds.right) r.right=clip->rclBounds.right;
        if (r.bottom>clip->rclBounds.bottom) r.bottom=clip->rclBounds.bottom;
        if (r.left>=r.right || r.top>=r.bottom) return 1;
    }
    /* Volatile pixel accesses avoid speculative overreads of video memory.
       Copy overlapping rows bottom-up, overlapping columns right-to-left. */
    for (y=step>0 ? r.top : r.bottom-1; y>=r.top && y<r.bottom; y+=step) {
        volatile UCHAR *row=(volatile UCHAR *)dst->pvScan0+y*pitch;
        volatile UCHAR *from=(volatile UCHAR *)dst->pvScan0+(y+dy)*pitch;
        LONG delta=dx<0 ? -1 : 1;
        for (x=delta>0 ? r.left : r.right-1; x>=r.left && x<r.right; x+=delta) {
            if (bpp==2) ((volatile USHORT *)row)[x]=move ?
                ((volatile USHORT *)from)[x+dx] : (USHORT)color;
            else ((volatile ULONG *)row)[x]=move ?
                ((volatile ULONG *)from)[x+dx] : color;
        }
    }
    return 1;
}

BOOL APIENTRY DrvBitBlt(SURFOBJ *dst, SURFOBJ *src, SURFOBJ *mask, CLIPOBJ *clip,
    XLATEOBJ *xlate, RECTL *target, POINTL *point, POINTL *maskPt,
    BRUSHOBJ *brush, POINTL *brushPt, ROP4 rop) {
    int result=-1;
    if (!mask) {
        if (rop==0xcccc)
            result=primary_blt(dst,src,clip,xlate,target,point,0,TRUE);
        else if (rop==0 || rop==0xffff)
            result=primary_blt(dst,src,clip,xlate,target,NULL,rop ? ~0u : 0,FALSE);
        else if (rop==0xf0f0 && brush && brush->iSolidColor!=0xffffffffu)
            result=primary_blt(dst,src,clip,xlate,target,NULL,brush->iSolidColor,FALSE);
    }
    if (result>=0) return result;
    return EngBitBlt(dst,src,mask,clip,xlate,target,point,maskPt,brush,brushPt,rop);
}
BOOL APIENTRY DrvCopyBits(SURFOBJ *dst, SURFOBJ *src, CLIPOBJ *clip,
    XLATEOBJ *xlate, RECTL *target, POINTL *point) {
    int result=primary_blt(dst,src,clip,xlate,target,point,0,TRUE);
    if (result>=0) return result;
    return EngCopyBits(dst,src,clip,xlate,target,point);
}
