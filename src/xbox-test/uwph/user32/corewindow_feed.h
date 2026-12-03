// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Keyboard and mouse from the launcher's CoreWindow into the guest's user32
// records (uwph-u32c.dll). The launcher resolves the record exports and calls
// this on its UI thread; nothing here touches native USER or a guest HWND
// outside the record DLL.
//
// Keys update the polling state (GetAsyncKeyState/GetKeyState/GetKeyboardState)
// and post WM_KEY*/WM_SYSKEY* to the guest window. WM_CHAR comes from the
// guest's own TranslateMessage, as on Windows, so characters are never posted
// twice. Mouse events move the record cursor and post button, move and wheel
// messages in client (buttons/move) or screen (wheel) coordinates.
// Not covered: raw input (WM_INPUT), relative mouse, touch and pen.
#include <windows.h>
#include <array>
#include <algorithm>
#include <cmath>

#ifndef RI_MOUSE_LEFT_BUTTON_DOWN
#define RI_MOUSE_LEFT_BUTTON_DOWN 0x0001
#define RI_MOUSE_LEFT_BUTTON_UP 0x0002
#define RI_MOUSE_RIGHT_BUTTON_DOWN 0x0004
#define RI_MOUSE_RIGHT_BUTTON_UP 0x0008
#define RI_MOUSE_MIDDLE_BUTTON_DOWN 0x0010
#define RI_MOUSE_MIDDLE_BUTTON_UP 0x0020
#define RI_MOUSE_BUTTON_4_DOWN 0x0040
#define RI_MOUSE_BUTTON_4_UP 0x0080
#define RI_MOUSE_BUTTON_5_DOWN 0x0100
#define RI_MOUSE_BUTTON_5_UP 0x0200
#define RI_MOUSE_WHEEL 0x0400
#define RI_MOUSE_HWHEEL 0x0800
#endif

namespace corewindow_input {

struct Exports {
    void (WINAPI* key)(int,BOOL)=nullptr;               // uwph_u32c_key_event
    BOOL (WINAPI* post)(HWND,UINT,WPARAM,LPARAM)=nullptr;
    HWND (WINAPI* focus)()=nullptr;
    HWND (WINAPI* foreground)()=nullptr;
    BOOL (WINAPI* is_window)(HWND)=nullptr;
    BOOL (WINAPI* client_rect)(HWND,RECT*)=nullptr;
    BOOL (WINAPI* to_screen)(HWND,POINT*)=nullptr;
    BOOL (WINAPI* to_client)(HWND,POINT*)=nullptr;
    BOOL (WINAPI* set_cursor)(int,int)=nullptr;
    BOOL (WINAPI* get_cursor)(POINT*)=nullptr;
    BOOL (WINAPI* raw_key)(HWND,UINT,UINT,BOOL,BOOL)=nullptr;      // optional: uwph_u32c_raw_key
    BOOL (WINAPI* raw_mouse)(HWND,LONG,LONG,USHORT,USHORT)=nullptr; // optional: uwph_u32c_raw_mouse
    bool complete() const {
        return key&&post&&focus&&foreground&&is_window&&client_rect&&to_screen&&to_client&&set_cursor&&get_cursor;
    }
};

// Xbox delivers controller and navigation input as virtual keys as well; the
// controller already reaches the guest through XInput/Windows.Gaming.Input.
// Keys synthesized by the shell carry no scan code; a physical keyboard
// always reports one.
inline bool controller_key(unsigned vk,unsigned scan) {
    return scan==0 || (vk>=0x88&&vk<=0x8F) || (vk>=0xC3&&vk<=0xDA);
}

enum : unsigned { Left=MK_LBUTTON, Right=MK_RBUTTON, Middle=MK_MBUTTON, X1=MK_XBUTTON1, X2=MK_XBUTTON2 };

struct Feed {
    Exports api;
    HWND fallback=nullptr;          // the window whose swap chain is on screen
    std::array<bool,256> down{};
    std::array<unsigned,256> scans{};
    std::array<bool,256> ext{};
    unsigned buttons=0;
    bool haveLastPos=false;
    POINT lastPos{};

