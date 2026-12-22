/*
 * NVX XP XDDM Display Driver
 *
 * GDI drawing hooks other than BitBlt/CopyBits/TextOut. GDI renders each of
 * these into the system-memory shadow bitmap through the Eng* functions; the
 * driver then uploads only the pixels the operation can have changed. Without
 * these hooks GDI would draw behind the driver's back and the pixels would only
 * reach the screen on a later full-screen scan, which also overwrote
 * GPU-rendered (OpenGL) pixels on the scanlines it touched.
 *
 * NT 4.0 (NVX_DDI_NT4) has no TransparentBlt/AlphaBlend/GradientFill/
 * StretchBltROP in WIN32K.SYS, so those hooks are built only for NT 5.x.
 */

#include "driver.h"

#define NVX_DRAW_KIND NVX_UPLOAD_KIND_BITBLT

static BOOL
NvxDrawDone(SURFOBJ *pso, CLIPOBJ *pco, const RECTL *bounds, BOOL result)
{
    if(result) (void)NvxUploadDrawnRect(pso,pco,bounds,NVX_DRAW_KIND);
    return result;
}

/* The surface rectangle, for operations whose extent cannot be bounded
   cheaply; NvxUploadDrawnRect then narrows it to the clip. */
static VOID
NvxSurfaceRect(SURFOBJ *pso, RECTL *r)
{
    r->left=0;
    r->top=0;
    r->right=pso?pso->sizlBitmap.cx:0;
    r->bottom=pso?pso->sizlBitmap.cy:0;
}

static VOID
NvxPathRect(PATHOBJ *ppo, LONG margin, RECTL *r)
{
    RECTFX b;
    PATHOBJ_vGetBounds(ppo,&b);
    r->left=(b.xLeft>>4)-margin;
    r->top=(b.yTop>>4)-margin;
    r->right=((b.xRight+15)>>4)+margin;
    r->bottom=((b.yBottom+15)>>4)+margin;
}

/* Rectangle touched by a stroked path. Cosmetic (one pixel) pens stay close
   to the path bounds; geometric pens can be arbitrarily wide or mitered, so
   those fall back to the clip bounds. */
static VOID
NvxStrokeRect(SURFOBJ *pso, PATHOBJ *ppo, LINEATTRS *pla, RECTL *r)
{
    if(pla && (pla->fl & LA_GEOMETRIC))
        NvxSurfaceRect(pso,r);
    else
        NvxPathRect(ppo,2,r);
}

BOOL APIENTRY
DrvStrokePath(SURFOBJ *pso, PATHOBJ *ppo, CLIPOBJ *pco, XFORMOBJ *pxo,
              BRUSHOBJ *pbo, POINTL *pptlBrushOrg, LINEATTRS *plineattrs,
              MIX mix)
{
    RECTL r={0,0,0,0};
    BOOL ok=EngStrokePath(pso,ppo,pco,pxo,pbo,pptlBrushOrg,plineattrs,mix);
    if(ok) NvxStrokeRect(pso,ppo,plineattrs,&r);
    return NvxDrawDone(pso,pco,&r,ok);
}

BOOL APIENTRY
DrvFillPath(SURFOBJ *pso, PATHOBJ *ppo, CLIPOBJ *pco, BRUSHOBJ *pbo,
            POINTL *pptlBrushOrg, MIX mix, FLONG flOptions)
{
    RECTL r={0,0,0,0};
    BOOL ok=EngFillPath(pso,ppo,pco,pbo,pptlBrushOrg,mix,flOptions);
    if(ok) NvxPathRect(ppo,1,&r);
    return NvxDrawDone(pso,pco,&r,ok);
}

BOOL APIENTRY
DrvStrokeAndFillPath(SURFOBJ *pso, PATHOBJ *ppo, CLIPOBJ *pco,
                     XFORMOBJ *pxo, BRUSHOBJ *pboStroke,
                     LINEATTRS *plineattrs, BRUSHOBJ *pboFill,
                     POINTL *pptlBrushOrg, MIX mixFill, FLONG flOptions)
{
    RECTL r={0,0,0,0};
    BOOL ok=EngStrokeAndFillPath(pso,ppo,pco,pxo,pboStroke,plineattrs,
                                 pboFill,pptlBrushOrg,mixFill,flOptions);
    if(ok) NvxStrokeRect(pso,ppo,plineattrs,&r);
    return NvxDrawDone(pso,pco,&r,ok);
}

BOOL APIENTRY
DrvPaint(SURFOBJ *pso, CLIPOBJ *pco, BRUSHOBJ *pbo, POINTL *pptlBrushOrg,
         MIX mix)
{
    RECTL r;
    BOOL ok=EngPaint(pso,pco,pbo,pptlBrushOrg,mix);
    NvxSurfaceRect(pso,&r);
    return NvxDrawDone(pso,pco,&r,ok);
}

BOOL APIENTRY
DrvLineTo(SURFOBJ *pso, CLIPOBJ *pco, BRUSHOBJ *pbo, LONG x1, LONG y1,
          LONG x2, LONG y2, RECTL *prclBounds, MIX mix)
{
    RECTL r;
    BOOL ok=EngLineTo(pso,pco,pbo,x1,y1,x2,y2,prclBounds,mix);
    if(!ok) return FALSE;
    if(prclBounds) {
        r=*prclBounds;
    } else {
        r.left=(x1<x2?x1:x2);
        r.top=(y1<y2?y1:y2);
        r.right=(x1>x2?x1:x2)+1;
        r.bottom=(y1>y2?y1:y2)+1;
    }
    /* The bounds are documented as inclusive of the last pixel on some
       engines; one extra pixel is cheap insurance. */
    r.left--; r.top--; r.right++; r.bottom++;
    return NvxDrawDone(pso,pco,&r,TRUE);
}

