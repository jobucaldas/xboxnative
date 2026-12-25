// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Guest GDI objects: memory DCs, bitmaps/DIB sections (real pixel memory),
// solid brushes, fonts (attributes only) and rectangle-list regions. Handles
// are registry entries, never host GDI handles. Window DCs (user32 GetDC
// records) have no surface here: drawing to them is refused, not faked.
// Semantics follow Wine 10 win32u (bitmap.c, dc.c, region.c, dib.c); text
// rasterization and colour profiles are not provided.
#include <windows.h>
#include <cstddef>
#include <climits>
#include <cmath>
#include <cstring>
#include <cwchar>
#include <cstdint>
#include <memory>
#include <string>
#include <mutex>
#include <map>
#include <vector>
#include <algorithm>

namespace gdi32_core {
// Desktop GDI constants (the UWP SDK hides them under WINAPI_FAMILY_APP)
constexpr int kTransparent = 1, kOpaque = 2;
constexpr COLORREF kClrInvalid = 0xFFFFFFFFu;
constexpr UINT kGdiError = 0xFFFFFFFFu;
constexpr UINT kGgoGlyphIndex = 0x80, kGgoUnhinted = 0x100;
constexpr UINT kEtoOpaque = 0x0002;
constexpr UINT kTaLeft = 0;
constexpr int kBlackOnWhite = 1, kMaxStretchMode = 4;   // BLACKONWHITE..HALFTONE (STRETCH_* share 1..4)
constexpr int kMmText = 1, kMmAnisotropic = 8;          // MM_TEXT (default) .. MM_ANISOTROPIC (MM_MIN..MM_MAX)
constexpr int kPsSolid = 0, kPsNull = 5, kPsInsideFrame = 6;

enum class Kind { Bitmap, Brush, Font, Region, Pen, MemoryDc, DisplayDc, Palette };
struct Object {
    Kind kind;
    bool stock=false;                 // default DC objects: shared, never freed
    bool hollow=false;                // NULL_BRUSH / NULL_PEN: draw/fill is a no-op
    // Bitmap: width/height/bpp, top-down rows of `stride` bytes at `bits`.
    int width=0,height=0,bpp=0,stride=0;bool topDown=false;BYTE* bits=nullptr;std::vector<BYTE> storage;bool section=false;
    COLORREF color=0;                 // brush / pen
    UINT penStyle=0; int penWidth=0;  // pen
    LOGFONTW font{};                  // font
    std::vector<RECT> rects;          // region: disjoint rectangles
    Object* selectedBitmap=nullptr;   // memory DC
    HGDIOBJ selectedBrush=nullptr,selectedFont=nullptr,selectedPen=nullptr;
    HPALETTE selectedPalette=nullptr; // DC: palette chosen by SelectPalette (none until then)
    int bkMode=kOpaque;
    COLORREF bkColor=RGB(255,255,255),textColor=RGB(0,0,0);
    UINT textAlign=kTaLeft;
    int stretchMode=kBlackOnWhite;
    int mapMode=kMmText;
    LONG curX=0,curY=0;               // DC: current position (MoveToEx), logical = device under MM_TEXT
    int selections=0;                // bitmap selected into a DC
};
inline std::recursive_mutex objectsM;
inline std::map<void*,std::unique_ptr<Object>> objects;
inline Object* find(HGDIOBJ h,Kind kind) {
    auto it=objects.find(h);return it!=objects.end()&&it->second->kind==kind?it->second.get():nullptr;
}
inline Object* any(HGDIOBJ h){auto it=objects.find(h);return it==objects.end()?nullptr:it->second.get();}
inline HGDIOBJ add(std::unique_ptr<Object> o){void* h=o.get();objects.emplace(h,std::move(o));return (HGDIOBJ)h;}
// A new memory DC holds the stock 1x1 bitmap, white brush, system font and black pen,
// so the first SelectObject of each kind returns a real (stock) handle, as on Windows.
inline Object* stock(Kind kind) {
    static Object* objectsByKind[4]{};
    int i=kind==Kind::Bitmap?0:kind==Kind::Brush?1:kind==Kind::Font?2:3;
    if(!objectsByKind[i]) {
        auto o=std::make_unique<Object>();o->kind=kind;o->stock=true;
        if(kind==Kind::Bitmap){o->width=o->height=1;o->bpp=32;o->stride=4;o->topDown=true;o->storage.assign(4,0);o->bits=o->storage.data();}
        if(kind==Kind::Brush)o->color=RGB(255,255,255);
        if(kind==Kind::Font){wcscpy_s(o->font.lfFaceName,L"System");o->font.lfHeight=16;o->font.lfWeight=FW_BOLD;}
        if(kind==Kind::Pen){o->penStyle=kPsSolid;o->penWidth=0;o->color=RGB(0,0,0);}
        objectsByKind[i]=o.get();add(std::move(o));
    }
    return objectsByKind[i];
}

// ---- Bitmaps. Only 32-bpp pixels are stored (what DIB sections and
// compatible bitmaps of this 32-bpp display use); other depths are refused.
inline Object* make_bitmap(int w,int h,int bpp,bool topDown) {
    if(w<=0||h<=0||w>16384||h>16384||bpp!=32){SetLastError(ERROR_INVALID_PARAMETER);return nullptr;}
    auto o=std::make_unique<Object>();o->kind=Kind::Bitmap;o->width=w;o->height=h;o->bpp=32;o->stride=w*4;o->topDown=topDown;
    o->storage.assign(size_t(o->stride)*h,0);o->bits=o->storage.data();
    auto raw=o.get();add(std::move(o));return raw;
}
inline HBITMAP WINAPI create_bitmap(int w,int h,UINT planes,UINT bpp,const void* init) {
    if(planes!=1){SetLastError(ERROR_INVALID_PARAMETER);return nullptr;}
    std::lock_guard<std::recursive_mutex> l(objectsM);
    auto o=make_bitmap(w,h,int(bpp),true);if(!o)return nullptr;
    if(init)for(int y=0;y<h;++y)memcpy(o->bits+size_t(y)*o->stride,(const BYTE*)init+size_t(y)*((w*4+1)&~1),size_t(w)*4); // DDB rows are WORD aligned
    return (HBITMAP)o;
}
inline HBITMAP WINAPI create_compatible_bitmap(HDC,int w,int h) {
    std::lock_guard<std::recursive_mutex> l(objectsM);
    return (HBITMAP)make_bitmap(w,h,32,true);
}
inline HBITMAP WINAPI create_dib_section(HDC,const BITMAPINFO* info,UINT usage,void** bits,HANDLE section,DWORD) {
    if(bits)*bits=nullptr;
    if(!info||usage>1){SetLastError(ERROR_INVALID_PARAMETER);return nullptr;}
    if(section){SetLastError(ERROR_NOT_SUPPORTED);return nullptr;}   // file-mapping backed sections
    auto& hd=info->bmiHeader;
    if(hd.biSize<sizeof(BITMAPINFOHEADER)||hd.biPlanes!=1||(hd.biCompression!=BI_RGB&&hd.biCompression!=BI_BITFIELDS)){SetLastError(ERROR_INVALID_PARAMETER);return nullptr;}
    std::lock_guard<std::recursive_mutex> l(objectsM);
    auto o=make_bitmap(hd.biWidth,hd.biHeight<0?-hd.biHeight:hd.biHeight,hd.biBitCount,hd.biHeight<0);if(!o)return nullptr;
    o->section=true;if(bits)*bits=o->bits;return (HBITMAP)o;
}
// GetDIBits for 32-bpp bitmaps: header query (bits==NULL) or row copy.
inline int WINAPI get_dibits(HDC,HBITMAP h,UINT start,UINT lines,void* out,BITMAPINFO* info,UINT usage) {
    std::lock_guard<std::recursive_mutex> l(objectsM);
    auto b=find(h,Kind::Bitmap);if(!b||!info||usage>1){SetLastError(ERROR_INVALID_PARAMETER);return 0;}
    auto& hd=info->bmiHeader;if(hd.biSize<sizeof(BITMAPINFOHEADER)){SetLastError(ERROR_INVALID_PARAMETER);return 0;}
    if(!out||!hd.biBitCount) {
        hd.biWidth=b->width;hd.biHeight=b->topDown?-b->height:b->height;hd.biPlanes=1;hd.biBitCount=32;
        // 32-bpp BI_RGB is exactly this BGRX layout, and needs no colour masks
        // (callers often pass only a BITMAPINFOHEADER).
        hd.biCompression=BI_RGB;hd.biSizeImage=DWORD(b->stride*b->height);hd.biClrUsed=0;hd.biClrImportant=0;
        return 1;
    }
    if(hd.biBitCount!=32||hd.biWidth!=b->width){SetLastError(ERROR_NOT_SUPPORTED);return 0;}
    const bool wantTopDown=hd.biHeight<0;UINT copied=0;
    for(UINT i=0;i<lines&&start+i<UINT(b->height);++i,++copied) {
        UINT row=start+i;   // DIB row index counted from the bottom unless top-down
        int src=b->topDown==wantTopDown?int(row):b->height-1-int(row);
        memcpy((BYTE*)out+size_t(i)*b->stride,b->bits+size_t(src)*b->stride,b->stride);
    }
    return int(copied);
}

// ---- DCs
inline HDC WINAPI create_compatible_dc(HDC) {
    std::lock_guard<std::recursive_mutex> l(objectsM);
    auto o=std::make_unique<Object>();o->kind=Kind::MemoryDc;
    o->selectedBitmap=stock(Kind::Bitmap);o->selectedBrush=stock(Kind::Brush);
    o->selectedFont=stock(Kind::Font);o->selectedPen=stock(Kind::Pen);
    return (HDC)add(std::move(o));
}
// Only the display driver exists ("DISPLAY" or \\.\DISPLAY1).
inline HDC WINAPI create_dc_w(LPCWSTR driver,LPCWSTR device,LPCWSTR,const void*) {
    auto display=[](LPCWSTR s){return s&&(!_wcsicmp(s,L"DISPLAY")||!_wcsicmp(s,L"\\\\.\\DISPLAY1"));};
    if(!display(driver)&&!display(device)){SetLastError(ERROR_INVALID_PARAMETER);return nullptr;}
    std::lock_guard<std::recursive_mutex> l(objectsM);
    auto o=std::make_unique<Object>();o->kind=Kind::DisplayDc;
    o->selectedBrush=stock(Kind::Brush);o->selectedFont=stock(Kind::Font);o->selectedPen=stock(Kind::Pen);
    return (HDC)add(std::move(o));
}
// CreateDCA widens the ANSI names (CP_ACP, NULL stays NULL) and delegates, so it
// accepts and refuses exactly what CreateDCW does. DEVMODEA is hidden by the UWP SDK.
inline HDC WINAPI create_dc_a(LPCSTR driver,LPCSTR device,LPCSTR port,const void* mode) {
    auto widen=[](LPCSTR s,std::wstring& out)->LPCWSTR {
        if(!s)return nullptr;
        int n=MultiByteToWideChar(CP_ACP,0,s,-1,nullptr,0);
        if(n>0){out.assign(size_t(n),L'\0');n=MultiByteToWideChar(CP_ACP,0,s,-1,&out[0],n);}
        if(n<=0)out.assign(1,L'\0');   // unconvertible: an empty name, which create_dc_w refuses
        return out.c_str();
    };
    std::wstring wdriver,wdevice,wport;
    return create_dc_w(widen(driver,wdriver),widen(device,wdevice),widen(port,wport),mode);
}
inline BOOL WINAPI delete_dc(HDC h) {
    std::lock_guard<std::recursive_mutex> l(objectsM);
    auto d=any(h);if(!d||(d->kind!=Kind::MemoryDc&&d->kind!=Kind::DisplayDc)){SetLastError(ERROR_INVALID_HANDLE);return FALSE;}
    if(d->selectedBitmap&&!d->selectedBitmap->stock)--d->selectedBitmap->selections;
    if(auto pen=any(d->selectedPen);pen&&!pen->stock)--pen->selections;
    objects.erase(h);return TRUE;
}
inline HGDIOBJ WINAPI select_object(HDC dc,HGDIOBJ h) {
    std::lock_guard<std::recursive_mutex> l(objectsM);
    auto d=any(dc);auto o=any(h);
    if(!d||(d->kind!=Kind::MemoryDc&&d->kind!=Kind::DisplayDc)||!o){SetLastError(ERROR_INVALID_HANDLE);return nullptr;}
    switch(o->kind) {
    case Kind::Bitmap: {
        if(d->kind!=Kind::MemoryDc||(!o->stock&&o->selections&&d->selectedBitmap!=o))return nullptr;   // one DC at a time
        auto old=d->selectedBitmap;if(old&&!old->stock)--old->selections;d->selectedBitmap=o;if(!o->stock)++o->selections;
        return (HGDIOBJ)old;
    }
    case Kind::Brush:{auto old=d->selectedBrush;d->selectedBrush=h;return old;}
    case Kind::Font:{auto old=d->selectedFont;d->selectedFont=h;return old;}
    case Kind::Pen:{
        auto old=any(d->selectedPen);
        if(old&&!old->stock)--old->selections;
        auto oldHandle=d->selectedPen;
        d->selectedPen=h;
        if(!o->stock)++o->selections;
        return oldHandle;
    }
    case Kind::Region:return (HGDIOBJ)(ULONG_PTR)(o->rects.empty()?NULLREGION:o->rects.size()==1?SIMPLEREGION:COMPLEXREGION);
    default:SetLastError(ERROR_INVALID_HANDLE);return nullptr;
    }
}
inline Object* dc_obj(HDC dc){auto o=any(dc);return (o&&(o->kind==Kind::MemoryDc||o->kind==Kind::DisplayDc))?o:nullptr;}
inline int WINAPI set_bk_mode(HDC dc,int mode) {
    std::lock_guard<std::recursive_mutex> l(objectsM);
    auto d=dc_obj(dc);if(!d){SetLastError(ERROR_INVALID_HANDLE);return 0;}
    if(mode!=kTransparent&&mode!=kOpaque){SetLastError(ERROR_INVALID_PARAMETER);return 0;}
    int old=d->bkMode;d->bkMode=mode;return old;
}
inline int WINAPI get_bk_mode(HDC dc) {
    std::lock_guard<std::recursive_mutex> l(objectsM);
    auto d=dc_obj(dc);if(!d){SetLastError(ERROR_INVALID_HANDLE);return 0;}
    return d->bkMode;
}
inline COLORREF WINAPI set_bk_color(HDC dc,COLORREF color) {
    std::lock_guard<std::recursive_mutex> l(objectsM);
    auto d=dc_obj(dc);if(!d){SetLastError(ERROR_INVALID_HANDLE);return kClrInvalid;}
    if(color==kClrInvalid){SetLastError(ERROR_INVALID_PARAMETER);return kClrInvalid;}
    COLORREF old=d->bkColor;d->bkColor=color;return old;
}
inline COLORREF WINAPI get_bk_color(HDC dc) {
    std::lock_guard<std::recursive_mutex> l(objectsM);
    auto d=dc_obj(dc);if(!d){SetLastError(ERROR_INVALID_HANDLE);return kClrInvalid;}
    return d->bkColor;
}
inline COLORREF WINAPI set_text_color(HDC dc,COLORREF color) {
    std::lock_guard<std::recursive_mutex> l(objectsM);
    auto d=dc_obj(dc);if(!d){SetLastError(ERROR_INVALID_HANDLE);return kClrInvalid;}
    if(color==kClrInvalid){SetLastError(ERROR_INVALID_PARAMETER);return kClrInvalid;}
    COLORREF old=d->textColor;d->textColor=color;return old;
}
inline COLORREF WINAPI get_text_color(HDC dc) {
    std::lock_guard<std::recursive_mutex> l(objectsM);
    auto d=dc_obj(dc);if(!d){SetLastError(ERROR_INVALID_HANDLE);return kClrInvalid;}
    return d->textColor;
}
inline UINT WINAPI set_text_align(HDC dc,UINT align) {
    std::lock_guard<std::recursive_mutex> l(objectsM);
    auto d=dc_obj(dc);if(!d){SetLastError(ERROR_INVALID_HANDLE);return kGdiError;}
    UINT old=d->textAlign;d->textAlign=align;return old;
}
inline UINT WINAPI get_text_align(HDC dc) {
    std::lock_guard<std::recursive_mutex> l(objectsM);
    auto d=dc_obj(dc);if(!d){SetLastError(ERROR_INVALID_HANDLE);return kGdiError;}
    return d->textAlign;
}
// Wine checks the mode range (1..4) before looking up the DC: an out-of-range
// mode returns 0 with ERROR_INVALID_PARAMETER, and an unknown DC with a valid
// mode returns 0 with last error untouched. Returns the previous mode.
inline int WINAPI set_stretch_blt_mode(HDC dc,int mode) {
    if(mode<kBlackOnWhite||mode>kMaxStretchMode){SetLastError(ERROR_INVALID_PARAMETER);return 0;}
    std::lock_guard<std::recursive_mutex> l(objectsM);
    auto d=dc_obj(dc);if(!d)return 0;
    int old=d->stretchMode;d->stretchMode=mode;return old;
}
// The mode is state only: drawing in this registry stays in device units (MM_TEXT), as no
// window/viewport transform is modeled. Returns the previous mode; 0 on a bad DC (ERROR_INVALID_HANDLE)
// or mode (Wine leaves the last error untouched for that).
inline int WINAPI set_map_mode(HDC dc,int mode) {
    std::lock_guard<std::recursive_mutex> l(objectsM);
    auto d=dc_obj(dc);if(!d){SetLastError(ERROR_INVALID_HANDLE);return 0;}
    if(mode<kMmText||mode>kMmAnisotropic)return 0;
    int old=d->mapMode;d->mapMode=mode;return old;
}
inline int WINAPI get_map_mode(HDC dc) {
    std::lock_guard<std::recursive_mutex> l(objectsM);
    auto d=dc_obj(dc);if(!d){SetLastError(ERROR_INVALID_HANDLE);return 0;}
    return d->mapMode;
}
// MoveToEx sets the current position (state only: nothing here draws from it, as LineTo is not
// routed) and, on success, stores the previous one in *old. An unknown DC fails with
// ERROR_INVALID_HANDLE and leaves *old untouched.
inline BOOL WINAPI move_to_ex(HDC dc,int x,int y,POINT* old) {
    std::lock_guard<std::recursive_mutex> l(objectsM);
    auto d=dc_obj(dc);if(!d){SetLastError(ERROR_INVALID_HANDLE);return FALSE;}
    if(old){old->x=d->curX;old->y=d->curY;}
    d->curX=x;d->curY=y;return TRUE;
}
inline BOOL WINAPI delete_object(HGDIOBJ h) {
    std::lock_guard<std::recursive_mutex> l(objectsM);
    auto o=any(h);if(!o||o->kind==Kind::MemoryDc||o->kind==Kind::DisplayDc){SetLastError(ERROR_INVALID_HANDLE);return FALSE;}
    if(o->stock)return TRUE;          // stock objects: deleting them is a successful no-op
    if(o->selections)return FALSE;   // still selected into a DC (Windows refuses as well)
    objects.erase(h);return TRUE;
}
inline Object* dc_bitmap(HDC dc){auto d=find(dc,Kind::MemoryDc);return d?d->selectedBitmap:nullptr;}
inline COLORREF WINAPI set_pixel(HDC dc,int x,int y,COLORREF c) {
    std::lock_guard<std::recursive_mutex> l(objectsM);
    auto b=dc_bitmap(dc);if(!b||x<0||y<0||x>=b->width||y>=b->height)return COLORREF(-1);
    int row=b->topDown?y:b->height-1-y;
    ((DWORD*)(b->bits+size_t(row)*b->stride))[x]=(GetRValue(c)<<16)|(GetGValue(c)<<8)|GetBValue(c);
    return c;
}
// Reads back what set_pixel stores (BGRX dword, rows by the bitmap's orientation).
// A DC without a bitmap surface, or a point outside it, is CLR_INVALID with last
// error untouched (as Wine).
inline COLORREF WINAPI get_pixel(HDC dc,int x,int y) {
    std::lock_guard<std::recursive_mutex> l(objectsM);
    auto b=dc_bitmap(dc);if(!b||x<0||y<0||x>=b->width||y>=b->height)return kClrInvalid;
    int row=b->topDown?y:b->height-1-y;
    const DWORD v=((const DWORD*)(b->bits+size_t(row)*b->stride))[x];
    return RGB((v>>16)&0xff,(v>>8)&0xff,v&0xff);
}
// SRCCOPY between memory DCs. A window DC has no surface in this backend.
inline BOOL WINAPI bit_blt(HDC dst,int x,int y,int w,int h,HDC src,int sx,int sy,DWORD rop) {
    std::lock_guard<std::recursive_mutex> l(objectsM);
    auto d=dc_bitmap(dst),s=dc_bitmap(src);
    if(!d||!s||rop!=SRCCOPY){SetLastError(ERROR_NOT_SUPPORTED);return FALSE;}
    for(int j=0;j<h;++j)for(int i=0;i<w;++i) {
        int dx=x+i,dy=y+j,px=sx+i,py=sy+j;
        if(dx<0||dy<0||dx>=d->width||dy>=d->height||px<0||py<0||px>=s->width||py>=s->height)continue;
        int dr=d->topDown?dy:d->height-1-dy,sr=s->topDown?py:s->height-1-py;
        ((DWORD*)(d->bits+size_t(dr)*d->stride))[dx]=((const DWORD*)(s->bits+size_t(sr)*s->stride))[px];
    }
    return TRUE;
}
// SRCCOPY between memory DCs, scaled by nearest neighbour (what a 1:1 blit
// between equal sizes degenerates to). Mesa's dzn WSI imports it for its
// software swap-chain path; a window DC has no surface here, as with BitBlt.
inline BOOL WINAPI stretch_blt(HDC dst,int x,int y,int w,int h,HDC src,int sx,int sy,int sw,int sh,DWORD rop) {
    std::lock_guard<std::recursive_mutex> l(objectsM);
    auto d=dc_bitmap(dst),s=dc_bitmap(src);
    if(!d||!s||rop!=SRCCOPY||w<=0||h<=0||sw<=0||sh<=0){SetLastError(ERROR_NOT_SUPPORTED);return FALSE;}
    for(int j=0;j<h;++j)for(int i=0;i<w;++i) {
        int dx=x+i,dy=y+j,px=sx+i*sw/w,py=sy+j*sh/h;
        if(dx<0||dy<0||dx>=d->width||dy>=d->height||px<0||py<0||px>=s->width||py>=s->height)continue;
        int dr=d->topDown?dy:d->height-1-dy,sr=s->topDown?py:s->height-1-py;
        ((DWORD*)(d->bits+size_t(dr)*d->stride))[dx]=((const DWORD*)(s->bits+size_t(sr)*s->stride))[px];
    }
    return TRUE;
}

inline DWORD color_to_bgra(COLORREF c){return (DWORD(GetRValue(c))<<16)|(DWORD(GetGValue(c))<<8)|DWORD(GetBValue(c));}
inline void draw_pixel(Object* b,int x,int y,DWORD bgra) {
    if(!b||!b->bits||b->bpp!=32||x<0||y<0||x>=b->width||y>=b->height)return;
    int row=b->topDown?y:b->height-1-y;
    ((DWORD*)(b->bits+size_t(row)*b->stride))[x]=bgra;
}
inline void draw_line(Object* b,int x0,int y0,int x1,int y1,DWORD bgra) {
    auto in_bounds=[b](int x,int y){return x>=0&&y>=0&&x<b->width&&y<b->height;};
    if(!in_bounds(x0,y0)||!in_bounds(x1,y1)) {
        double t0=0.0,t1=1.0;
        const double dx=double(x1)-double(x0),dy=double(y1)-double(y0);
        auto clip=[&](double p,double q)->bool {
            if(p==0.0)return q>=0.0;
            const double r=q/p;
            if(p<0.0){if(r>t1)return false;if(r>t0)t0=r;}
            else{if(r<t0)return false;if(r<t1)t1=r;}
            return true;
        };
        if(!clip(-dx,double(x0))||!clip(dx,double(b->width-1)-double(x0))||
           !clip(-dy,double(y0))||!clip(dy,double(b->height-1)-double(y0)))return;
        const double ox=double(x0),oy=double(y0);
        x0=std::clamp(int(std::llround(ox+t0*dx)),0,b->width-1);
        y0=std::clamp(int(std::llround(oy+t0*dy)),0,b->height-1);
        x1=std::clamp(int(std::llround(ox+t1*dx)),0,b->width-1);
        y1=std::clamp(int(std::llround(oy+t1*dy)),0,b->height-1);
    }
    int64_t cx=x0,cy=y0,tx=x1,ty=y1;
    const int64_t dx=cx<tx?tx-cx:cx-tx,dy=-(cy<ty?ty-cy:cy-ty);
    const int64_t sx=cx<tx?1:-1,sy=cy<ty?1:-1;
    int64_t err=dx+dy;
    for(;;) {
        draw_pixel(b,int(cx),int(cy),bgra);
        if(cx==tx&&cy==ty)break;
        const int64_t e2=2*err;
        if(e2>=dy){err+=dy;cx+=sx;}
        if(e2<=dx){err+=dx;cy+=sy;}
    }
}
inline BOOL WINAPI rectangle(HDC dc,int left,int top,int right,int bottom) {
    std::lock_guard<std::recursive_mutex> l(objectsM);
    auto o=any(dc);if(!dc||(o&&o->kind!=Kind::MemoryDc&&o->kind!=Kind::DisplayDc)){SetLastError(ERROR_INVALID_HANDLE);return FALSE;}
    auto d=find(dc,Kind::MemoryDc);auto b=d?d->selectedBitmap:nullptr;
    if(!b){SetLastError(ERROR_NOT_SUPPORTED);return FALSE;}
    const int64_t lx=std::min<int64_t>(left,right),rx=std::max<int64_t>(left,right);
    const int64_t ty=std::min<int64_t>(top,bottom),by=std::max<int64_t>(top,bottom);
    if(lx==rx||ty==by)return TRUE;
    auto pen=any(d->selectedPen),brush=any(d->selectedBrush);
    const bool draw_pen=pen&&pen->kind==Kind::Pen&&!pen->hollow;
    const bool fill_brush=brush&&brush->kind==Kind::Brush&&!brush->hollow;
    if(fill_brush) {
        const DWORD fill=color_to_bgra(brush->color);
        const int64_t inset=draw_pen?1:0;
        const int64_t fx0=std::max<int64_t>(0,lx+inset),fx1=std::min<int64_t>(b->width,rx-inset);
        const int64_t fy0=std::max<int64_t>(0,ty+inset),fy1=std::min<int64_t>(b->height,by-inset);
        for(int64_t py=fy0;py<fy1;++py)for(int64_t px=fx0;px<fx1;++px)draw_pixel(b,int(px),int(py),fill);
    }
    if(draw_pen) {
        const DWORD edge=color_to_bgra(pen->color);
        const int64_t ex0=std::max<int64_t>(0,lx),ex1=std::min<int64_t>(b->width,rx);
        const int64_t ey0=std::max<int64_t>(0,ty),ey1=std::min<int64_t>(b->height,by);
        if(ex0<ex1) {
            if(ty>=0&&ty<b->height)for(int64_t px=ex0;px<ex1;++px)draw_pixel(b,int(px),int(ty),edge);
            if(by-1>ty&&by-1>=0&&by-1<b->height)for(int64_t px=ex0;px<ex1;++px)draw_pixel(b,int(px),int(by-1),edge);
        }
        if(ey0<ey1) {
            if(lx>=0&&lx<b->width)for(int64_t py=ey0;py<ey1;++py)draw_pixel(b,int(lx),int(py),edge);
            if(rx-1>lx&&rx-1>=0&&rx-1<b->width)for(int64_t py=ey0;py<ey1;++py)draw_pixel(b,int(rx-1),int(py),edge);
        }
    }
    return TRUE;
}
inline BOOL WINAPI polyline(HDC dc,const POINT* pts,int count) {
    std::lock_guard<std::recursive_mutex> l(objectsM);
    auto o=any(dc);if(!dc||(o&&o->kind!=Kind::MemoryDc&&o->kind!=Kind::DisplayDc)){SetLastError(ERROR_INVALID_HANDLE);return FALSE;}
    if(count<2||!pts){SetLastError(ERROR_INVALID_PARAMETER);return FALSE;}
    auto d=find(dc,Kind::MemoryDc);auto b=d?d->selectedBitmap:nullptr;
    if(!b){SetLastError(ERROR_NOT_SUPPORTED);return FALSE;}
    auto pen=any(d->selectedPen);
    if(pen&&pen->kind==Kind::Pen&&!pen->hollow) {
        const DWORD edge=color_to_bgra(pen->color);
        for(int i=0;i+1<count;++i)draw_line(b,pts[i].x,pts[i].y,pts[i+1].x,pts[i+1].y,edge);
    }
    return TRUE;
}
inline BOOL WINAPI text_out_w(HDC dc,int,int,LPCWSTR text,int count) {
    std::lock_guard<std::recursive_mutex> l(objectsM);
    auto o=any(dc);if(!dc||(o&&o->kind!=Kind::MemoryDc&&o->kind!=Kind::DisplayDc)){SetLastError(ERROR_INVALID_HANDLE);return FALSE;}
    if(count<0||(count>0&&!text)){SetLastError(ERROR_INVALID_PARAMETER);return FALSE;}
    if(!dc_bitmap(dc)){SetLastError(ERROR_NOT_SUPPORTED);return FALSE;}
    return TRUE;
}

// No font rasterizer exists, so ExtTextOutW draws no glyphs (as TextOutW). ETO_OPAQUE
// fills lprect with the DC's background colour, clipped to the bitmap, as Windows does.
inline BOOL WINAPI ext_text_out_w(HDC dc,int,int,UINT options,const RECT* rect,LPCWSTR text,UINT count,const INT*) {
    std::lock_guard<std::recursive_mutex> l(objectsM);
    auto o=any(dc);if(!dc||(o&&o->kind!=Kind::MemoryDc&&o->kind!=Kind::DisplayDc)){SetLastError(ERROR_INVALID_HANDLE);return FALSE;}
    if(count>0&&!text){SetLastError(ERROR_INVALID_PARAMETER);return FALSE;}
    auto d=find(dc,Kind::MemoryDc);auto b=d?d->selectedBitmap:nullptr;
    if(!b){SetLastError(ERROR_NOT_SUPPORTED);return FALSE;}
    if((options&kEtoOpaque)&&rect) {
        const DWORD fill=color_to_bgra(d->bkColor);
        const int64_t fx0=std::max<int64_t>(0,rect->left),fx1=std::min<int64_t>(b->width,rect->right);
        const int64_t fy0=std::max<int64_t>(0,rect->top),fy1=std::min<int64_t>(b->height,rect->bottom);
        for(int64_t py=fy0;py<fy1;++py)for(int64_t px=fx0;px<fx1;++px)draw_pixel(b,int(px),int(py),fill);
    }
    return TRUE;
}

// ---- Palettes. CreatePalette is not routed, so no palette can be created by a guest and
// every handle is an unknown palette. A DC has no palette until SelectPalette chooses one
// (GetStockObject(DEFAULT_PALETTE) is NULL here). With no device palette, RealizePalette maps 0 entries.
inline HPALETTE WINAPI select_palette(HDC dc,HPALETTE pal,BOOL) {
    std::lock_guard<std::recursive_mutex> l(objectsM);
    auto d=dc_obj(dc);if(!d){SetLastError(ERROR_INVALID_HANDLE);return nullptr;}
    if(!find((HGDIOBJ)pal,Kind::Palette)){SetLastError(ERROR_INVALID_HANDLE);return nullptr;}
    auto old=d->selectedPalette;d->selectedPalette=pal;return old;
}
inline UINT WINAPI realize_palette(HDC dc) {
    std::lock_guard<std::recursive_mutex> l(objectsM);
    if(!dc_obj(dc)){SetLastError(ERROR_INVALID_HANDLE);return kGdiError;}
    return 0;
}

// The UWP SDK hides DIBSECTION and LOGPEN: their documented Win64 layouts
struct DibSection { BITMAP dsBm; BITMAPINFOHEADER dsBmih; DWORD dsBitfields[3]; HANDLE dshSection; DWORD dsOffset; };
static_assert(sizeof(DibSection)==104,"DIBSECTION layout");
struct LogPen { UINT lopnStyle; POINT lopnWidth; COLORREF lopnColor; };
static_assert(sizeof(LogPen)==16,"LOGPEN layout");
// ---- GetObject: BITMAP (or DIBSECTION for sections), LOGBRUSH, LOGPEN, LOGFONT
// Unknown handles return 0 without touching the output (Wine win32u).
inline int get_object(HGDIOBJ h,int size,void* out,bool wide) {
    std::lock_guard<std::recursive_mutex> l(objectsM);
    auto o=any(h);if(!o)return 0;
    switch(o->kind) {
    case Kind::Bitmap: {
        BITMAP bm{0,o->width,o->height,o->stride,1,WORD(o->bpp),o->section?o->bits:nullptr};
        if(o->section&&size>=int(sizeof(DibSection))) {
            if(!out)return sizeof(DibSection);
            DibSection ds{};ds.dsBm=bm;auto& hd=ds.dsBmih;hd.biSize=sizeof hd;hd.biWidth=o->width;
            hd.biHeight=o->topDown?-o->height:o->height;hd.biPlanes=1;hd.biBitCount=32;hd.biCompression=BI_RGB;
            hd.biSizeImage=DWORD(o->stride*o->height);memcpy(out,&ds,sizeof ds);return sizeof ds;
        }
        if(!out)return sizeof bm;
        if(size<int(sizeof bm))return 0;
        memcpy(out,&bm,sizeof bm);return sizeof bm;
    }
    case Kind::Brush: {
        LOGBRUSH lb{BS_SOLID,o->color,0};
        if(!out)return sizeof lb;
        if(size<int(sizeof lb))return 0;
        memcpy(out,&lb,sizeof lb);return sizeof lb;
    }
    case Kind::Pen: {
        LogPen lp{o->penStyle,{o->penWidth,0},o->color};
        if(!out)return sizeof lp;
        if(size<int(sizeof lp))return 0;
        memcpy(out,&lp,sizeof lp);return sizeof lp;
    }
    case Kind::Font: {
        // A font may be read partially (a prefix of LOGFONT), but never with a
        // non-positive size.
        if(out&&size<=0)return 0;
        if(wide){int n=std::min(size,int(sizeof(LOGFONTW)));if(!out)return sizeof(LOGFONTW);memcpy(out,&o->font,size_t(n));return n;}
        LOGFONTA a{};memcpy(&a,&o->font,offsetof(LOGFONTA,lfFaceName));
        const size_t wlen=wcsnlen(o->font.lfFaceName,LF_FACESIZE-1);
        for(size_t k=wlen;k>0;--k) {
            if(k<wlen&&o->font.lfFaceName[k-1]>=0xD800&&o->font.lfFaceName[k-1]<=0xDBFF&&
               o->font.lfFaceName[k]>=0xDC00&&o->font.lfFaceName[k]<=0xDFFF) continue;
            int n=WideCharToMultiByte(CP_ACP,0,o->font.lfFaceName,int(k),a.lfFaceName,LF_FACESIZE-1,nullptr,nullptr);
            if(n>0){a.lfFaceName[n]='\0';break;}
        }
        int n=std::min(size,int(sizeof a));if(!out)return sizeof a;memcpy(out,&a,size_t(n));return n;
    }
    default: return 0;
    }
}
inline int WINAPI get_object_a(HGDIOBJ h,int size,void* out){return get_object(h,size,out,false);}
inline int WINAPI get_object_w(HGDIOBJ h,int size,void* out){return get_object(h,size,out,true);}

// ---- Brushes, pens, fonts (no rasterizer: text measurement is refused)
inline HBRUSH WINAPI create_solid_brush(COLORREF c) {
    std::lock_guard<std::recursive_mutex> l(objectsM);
    auto o=std::make_unique<Object>();o->kind=Kind::Brush;o->color=c;return (HBRUSH)add(std::move(o));
}
inline HPEN WINAPI create_pen(int style,int width,COLORREF color) {
    std::lock_guard<std::recursive_mutex> l(objectsM);
    auto o=std::make_unique<Object>();o->kind=Kind::Pen;
    if(style<kPsSolid||style>kPsInsideFrame)style=kPsSolid;
    if(style==kPsNull){o->penStyle=kPsNull;o->penWidth=0;o->color=0;o->hollow=true;}
    else{
        const int64_t abs_w=width<0?-int64_t(width):int64_t(width);
        o->penStyle=UINT(style);o->penWidth=abs_w>INT_MAX?INT_MAX:int(abs_w);o->color=color;
    }
    return (HPEN)add(std::move(o));
}
inline HFONT WINAPI create_font_indirect_w(const LOGFONTW* f) {
    if(!f){SetLastError(ERROR_INVALID_PARAMETER);return nullptr;}
    std::lock_guard<std::recursive_mutex> l(objectsM);
    auto o=std::make_unique<Object>();o->kind=Kind::Font;o->font=*f;
    o->font.lfFaceName[LF_FACESIZE-1]=L'\0';
    return (HFONT)add(std::move(o));
}
inline HFONT WINAPI create_font_indirect_a(const LOGFONTA* f) {
    if(!f){SetLastError(ERROR_INVALID_PARAMETER);return nullptr;}
    static_assert(offsetof(LOGFONTA,lfFaceName)==offsetof(LOGFONTW,lfFaceName),"LOGFONT prefix layout");
    LOGFONTW w{};
    memcpy(&w,f,offsetof(LOGFONTA,lfFaceName));
    const size_t len=strnlen(f->lfFaceName,LF_FACESIZE);
    if(len>0) {
        wchar_t tmp[LF_FACESIZE+1]{};
        int n=MultiByteToWideChar(CP_ACP,0,f->lfFaceName,int(len),tmp,LF_FACESIZE);
        if(n>0) {
            int copy=std::min(n,LF_FACESIZE-1);
            if(n>copy&&copy>0&&tmp[copy-1]>=0xD800&&tmp[copy-1]<=0xDBFF)--copy;
            memcpy(w.lfFaceName,tmp,size_t(copy)*sizeof(wchar_t));
            w.lfFaceName[copy]=L'\0';
        }
    }
    w.lfFaceName[LF_FACESIZE-1]=L'\0';
    return create_font_indirect_w(&w);
}
// Stock objects (Wine win32u/gdiobj.c stock table): the brushes, pens, and
// fonts, as registry objects created once and never deleted. The default
// palette has no object kind here and returns NULL.
inline HGDIOBJ WINAPI get_stock_object(int index) {
    static const COLORREF brushes[]={RGB(255,255,255),RGB(192,192,192),RGB(128,128,128),RGB(64,64,64),RGB(0,0,0)};
    static HGDIOBJ table[20]={};
    std::lock_guard<std::recursive_mutex> l(objectsM);
    if(index<0||index>=20)return nullptr;
    if(table[index])return table[index];
    // A DC's default brush, pen and font are these stock objects (WHITE_BRUSH, BLACK_PEN, SYSTEM_FONT)
    if(index==0)return table[index]=(HGDIOBJ)stock(Kind::Brush);
    if(index==7)return table[index]=(HGDIOBJ)stock(Kind::Pen);
    if(index==13)return table[index]=(HGDIOBJ)stock(Kind::Font);
    auto o=std::make_unique<Object>();o->stock=true;
    if(index<=4){o->kind=Kind::Brush;o->color=brushes[index];}
    else if(index==5||index==18){o->kind=Kind::Brush;o->color=index==18?RGB(255,255,255):0;o->hollow=index==5;} // NULL_BRUSH, DC_BRUSH
    else if(index==6||index==8||index==19){ // WHITE_PEN, NULL_PEN, DC_PEN
        o->kind=Kind::Pen;o->penStyle=index==8?kPsNull:kPsSolid;o->penWidth=0;
        o->color=index==6?RGB(255,255,255):RGB(0,0,0);o->hollow=index==8;
    }
    else if((index>=10&&index<=14)||index==16||index==17){ // OEM/ANSI fixed/var, system, device default, system fixed, default GUI
        o->kind=Kind::Font;o->font.lfHeight=index==17?-11:16;o->font.lfWeight=index==12||index==16?700:400;
        o->font.lfCharSet=index==10?255:0;o->font.lfPitchAndFamily=(index==10||index==11||index==16)?1:2;
        wcscpy_s(o->font.lfFaceName,index==17?L"MS Shell Dlg":index==12||index==13?L"System":L"");
    } else return nullptr;
    return table[index]=add(std::move(o));
}
inline HFONT WINAPI create_font_a(int h,int w,int esc,int ori,int weight,DWORD italic,DWORD underline,DWORD strike,DWORD charset,DWORD outPrec,DWORD clipPrec,DWORD quality,DWORD pitch,LPCSTR face) {
    LOGFONTA f{};
    f.lfHeight=h; f.lfWidth=w; f.lfEscapement=esc; f.lfOrientation=ori; f.lfWeight=weight;
    f.lfItalic=BYTE(italic); f.lfUnderline=BYTE(underline); f.lfStrikeOut=BYTE(strike);
    f.lfCharSet=BYTE(charset); f.lfOutPrecision=BYTE(outPrec); f.lfClipPrecision=BYTE(clipPrec);
    f.lfQuality=BYTE(quality); f.lfPitchAndFamily=BYTE(pitch);
    if(face) { size_t n=strnlen(face,LF_FACESIZE-1); memcpy(f.lfFaceName,face,n); f.lfFaceName[n]='\0'; }
    return create_font_indirect_a(&f);
}
// CreateFontW: the 14 CreateFont arguments with a wide face name (LOGFONTW copy, as CreateFontA).
inline HFONT WINAPI create_font_w(int h,int w,int esc,int ori,int weight,DWORD italic,DWORD underline,DWORD strike,DWORD charset,DWORD outPrec,DWORD clipPrec,DWORD quality,DWORD pitch,LPCWSTR face) {
    LOGFONTW f{};
    f.lfHeight=h; f.lfWidth=w; f.lfEscapement=esc; f.lfOrientation=ori; f.lfWeight=weight;
    f.lfItalic=BYTE(italic); f.lfUnderline=BYTE(underline); f.lfStrikeOut=BYTE(strike);
    f.lfCharSet=BYTE(charset); f.lfOutPrecision=BYTE(outPrec); f.lfClipPrecision=BYTE(clipPrec);
    f.lfQuality=BYTE(quality); f.lfPitchAndFamily=BYTE(pitch);
    if(face) { size_t n=wcsnlen(face,LF_FACESIZE-1); memcpy(f.lfFaceName,face,n*sizeof(wchar_t)); f.lfFaceName[n]=L'\0'; }
    return create_font_indirect_w(&f);
}
inline BOOL WINAPI get_text_metrics_a(HDC,void*){SetLastError(ERROR_NOT_SUPPORTED);return FALSE;}
inline BOOL WINAPI get_text_metrics_w(HDC,void*){SetLastError(ERROR_NOT_SUPPORTED);return FALSE;}
inline BOOL WINAPI get_text_extent_point_32a(HDC,LPCSTR,int,SIZE*){SetLastError(ERROR_NOT_SUPPORTED);return FALSE;}
inline BOOL WINAPI get_text_extent_point_32w(HDC,LPCWSTR,int,SIZE*){SetLastError(ERROR_NOT_SUPPORTED);return FALSE;}   // no font rasterizer, as the A call
// GetCharABCWidthsW needs glyph metrics, and no font data exists here, so nothing is invented:
// a non-DC is ERROR_INVALID_HANDLE, a null buffer or first>last ERROR_INVALID_PARAMETER, any
// other call ERROR_NOT_SUPPORTED, and the ABC array is never written. ABC is hidden by the UWP SDK.
inline BOOL WINAPI get_char_abc_widths_w(HDC dc,UINT first,UINT last,void* abc){
    std::lock_guard<std::recursive_mutex> l(objectsM);
    auto o=any(dc);if(!dc||(o&&o->kind!=Kind::MemoryDc&&o->kind!=Kind::DisplayDc)){SetLastError(ERROR_INVALID_HANDLE);return FALSE;}
    if(!abc||first>last){SetLastError(ERROR_INVALID_PARAMETER);return FALSE;}
    SetLastError(ERROR_NOT_SUPPORTED);return FALSE;
}
// AddFontMemResourceEx installs fonts from a memory image for the process. Wine 10 refuses a
// null image, zero size or null count with ERROR_INVALID_PARAMETER; no font loader exists here, so
// any other request installs nothing: NULL with ERROR_NOT_SUPPORTED, *count untouched, image unread.
inline HANDLE WINAPI add_font_mem_resource_ex(void* image,DWORD size,void*,DWORD* count){
    if(!image||!size||!count){SetLastError(ERROR_INVALID_PARAMETER);return nullptr;}
    SetLastError(ERROR_NOT_SUPPORTED);return nullptr;
}

// ---- Escapes and glyph queries. There is no printer or font driver, so no
// escape is supported and no glyph data can be produced; nothing is faked.
// A DC is a registry DC or an unknown non-null handle (a user32 window DC this
// registry cannot classify); null and other registry objects are not DCs.
// GLYPHMETRICS and MAT2 are taken as void* (hidden by the UWP SDK).
inline bool is_dc_handle(HDC dc){if(!dc)return false;auto o=any(dc);return !o||o->kind==Kind::MemoryDc||o->kind==Kind::DisplayDc;}
// Wine win32u: a DC without an escape driver returns 0 and leaves last error
// alone, QUERYESCSUPPORT included (0 means unsupported). Outputs are untouched.
inline int WINAPI ext_escape(HDC dc,int,int,LPCSTR,int,LPSTR){
    std::lock_guard<std::recursive_mutex> l(objectsM);
    if(!is_dc_handle(dc))SetLastError(ERROR_INVALID_HANDLE);
    return 0;
}
// Wine: an invalid DC or negative count is GDI_ERROR with last error untouched,
// and count 0 converts nothing. Wine dereferences null buffers, this does not.
inline DWORD WINAPI get_glyph_indices_w(HDC dc,LPCWSTR text,int count,LPWORD out,DWORD){
    std::lock_guard<std::recursive_mutex> l(objectsM);
    if(!is_dc_handle(dc)||count<0)return kGdiError;
    if(count==0)return 0;
    if(!text||!out){SetLastError(ERROR_INVALID_PARAMETER);return kGdiError;}
    SetLastError(ERROR_NOT_SUPPORTED);return kGdiError;
}
// Wine: an invalid DC, a null MAT2 or an unknown format is GDI_ERROR with last
// error untouched; only the A call, without GGO_GLYPH_INDEX, reports an invalid
// DC as ERROR_INVALID_HANDLE (its charset lookup). Wine tolerates a null
// GLYPHMETRICS; this rejects it. No outline or bitmap is ever written.
inline DWORD glyph_outline(HDC dc,UINT format,void* metrics,const void* mat,bool ansi){
    std::lock_guard<std::recursive_mutex> l(objectsM);
    if(!mat)return kGdiError;
    if(!is_dc_handle(dc)){if(ansi&&!(format&kGgoGlyphIndex))SetLastError(ERROR_INVALID_HANDLE);return kGdiError;}
    if((format&~(kGgoGlyphIndex|kGgoUnhinted))>6)return kGdiError;
    if(!metrics){SetLastError(ERROR_INVALID_PARAMETER);return kGdiError;}
    SetLastError(ERROR_NOT_SUPPORTED);return kGdiError;
}
inline DWORD WINAPI get_glyph_outline_a(HDC dc,UINT,UINT format,void* metrics,DWORD,void*,const void* mat){return glyph_outline(dc,format,metrics,mat,true);}
inline DWORD WINAPI get_glyph_outline_w(HDC dc,UINT,UINT format,void* metrics,DWORD,void*,const void* mat){return glyph_outline(dc,format,metrics,mat,false);}

// ---- Regions as lists of disjoint rectangles: COPY, AND, OR and DIFF are
// exact on rectangle sets (as SetWindowRgn callers build them); XOR is refused.
inline bool empty(const RECT& r){return r.left>=r.right||r.top>=r.bottom;}
inline HRGN WINAPI create_rect_rgn(int l,int t,int r,int b) {
    std::lock_guard<std::recursive_mutex> lk(objectsM);
    auto o=std::make_unique<Object>();o->kind=Kind::Region;
    RECT rc{std::min(l,r),std::min(t,b),std::max(l,r),std::max(t,b)};if(!empty(rc))o->rects.push_back(rc);
    return (HRGN)add(std::move(o));
}
inline HRGN WINAPI create_round_rect_rgn(int left,int top,int right,int bottom,int ellipse_w,int ellipse_h) {
    if(left>right)std::swap(left,right);
    if(top>bottom)std::swap(top,bottom);
    if(left==right||top==bottom)return create_rect_rgn(0,0,0,0);
    // Win32 / Wine win32u: interior excludes the outer right/bottom edge by 1
    --right;--bottom;
    if(left>=right||top>=bottom)return create_rect_rgn(0,0,0,0);
    const int64_t abs_w=ellipse_w<0?-int64_t(ellipse_w):int64_t(ellipse_w);
    const int64_t abs_h=ellipse_h<0?-int64_t(ellipse_h):int64_t(ellipse_h);
    const int64_t ew64=std::min(int64_t(right)-left,abs_w);
    const int64_t eh64=std::min(int64_t(bottom)-top,abs_h);
    constexpr int64_t kMaxRoundDim=16384;
    if(ew64<2||eh64<2||ew64>kMaxRoundDim||eh64>kMaxRoundDim)return create_rect_rgn(left,top,right,bottom);

    const int ew=int(ew64),eh=int(eh64);
    const int a=ew-1,b=eh-1;
    const int64_t asq=8LL*a*a,bsq=8LL*b*b;
    int64_t dx=4LL*b*b*(1-a),dy=4LL*a*a*(1+(b%2)),err=dx+dy+int64_t(a)*a*(b%2);
    struct Run { int y0,y1,inset; };
    std::vector<Run> runs;
    auto add_row=[&](int ry,int inset) {
        if(!runs.empty()&&runs.back().inset==inset&&runs.back().y1==ry)runs.back().y1=ry+1;
        else runs.push_back({ry,ry+1,inset});
    };
    int x=0,y=eh/2;
    add_row(y,0);
    while(x<=ew/2) {
        const int64_t e2=2*err;
        if(e2>=dx){++x;dx+=bsq;err+=dx;}
        if(e2<=dy) {
            if(y+1<eh){++y;dy+=asq;err+=dy;add_row(y,std::min(x,ew/2));}
            else break;
        }
    }
    if(y+1<eh) {
        const int inset=std::min(x,ew/2);
        if(!runs.empty()&&runs.back().inset==inset&&runs.back().y1==y+1)runs.back().y1=eh;
        else runs.push_back({y+1,eh,inset});
    }

    std::lock_guard<std::recursive_mutex> lk(objectsM);
    auto o=std::make_unique<Object>();o->kind=Kind::Region;
    auto push_band=[&](int l,int t,int r,int bot) {
        RECT rc{l,t,r,bot};
        if(empty(rc))return;
        if(!o->rects.empty()&&o->rects.back().left==rc.left&&o->rects.back().right==rc.right&&o->rects.back().bottom==rc.top)
            o->rects.back().bottom=rc.bottom;
        else o->rects.push_back(rc);
    };
    const int mirror_lo=(eh+1)/2;
    for(auto it=runs.rbegin();it!=runs.rend();++it) {
        const int lo=std::max(it->y0,mirror_lo),hi=it->y1;
        if(lo<hi)push_band(left+it->inset,top+eh-hi,right-it->inset,top+eh-lo);
    }
    push_band(left,top+eh/2,right,bottom-eh+eh/2+1);
    const int bot_lo=eh/2+1;
    for(const auto& run:runs) {
        const int lo=std::max(run.y0,bot_lo),hi=run.y1;
        if(lo<hi)push_band(left+run.inset,bottom-eh+lo,right-run.inset,bottom-eh+hi);
    }
    return (HRGN)add(std::move(o));
}
inline BOOL WINAPI pt_in_region(HRGN hrgn,int x,int y) {
    std::lock_guard<std::recursive_mutex> l(objectsM);
    auto r=find(hrgn,Kind::Region);if(!r)return FALSE;
    for(const auto& rc:r->rects)if(x>=rc.left&&x<rc.right&&y>=rc.top&&y<rc.bottom)return TRUE;
    return FALSE;
}
// Subtract b from a, appending the up-to-four remaining pieces.
inline void subtract(const RECT& a,const RECT& b,std::vector<RECT>& out) {
    RECT i{std::max(a.left,b.left),std::max(a.top,b.top),std::min(a.right,b.right),std::min(a.bottom,b.bottom)};
    if(empty(i)){out.push_back(a);return;}
    if(a.top<i.top)out.push_back({a.left,a.top,a.right,i.top});
    if(i.bottom<a.bottom)out.push_back({a.left,i.bottom,a.right,a.bottom});
    if(a.left<i.left)out.push_back({a.left,i.top,i.left,i.bottom});
    if(i.right<a.right)out.push_back({i.right,i.top,a.right,i.bottom});
}
inline int WINAPI combine_rgn(HRGN dst,HRGN a,HRGN b,int mode) {
    std::lock_guard<std::recursive_mutex> l(objectsM);
    auto d=find(dst,Kind::Region),x=find(a,Kind::Region),y=mode==RGN_COPY?x:find(b,Kind::Region);
    if(!d||!x||!y){SetLastError(ERROR_INVALID_HANDLE);return ERROR;}
    std::vector<RECT> out;
    switch(mode) {
    case RGN_COPY:out=x->rects;break;
    case RGN_AND:for(auto& p:x->rects)for(auto& q:y->rects){RECT i{std::max(p.left,q.left),std::max(p.top,q.top),std::min(p.right,q.right),std::min(p.bottom,q.bottom)};if(!empty(i))out.push_back(i);}break;
    case RGN_OR:out=x->rects;for(auto& q:y->rects){std::vector<RECT> pieces{q};for(auto& p:x->rects){std::vector<RECT> next;for(auto& r:pieces)subtract(r,p,next);pieces.swap(next);}out.insert(out.end(),pieces.begin(),pieces.end());}break;
    case RGN_DIFF:out=x->rects;for(auto& q:y->rects){std::vector<RECT> next;for(auto& r:out)subtract(r,q,next);out.swap(next);}break;
    default:SetLastError(ERROR_NOT_SUPPORTED);return ERROR;   // RGN_XOR
    }
    d->rects=out;
    return out.empty()?NULLREGION:out.size()==1?SIMPLEREGION:COMPLEXREGION;
}

// ---- No colour-management profile here (pixel formats live in pixel_format.h).
// Mesa's software (GDI) winsys links StretchDIBits; the d3d12 path never calls it. There is no GDI surface to blit to.
inline int WINAPI stretch_dibits(HDC,int,int,int,int,int,int,int,int,const void*,const void*,UINT,DWORD){SetLastError(ERROR_NOT_SUPPORTED);return 0;}
inline BOOL WINAPI get_icm_profile_w(HDC,DWORD*,LPWSTR){SetLastError(ERROR_NOT_SUPPORTED);return FALSE;}
}