    // Focus, then foreground, then the presenting window: games that never
    // call SetFocus/SetForegroundWindow still receive their input.
    HWND target() const {
        if(!api.complete())return nullptr;
        if(HWND h=api.focus())return h;
        if(HWND h=api.foreground())return h;
        return fallback&&api.is_window(fallback)?fallback:nullptr;
    }
    HWND mouse_target() const {
        if(!api.complete())return nullptr;
        if(fallback&&api.is_window(fallback))return fallback;
        return api.foreground();
    }

    void set(unsigned vk,bool pressed) {
        if(vk>=down.size()||down[vk]==pressed)return;
        down[vk]=pressed;api.key(int(vk),pressed);
    }

    // One key transition. Returns false when the key is not for the guest.
    bool key(unsigned vk,unsigned scan,bool extended,bool pressed,unsigned repeats=1) {
        if(!api.complete()||vk==0||vk>=down.size()||controller_key(vk,scan))return false;
        // CoreWindow reports generic modifiers; keep both sides as Windows does.
        unsigned side=vk;
        if(vk==VK_SHIFT)side=scan==0x36?VK_RSHIFT:VK_LSHIFT;
        else if(vk==VK_CONTROL)side=extended?VK_RCONTROL:VK_LCONTROL;
        else if(vk==VK_MENU)side=extended?VK_RMENU:VK_LMENU;
        unsigned generic=side;
        if(side==VK_LSHIFT||side==VK_RSHIFT)generic=VK_SHIFT;
        else if(side==VK_LCONTROL||side==VK_RCONTROL)generic=VK_CONTROL;
        else if(side==VK_LMENU||side==VK_RMENU)generic=VK_MENU;
        const bool wasDown=down[side];
        set(side,pressed);
        if(pressed){scans[side]=scan;ext[side]=extended;}
        if(generic==VK_SHIFT)set(VK_SHIFT,down[VK_LSHIFT]||down[VK_RSHIFT]);
        else if(generic==VK_CONTROL)set(VK_CONTROL,down[VK_LCONTROL]||down[VK_RCONTROL]);
        else if(generic==VK_MENU)set(VK_MENU,down[VK_LMENU]||down[VK_RMENU]);
        else if(pressed&&wasDown)api.key(int(side),TRUE); // auto-repeat still counts as a press
        HWND window=target();
        const bool noLegacy=api.raw_key&&api.raw_key(window?window:fallback,generic,scan,extended,pressed)!=FALSE;
        if(!window||noLegacy)return true;
        // Alt held (or F10) makes a system key, unless Ctrl is also held.
        const bool alt=down[VK_MENU];
        const bool system=(alt&&!down[VK_CONTROL])||generic==VK_F10||(generic==VK_MENU&&!down[VK_CONTROL]);
        UINT message=system?(pressed?WM_SYSKEYDOWN:WM_SYSKEYUP):(pressed?WM_KEYDOWN:WM_KEYUP);
        DWORD bits=std::clamp(repeats,1u,0xffffu)|((scan&0xffu)<<16);
        if(extended)bits|=1u<<24;
        if(alt&&system)bits|=1u<<29;
        if(wasDown||!pressed)bits|=1u<<30;
        if(!pressed)bits|=1u<<31;
        api.post(window,message,generic,LPARAM(bits));
        return true;
    }

    // Mouse position in CoreWindow DIPs plus the full button set (MK_* bits).
    bool pointer(double x,double y,double width,double height,unsigned pressed) {
        POINT client;HWND window;
        if(!place(x,y,width,height,client,window))return false;
        emit(window,client,pressed);
        return true;
    }

    // The same, from a screen position (SendInput): the record cursor moves
    // (ClipCursor applies) and the guest window gets the same messages.
    // rawDelta, when given, is the unclipped relative motion reported to raw
    // input instead of the client-position difference.
    bool pointer_screen(POINT screen,unsigned pressed,const POINT* rawDelta=nullptr) {
        if(!api.complete()||!api.set_cursor(screen.x,screen.y))return false;
        HWND window=mouse_target();
        POINT client{};
        if(!window||!api.get_cursor(&client)||!api.to_client(window,&client))return false;
        emit(window,client,pressed,rawDelta);
        return true;
    }