BOOL APIENTRY
DrvStretchBlt(SURFOBJ *psoDest, SURFOBJ *psoSrc, SURFOBJ *psoMask,
              CLIPOBJ *pco, XLATEOBJ *pxlo, COLORADJUSTMENT *pca,
              POINTL *pptlHTOrg, RECTL *prclDest, RECTL *prclSrc,
              POINTL *pptlMask, ULONG iMode)
{
    BOOL ok=EngStretchBlt(psoDest,psoSrc,psoMask,pco,pxlo,pca,pptlHTOrg,
                          prclDest,prclSrc,pptlMask,iMode);
    return NvxDrawDone(psoDest,pco,prclDest,ok);
}

#ifndef NVX_DDI_NT4
/* NT 4.0 WIN32K.SYS exports no EngPlgBlt: GDI keeps handling PlgBlt there. */
BOOL APIENTRY
DrvPlgBlt(SURFOBJ *psoTrg, SURFOBJ *psoSrc, SURFOBJ *psoMsk, CLIPOBJ *pco,
          XLATEOBJ *pxlo, COLORADJUSTMENT *pca, POINTL *pptlBrushOrg,
          POINTFIX *pptfx, RECTL *prcl, POINTL *pptl, ULONG iMode)
{
    RECTL r={0,0,0,0};
    BOOL ok=EngPlgBlt(psoTrg,psoSrc,psoMsk,pco,pxlo,pca,pptlBrushOrg,pptfx,
                      prcl,pptl,iMode);
    if(ok) {
        /* pptfx holds three corners of a parallelogram; the fourth is
           p1 + p2 - p0. */
        LONG x[4], y[4], i;
        x[0]=pptfx[0].x; y[0]=pptfx[0].y;
        x[1]=pptfx[1].x; y[1]=pptfx[1].y;
        x[2]=pptfx[2].x; y[2]=pptfx[2].y;
        x[3]=x[1]+x[2]-x[0]; y[3]=y[1]+y[2]-y[0];
        r.left=r.right=x[0]; r.top=r.bottom=y[0];
        for(i=1;i<4;i++) {
            if(x[i]<r.left) r.left=x[i];
            if(x[i]>r.right) r.right=x[i];
            if(y[i]<r.top) r.top=y[i];
            if(y[i]>r.bottom) r.bottom=y[i];
        }
        r.left=(r.left>>4)-1;
        r.top=(r.top>>4)-1;
        r.right=((r.right+15)>>4)+1;
        r.bottom=((r.bottom+15)>>4)+1;
    }
    return NvxDrawDone(psoTrg,pco,&r,ok);
}
#endif

#ifndef NVX_DDI_NT4
BOOL APIENTRY
DrvStretchBltROP(SURFOBJ *psoDest, SURFOBJ *psoSrc, SURFOBJ *psoMask,
                 CLIPOBJ *pco, XLATEOBJ *pxlo, COLORADJUSTMENT *pca,
                 POINTL *pptlHTOrg, RECTL *prclDest, RECTL *prclSrc,
                 POINTL *pptlMask, ULONG iMode, BRUSHOBJ *pbo, DWORD rop4)
{
    BOOL ok=EngStretchBltROP(psoDest,psoSrc,psoMask,pco,pxlo,pca,pptlHTOrg,
                             prclDest,prclSrc,pptlMask,iMode,pbo,rop4);
    return NvxDrawDone(psoDest,pco,prclDest,ok);
}

BOOL APIENTRY
DrvTransparentBlt(SURFOBJ *psoDst, SURFOBJ *psoSrc, CLIPOBJ *pco,
                  XLATEOBJ *pxlo, RECTL *prclDst, RECTL *prclSrc,
                  ULONG iTransColor, ULONG ulReserved)
{
    BOOL ok=EngTransparentBlt(psoDst,psoSrc,pco,pxlo,prclDst,prclSrc,
                              iTransColor,ulReserved);
    return NvxDrawDone(psoDst,pco,prclDst,ok);
}

BOOL APIENTRY
DrvAlphaBlend(SURFOBJ *psoDest, SURFOBJ *psoSrc, CLIPOBJ *pco,
              XLATEOBJ *pxlo, RECTL *prclDest, RECTL *prclSrc,
              BLENDOBJ *pBlendObj)
{
    BOOL ok=EngAlphaBlend(psoDest,psoSrc,pco,pxlo,prclDest,prclSrc,pBlendObj);
    return NvxDrawDone(psoDest,pco,prclDest,ok);
}

BOOL APIENTRY
DrvGradientFill(SURFOBJ *psoDest, CLIPOBJ *pco, XLATEOBJ *pxlo,
                TRIVERTEX *pVertex, ULONG nVertex, PVOID pMesh, ULONG nMesh,
                RECTL *prclExtents, POINTL *pptlDitherOrg, ULONG ulMode)
{
    BOOL ok=EngGradientFill(psoDest,pco,pxlo,pVertex,nVertex,pMesh,nMesh,
                            prclExtents,pptlDitherOrg,ulMode);
    return NvxDrawDone(psoDest,pco,prclExtents,ok);
}
#endif /* !NVX_DDI_NT4 */