    // Wheel at the current cursor (SendInput), as wheel() does.
    bool wheel_here(int delta,bool horizontal) {
        HWND window=mouse_target();
        POINT screen{};
        if(!window||!api.get_cursor(&screen))return false;
        const SHORT clamped=SHORT(std::clamp(delta,-32768,32767));
        const USHORT rawFlags=horizontal?RI_MOUSE_HWHEEL:RI_MOUSE_WHEEL;
        const bool noLegacy=api.raw_mouse&&api.raw_mouse(window,0,0,rawFlags,USHORT(clamped))!=FALSE;
        if(!noLegacy) {
            WPARAM state=MAKEWPARAM(WORD(modifiers()|buttons),WORD(clamped));
            api.post(window,horizontal?WM_MOUSEHWHEEL:WM_MOUSEWHEEL,state,MAKELPARAM(screen.x,screen.y));
        }
        return true;
    }

    // Button transitions and the move, at a client position.
    void emit(HWND window,POINT client,unsigned pressed,const POINT* rawDelta=nullptr) {
        const unsigned flags[]={Left,Right,Middle,X1,X2};
        const int keys[]={VK_LBUTTON,VK_RBUTTON,VK_MBUTTON,VK_XBUTTON1,VK_XBUTTON2};
        const UINT downs[]={WM_LBUTTONDOWN,WM_RBUTTONDOWN,WM_MBUTTONDOWN,WM_XBUTTONDOWN,WM_XBUTTONDOWN};
        const UINT ups[]={WM_LBUTTONUP,WM_RBUTTONUP,WM_MBUTTONUP,WM_XBUTTONUP,WM_XBUTTONUP};
        const USHORT rawDowns[]={RI_MOUSE_LEFT_BUTTON_DOWN,RI_MOUSE_RIGHT_BUTTON_DOWN,RI_MOUSE_MIDDLE_BUTTON_DOWN,RI_MOUSE_BUTTON_4_DOWN,RI_MOUSE_BUTTON_5_DOWN};
        const USHORT rawUps[]={RI_MOUSE_LEFT_BUTTON_UP,RI_MOUSE_RIGHT_BUTTON_UP,RI_MOUSE_MIDDLE_BUTTON_UP,RI_MOUSE_BUTTON_4_UP,RI_MOUSE_BUTTON_5_UP};
        pressed&=Left|Right|Middle|X1|X2;
        const unsigned changed=buttons^pressed;
        const LONG dx=rawDelta?rawDelta->x:haveLastPos?(client.x-lastPos.x):0;
        const LONG dy=rawDelta?rawDelta->y:haveLastPos?(client.y-lastPos.y):0;
        lastPos=client;haveLastPos=true;
        USHORT rawFlags=0;
        for(unsigned i=0;i<5;++i) if(changed&flags[i]) {
            rawFlags|=(pressed&flags[i])?rawDowns[i]:rawUps[i];
        }
        const bool noLegacy=api.raw_mouse&&api.raw_mouse(window,dx,dy,rawFlags,0)!=FALSE;
        const LPARAM at=MAKELPARAM(client.x,client.y);
        for(unsigned i=0;i<5;++i) if(changed&flags[i]) {
            const bool held=(pressed&flags[i])!=0;
            buttons=held?buttons|flags[i]:buttons&~flags[i];
            api.key(keys[i],held);
            if(!noLegacy) {
                WPARAM state=modifiers()|buttons;
                if(i>=3)state|=WPARAM(i==3?XBUTTON1:XBUTTON2)<<16;
                api.post(window,held?downs[i]:ups[i],state,at);
            }
        }
        if(!noLegacy)api.post(window,WM_MOUSEMOVE,modifiers()|buttons,at);
    }

    // Wheel delta in WHEEL_DELTA units; lParam is the cursor in screen coordinates.
    bool wheel(double x,double y,double width,double height,int delta,bool horizontal) {
        POINT client;HWND window;
        if(!place(x,y,width,height,client,window))return false;
        POINT screen{};api.get_cursor(&screen);
        const LONG dx=haveLastPos?(client.x-lastPos.x):0;
        const LONG dy=haveLastPos?(client.y-lastPos.y):0;
        lastPos=client;haveLastPos=true;
        const SHORT clamped=SHORT(std::clamp(delta,-32768,32767));
        const USHORT rawFlags=horizontal?RI_MOUSE_HWHEEL:RI_MOUSE_WHEEL;
        const bool noLegacy=api.raw_mouse&&api.raw_mouse(window,dx,dy,rawFlags,USHORT(clamped))!=FALSE;
        if(!noLegacy) {
            WPARAM state=MAKEWPARAM(WORD(modifiers()|buttons),WORD(clamped));
            api.post(window,horizontal?WM_MOUSEHWHEEL:WM_MOUSEWHEEL,state,MAKELPARAM(screen.x,screen.y));
        }
        return true;
    }

    // Focus loss or the launcher menu: nothing may stay held in the guest.
    void release_all() {
        if(!api.key)return;
        const auto held=down;
        const auto heldScans=scans;
        const auto heldExt=ext;
        // Key-ups go where the key-downs went: the live key target.
        HWND window=target();
        for(unsigned vk=0;vk<down.size();++vk)set(vk,false);
        for(unsigned vk=0;vk<held.size();++vk)if(held[vk]) {
            if(vk==VK_LSHIFT||vk==VK_RSHIFT||vk==VK_LCONTROL||vk==VK_RCONTROL||vk==VK_LMENU||vk==VK_RMENU)continue;
            unsigned scan=heldScans[vk];
            bool isExt=heldExt[vk];
            if(vk==VK_SHIFT){if(held[VK_RSHIFT]){scan=heldScans[VK_RSHIFT];isExt=heldExt[VK_RSHIFT];}else if(held[VK_LSHIFT]){scan=heldScans[VK_LSHIFT];isExt=heldExt[VK_LSHIFT];}}
            else if(vk==VK_CONTROL){if(held[VK_RCONTROL]){scan=heldScans[VK_RCONTROL];isExt=heldExt[VK_RCONTROL];}else if(held[VK_LCONTROL]){scan=heldScans[VK_LCONTROL];isExt=heldExt[VK_LCONTROL];}}
            else if(vk==VK_MENU){if(held[VK_RMENU]){scan=heldScans[VK_RMENU];isExt=heldExt[VK_RMENU];}else if(held[VK_LMENU]){scan=heldScans[VK_LMENU];isExt=heldExt[VK_LMENU];}}
            const bool noLegacy=api.raw_key&&api.raw_key(window?window:fallback,vk,scan,isExt,FALSE)!=FALSE;
            if(window&&!noLegacy) {
                const bool alt=held[VK_MENU],ctrl=held[VK_CONTROL];
                const bool system=(alt&&!ctrl)||vk==VK_F10||(vk==VK_MENU&&!ctrl);
                DWORD bits=(1u<<30)|(1u<<31);if(alt&&system)bits|=1u<<29;
                api.post(window,system?WM_SYSKEYUP:WM_KEYUP,vk,LPARAM(bits));
            }
        }
        // Mouse button-ups go where live mouse input goes.
        window=mouse_target();
        POINT client{};bool haveClient=window&&api.get_cursor(&client)&&api.to_client(window,&client);
        const int keys[]={VK_LBUTTON,VK_RBUTTON,VK_MBUTTON,VK_XBUTTON1,VK_XBUTTON2};
        const unsigned flags[]={Left,Right,Middle,X1,X2};
        const UINT ups[]={WM_LBUTTONUP,WM_RBUTTONUP,WM_MBUTTONUP,WM_XBUTTONUP,WM_XBUTTONUP};
        const USHORT rawUps[]={RI_MOUSE_LEFT_BUTTON_UP,RI_MOUSE_RIGHT_BUTTON_UP,RI_MOUSE_MIDDLE_BUTTON_UP,RI_MOUSE_BUTTON_4_UP,RI_MOUSE_BUTTON_5_UP};
        USHORT upRawFlags=0;
        for(unsigned i=0;i<5;++i)if(buttons&flags[i])upRawFlags|=rawUps[i];
        const bool noLegacyMouse=upRawFlags&&api.raw_mouse&&api.raw_mouse(window?window:fallback,0,0,upRawFlags,0)!=FALSE;
        for(unsigned i=0;i<5;++i)if(buttons&flags[i]) {
            buttons&=~flags[i];api.key(keys[i],FALSE);
            if(window&&haveClient&&!noLegacyMouse) {
                WPARAM state=modifiers()|buttons;
                if(i>=3)state|=WPARAM(i==3?XBUTTON1:XBUTTON2)<<16;
                api.post(window,ups[i],state,MAKELPARAM(client.x,client.y));
            }
        }
        buttons=0;
        haveLastPos=false;
    }

private:
    unsigned modifiers() const {
        return (down[VK_SHIFT]?MK_SHIFT:0)|(down[VK_CONTROL]?MK_CONTROL:0);
    }
    // DIPs scale to the guest client area; the record cursor applies ClipCursor.
    bool place(double x,double y,double width,double height,POINT& client,HWND& window) {
        if(!std::isfinite(x)||!std::isfinite(y)||!(width>0)||!(height>0))return false;
        window=mouse_target();
        RECT rect{};
        if(!window||!api.client_rect(window,&rect))return false;
        const double cx=std::clamp(x/width,0.0,1.0)*(rect.right-rect.left);
        const double cy=std::clamp(y/height,0.0,1.0)*(rect.bottom-rect.top);
        client={rect.left+LONG(std::min(cx,double(std::max(0L,rect.right-rect.left-1)))),
                rect.top+LONG(std::min(cy,double(std::max(0L,rect.bottom-rect.top-1))))};
        POINT screen=client;
        if(!api.to_screen(window,&screen)||!api.set_cursor(screen.x,screen.y)||!api.get_cursor(&screen))return false;
        client=screen;
        return api.to_client(window,&client)!=FALSE;
    }
};

// The launcher binds the hardware feed and separate scripted-key path. SendInput
// owns its own synthetic state in the record DLL; release_all clears both paths.
struct Shared {
    BOOL (WINAPI* key_)(UINT,UINT,BOOL,BOOL,UINT)=nullptr;
    BOOL (WINAPI* syntheticKey_)(UINT,UINT,BOOL,BOOL,UINT)=nullptr;
    BOOL (WINAPI* pointer_)(double,double,double,double,UINT)=nullptr;
    BOOL (WINAPI* wheel_)(double,double,double,double,int,BOOL)=nullptr;
    void (WINAPI* release_)()=nullptr;
    void (WINAPI* releaseSynthetic_)()=nullptr;
    void (WINAPI* fallback_)(HWND)=nullptr;
    bool complete() const {return key_&&syntheticKey_&&pointer_&&wheel_&&release_&&releaseSynthetic_&&fallback_;}
    template<class Resolve> bool bind(Resolve resolve) {
        key_=reinterpret_cast<decltype(key_)>(resolve("uwph_u32c_input_key"));
        syntheticKey_=reinterpret_cast<decltype(syntheticKey_)>(resolve("uwph_u32c_synthetic_key"));
        pointer_=reinterpret_cast<decltype(pointer_)>(resolve("uwph_u32c_input_pointer"));
        wheel_=reinterpret_cast<decltype(wheel_)>(resolve("uwph_u32c_input_wheel"));
        release_=reinterpret_cast<decltype(release_)>(resolve("uwph_u32c_input_release_all"));
        releaseSynthetic_=reinterpret_cast<decltype(releaseSynthetic_)>(resolve("uwph_u32c_synthetic_release_all"));
        fallback_=reinterpret_cast<decltype(fallback_)>(resolve("uwph_u32c_input_set_fallback"));
        return complete();
    }
    void set_fallback(HWND h) {if(fallback_)fallback_(h);}
    bool key(unsigned vk,unsigned scan,bool extended,bool pressed,unsigned repeats=1) {return key_&&key_(vk,scan,extended,pressed,repeats);}
    bool synthetic_key(unsigned vk,unsigned scan,bool extended,bool pressed,unsigned repeats=1) {return syntheticKey_&&syntheticKey_(vk,scan,extended,pressed,repeats);}
    bool pointer(double x,double y,double w,double h,unsigned pressed) {return pointer_&&pointer_(x,y,w,h,pressed);}
    bool wheel(double x,double y,double w,double h,int delta,bool horizontal) {return wheel_&&wheel_(x,y,w,h,delta,horizontal);}
    void release_all() {if(release_)release_();if(releaseSynthetic_)releaseSynthetic_();}
};

}
