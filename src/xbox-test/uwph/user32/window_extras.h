#pragma once
// SPDX-License-Identifier: GPL-3.0-or-later
// The rest of the user32 surface SDL3 (and similar frameworks) import:
// ANSI entry points over the W records, window-state queries, clipboard and
// message bookkeeping, record-only popup/system menus (menu_state.h), and
// the parts with no backend here (hooks, painting, modal menu loops,
// layered composition) answered as Wine/Windows do when the object
// does not exist. Included inside namespace u32c after message_queue.h.

// ---- ANSI class/window creation over the W records (message payloads are
// identical for these posted/scalar messages; no A/W text thunking exists).
struct ClassExA {UINT size,style;Proc proc;int clsExtra,wndExtra;HINSTANCE instance;HICON icon;HCURSOR cursor;HBRUSH brush;LPCSTR menu,name;HICON smallIcon;};
static_assert(sizeof(ClassExA)==80,"WNDCLASSEXA layout");
extern "C" ATOM WINAPI c_RegisterClassExA(const ClassExA* p){
 if(!p||p->size!=sizeof(*p)){SetLastError(ERROR_INVALID_PARAMETER);return 0;}
 auto name=wide(p->name),menu=wide(p->menu);
 ClassEx x{sizeof(x),p->style,p->proc,p->clsExtra,p->wndExtra,p->instance,p->icon,p->cursor,p->brush,
  integer(p->menu)?(LPCWSTR)p->menu:menu.c_str(),integer(p->name)?(LPCWSTR)p->name:name.c_str(),p->smallIcon};
 std::lock_guard<std::recursive_mutex> l(mutex);
 ATOM atom=c_RegisterClassExW(&x);
 if(atom)for(auto& c:classes)if(c->atom==atom&&c->info.instance==p->instance)c->ansi=true;
 return atom;
}
extern "C" BOOL WINAPI c_UnregisterClassA(LPCSTR n,HINSTANCE i){auto w=wide(n);return c_UnregisterClassW(integer(n)?(LPCWSTR)n:w.c_str(),i);}
extern "C" HWND WINAPI c_CreateWindowExA(DWORD ex,LPCSTR n,LPCSTR title,DWORD style,int x,int y,int cx,int cy,HWND parent,HMENU menu,HINSTANCE i,void* param){
 auto cls=wide(n),text=wide(title);
 return c_CreateWindowExW(ex,integer(n)?(LPCWSTR)n:cls.c_str(),title?text.c_str():nullptr,style,x,y,cx,cy,parent,menu,i,param);
}
struct ClassA {UINT style;Proc proc;int clsExtra,wndExtra;HINSTANCE instance;HICON icon;HCURSOR cursor;HBRUSH brush;LPCSTR menu,name;};
static_assert(sizeof(ClassA)==72,"WNDCLASSA layout");
extern "C" ATOM WINAPI c_RegisterClassA(const ClassA* p){
 if(!p){SetLastError(ERROR_INVALID_PARAMETER);return 0;}
 ClassExA x{sizeof(x),p->style,p->proc,p->clsExtra,p->wndExtra,p->instance,p->icon,p->cursor,p->brush,p->menu,p->name,nullptr};
 return c_RegisterClassExA(&x);
}
// ANSI messages over the W records. Window text is the one payload converted
// (WM_SETTEXT, WM_GETTEXT); other messages are scalar or carry the same
// structures, as for SendDlgItemMessageA.
static LRESULT ansiText(LRESULT (WINAPI* call)(HWND,UINT,WPARAM,LPARAM),HWND h,UINT m,WPARAM w,LPARAM p){
 if(m==WM_SETTEXT&&p){auto text=wide((LPCSTR)p);return call(h,m,w,(LPARAM)text.c_str());}
 if(m==WM_GETTEXT&&p&&w){
  std::wstring buffer(size_t(w),L'\0');LRESULT n=call(h,m,w,(LPARAM)buffer.data());
  int bytes=WideCharToMultiByte(CP_ACP,0,buffer.c_str(),int(n),(LPSTR)p,int(w)-1,nullptr,nullptr);
  ((LPSTR)p)[bytes]=0;return bytes;
 }
 return call(h,m,w,p);
}
extern "C" LRESULT WINAPI c_DefWindowProcA(HWND h,UINT m,WPARAM w,LPARAM p){return ansiText(c_DefWindowProcW,h,m,w,p);}
// An ANSI window's procedure receives ANSI text unchanged; a Unicode window's
// receives it converted (Windows decides by the window procedure's class).
extern "C" LRESULT WINAPI c_SendMessageA(HWND h,UINT m,WPARAM w,LPARAM p){
 return ansiWindow(h)?sendRaw(h,m,w,p):ansiText(c_SendMessageW,h,m,w,p);
}
// CallWindowProcA passes the caller's buffer to the procedure unchanged, as Wine
// 11.23 does for the procedure pointers it was given (probed: a Unicode procedure,
// DefWindowProcW included, receives ANSI text as is). DefWindowProcA converts by
// itself. A null procedure returns 0, as CallWindowProcW.
extern "C" LRESULT WINAPI c_CallWindowProcA(Proc proc,HWND h,UINT m,WPARAM w,LPARAM p){
 return proc?proc(h,m,w,p):0;
}
extern "C" BOOL WINAPI c_PostMessageA(HWND h,UINT m,WPARAM w,LPARAM p){return c_PostMessageW(h,m,w,p);} // posted payloads are scalar; WM_CHAR > 127 is refused by the W path
extern "C" BOOL WINAPI c_GetKeyboardLayoutNameA(LPSTR name){if(!name)return FALSE;strcpy(name,"00000409");return TRUE;} // fixed en-US layout, as the W form
// Keyboard layouts: the one fixed en-US layout (c_GetKeyboardLayout, 0x04090409) is the
// system default and always loaded. Listing follows Wine 11.23: the count is 1 for any
// size, and the list is filled only when there is room. A null list with room cannot be
// filled (Wine would fault): 0 and ERROR_INVALID_PARAMETER.
extern "C" UINT WINAPI c_GetKeyboardLayoutList(int count,HKL* list){
 if(count>0){if(!list){SetLastError(ERROR_INVALID_PARAMETER);return 0;}list[0]=(HKL)(ULONG_PTR)0x04090409;}
 return 1;
}
// Only the KLID of that layout can be loaded (loading it again returns its handle; the
// flags only reorder or activate, which one layout makes moot). A null, malformed or
// other KLID fails as an unknown layout (Wine ignores the name, so it is no reference).
extern "C" HKL WINAPI c_LoadKeyboardLayoutA(LPCSTR klid,UINT){
 if(!klid||strcmp(klid,"00000409")){SetLastError(ERROR_INVALID_PARAMETER);return nullptr;}
 return (HKL)(ULONG_PTR)0x04090409;
}
// The system default layout cannot be unloaded and no other is ever loaded.
extern "C" BOOL WINAPI c_UnloadKeyboardLayout(HKL layout){
 SetLastError(ULONG_PTR(layout)==0x04090409?ERROR_ACCESS_DENIED:ERROR_INVALID_KEYBOARD_HANDLE);
 return FALSE;
}
extern "C" HANDLE WINAPI c_RegisterDeviceNotificationA(HANDLE recipient,void* filter,DWORD flags){return c_RegisterDeviceNotificationW(recipient,filter,flags);} // same validation; the A filter types differ only in name fields
// SendInput through its independent synthetic feed (input_feed.h), preserving
// its own key/button edges without changing physical-feed state or GameInput.
// A missing scan code is derived from the virtual key (and the virtual key from
// KEYEVENTF_SCANCODE). Unicode keystrokes and hardware input are refused
// (ERROR_NOT_SUPPORTED); the call stops at the first unsupported entry.
struct KeyInput {WORD vk,scan;DWORD flags,time;ULONG_PTR extra;};
struct MouseInput {LONG dx,dy;DWORD data,flags,time;ULONG_PTR extra;};
struct Input {DWORD type;union {MouseInput mouse;KeyInput key;BYTE raw[32];};};
static_assert(sizeof(Input)==40,"INPUT layout");
extern "C" UINT WINAPI c_SendInput(UINT count,Input* inputs,int size){
 if(size!=int(sizeof(Input))||(count&&!inputs)){SetLastError(ERROR_INVALID_PARAMETER);return 0;}
 std::lock_guard<std::recursive_mutex> l(mutex);
 SyntheticInputScope synthetic;
 auto& feed=syntheticFeed();
 UINT done=0;
 for(;done<count;++done){
  auto& in=inputs[done];
  if(in.type==1){ // INPUT_KEYBOARD
   const DWORD flags=in.key.flags;
   if(flags&KEYEVENTF_UNICODE){SetLastError(ERROR_NOT_SUPPORTED);break;}
   const bool extended=(flags&KEYEVENTF_EXTENDEDKEY)!=0,up=(flags&KEYEVENTF_KEYUP)!=0;
   UINT vk=in.key.vk,scan=in.key.scan&0xff;
   if(flags&KEYEVENTF_SCANCODE)vk=c_MapVirtualKeyW(scan|(extended?0xE000:0),MAPVK_VSC_TO_VK_EX);
   else if(!scan)scan=c_MapVirtualKeyW(vk,MAPVK_VK_TO_VSC);
   if(!vk||vk>255||!feed.key(vk,scan,extended,!up)){SetLastError(ERROR_NOT_SUPPORTED);break;}
  } else if(in.type==0){ // INPUT_MOUSE
   const DWORD flags=in.mouse.flags;
   POINT pos{};c_GetCursorPos(&pos);
   if((flags&MOUSEEVENTF_MOVE)&&!(flags&MOUSEEVENTF_ABSOLUTE)&&!feed.haveLastPos){
    if(HWND mt=feed.mouse_target()){
     POINT prev=pos;
     if(c_ScreenToClient(mt,&prev)){feed.lastPos=prev;feed.haveLastPos=true;}
    }
   }
   if(flags&MOUSEEVENTF_MOVE){
    if(flags&MOUSEEVENTF_ABSOLUTE)pos={LONG((LONGLONG(in.mouse.dx)*desktopWidth)>>16),LONG((LONGLONG(in.mouse.dy)*desktopHeight)>>16)};
    else{pos.x+=in.mouse.dx;pos.y+=in.mouse.dy;}
   }
   unsigned buttons=feed.buttons;
   auto apply=[&](DWORD downFlag,DWORD upFlag,unsigned bit){if(flags&downFlag)buttons|=bit;if(flags&upFlag)buttons&=~bit;};
   apply(MOUSEEVENTF_LEFTDOWN,MOUSEEVENTF_LEFTUP,corewindow_input::Left);
   apply(MOUSEEVENTF_RIGHTDOWN,MOUSEEVENTF_RIGHTUP,corewindow_input::Right);
   apply(MOUSEEVENTF_MIDDLEDOWN,MOUSEEVENTF_MIDDLEUP,corewindow_input::Middle);
   if(flags&(MOUSEEVENTF_XDOWN|MOUSEEVENTF_XUP)){
    unsigned bit=(in.mouse.data&XBUTTON1)?corewindow_input::X1:(in.mouse.data&XBUTTON2)?corewindow_input::X2:0;
    if(flags&MOUSEEVENTF_XDOWN)buttons|=bit;if(flags&MOUSEEVENTF_XUP)buttons&=~bit;
   }
   // No guest window yet: the cursor still moves, as on Windows.
   // Relative SendInput reports its own dx/dy to raw input, unclipped; absolute keeps the position difference.
   POINT rawDelta{};
   if(flags&MOUSEEVENTF_MOVE&&!(flags&MOUSEEVENTF_ABSOLUTE))rawDelta={in.mouse.dx,in.mouse.dy};
   const bool relativeRaw=!(flags&MOUSEEVENTF_MOVE&&flags&MOUSEEVENTF_ABSOLUTE);
   if(!feed.pointer_screen(pos,buttons,relativeRaw?&rawDelta:nullptr))c_SetCursorPos(pos.x,pos.y);
   if(flags&(MOUSEEVENTF_WHEEL|MOUSEEVENTF_HWHEEL))feed.wheel_here(SHORT(WORD(in.mouse.data)),(flags&MOUSEEVENTF_HWHEEL)!=0);
  } else {SetLastError(ERROR_NOT_SUPPORTED);break;} // INPUT_HARDWARE
 }
 return done;
}
// keybd_event is one keyboard SendInput entry, as in Wine; it has no result to report.
extern "C" void WINAPI c_keybd_event(BYTE vk,BYTE scan,DWORD flags,ULONG_PTR extra){
 Input in{};in.type=1;in.key=KeyInput{vk,scan,flags,0,extra};
 c_SendInput(1,&in,sizeof(in));
}
// BringWindowToTop: an invalid handle is FALSE (ERROR_INVALID_WINDOW_HANDLE). The window
// becomes the first of its siblings; siblings run newest first (window_tree.h), so that is
// the back of `windows`. The desktop and message-only windows have no siblings. The window
// is not activated: no foreground change is made here, only the order.
extern "C" BOOL WINAPI c_BringWindowToTop(HWND h){
 std::lock_guard<std::recursive_mutex> l(mutex);
 auto w=window(h);if(!w)return FALSE;
 if(w==desktop||w->messageOnly)return TRUE;
 auto it=std::find_if(windows.begin(),windows.end(),[w](const auto& p){return p.get()==w;});
 if(it!=windows.end())std::rotate(it,it+1,windows.end());
 return TRUE;
}
// IsWindowUnicode: whether the window procedure's class was registered through
// the W API (RegisterClass(Ex)A marks it ANSI).
extern "C" BOOL WINAPI c_IsWindowUnicode(HWND h){std::lock_guard<std::recursive_mutex> l(mutex);auto w=window(h);return w&&!(w->cls&&w->cls->ansi);}
// Wine: system DPI awareness, and TRUE even when the awareness was already set.
extern "C" BOOL WINAPI c_SetProcessDPIAware(){c_SetProcessDpiAwarenessInternal(1);return TRUE;}
// The window a GetDC/BeginPaint DC belongs to (NULL for others and the screen DC).
extern "C" HWND WINAPI c_WindowFromDC(HDC dc){std::lock_guard<std::recursive_mutex> l(mutex);for(auto& d:dcs)if((HDC)d.get()==dc)return d->hwnd;return nullptr;}
extern "C" UINT WINAPI c_RegisterWindowMessageW(LPCWSTR s){return c_GlobalAddAtomW(s);}   // same atom table (Wine)
#ifndef ERROR_INVALID_NAME
#define ERROR_INVALID_NAME 123L
#endif
extern "C" UINT WINAPI c_RegisterClipboardFormatW(LPCWSTR s){
 if(integer(s)||!s[0]||wcslen(s)>255){SetLastError(ERROR_INVALID_NAME);return 0;}
 return c_GlobalAddAtomW(s);
}
extern "C" UINT WINAPI c_RegisterClipboardFormatA(LPCSTR s){
 if(integer(s)||!s[0]){SetLastError(ERROR_INVALID_NAME);return 0;}
 auto w=wide(s);if(w.empty()||w.size()>255){SetLastError(ERROR_INVALID_NAME);return 0;}
 return c_GlobalAddAtomW(w.c_str());
}
extern "C" int WINAPI c_GetClipboardFormatNameA(UINT format,LPSTR out,int size){
 std::lock_guard<std::recursive_mutex> l(mutex);
 if(!out||size<=0){SetLastError(ERROR_INVALID_PARAMETER);return 0;}
 if(format<0xc000u||format>0xffffu){SetLastError(ERROR_INVALID_PARAMETER);out[0]=0;return 0;}
 auto a=atoms.find(ATOM(format));if(a==atoms.end()){SetLastError(ERROR_INVALID_PARAMETER);out[0]=0;return 0;}
 std::string name=narrow(a->second.name);
 int n=(std::min)(size-1,int(name.size()));memcpy(out,name.data(),size_t(n));out[n]=0;return n;
}
extern "C" int WINAPI c_GetClipboardFormatNameW(UINT format,LPWSTR out,int size){
 std::lock_guard<std::recursive_mutex> l(mutex);
 if(!out||size<=0){SetLastError(ERROR_INVALID_PARAMETER);return 0;}
 if(format<0xc000u||format>0xffffu){SetLastError(ERROR_INVALID_PARAMETER);out[0]=0;return 0;}
 auto a=atoms.find(ATOM(format));if(a==atoms.end()){SetLastError(ERROR_INVALID_PARAMETER);out[0]=0;return 0;}
 int n=(std::min)(size-1,int(a->second.name.size()));memcpy(out,a->second.name.data(),size_t(n)*sizeof(WCHAR));out[n]=0;return n;
}

// ---- Window state on the records
extern "C" BOOL WINAPI c_IsZoomed(HWND h){return (c_GetWindowLongW(h,GWL_STYLE)&WS_MAXIMIZE)!=0;}
// Returns whether the window was previously disabled.
extern "C" BOOL WINAPI c_EnableWindow(HWND h,BOOL enable){
 Proc proc=nullptr;BOOL was=FALSE;
 {
  std::lock_guard<std::recursive_mutex> l(mutex);auto w=window(h);if(!w)return FALSE;
  was=(w->style&WS_DISABLED)!=0;
  if(enable)w->style&=~WS_DISABLED;else w->style|=WS_DISABLED;
  if(was==!enable)return was;
  proc=w->proc;
 }
 if(proc)proc(h,WM_ENABLE,enable,0);
 return was;
}
// The window's own WS_DISABLED state (not its parent's); an invalid handle is FALSE.
extern "C" BOOL WINAPI c_IsWindowEnabled(HWND h){std::lock_guard<std::recursive_mutex> l(mutex);auto w=window(h);return w&&!(w->style&WS_DISABLED);}
extern "C" HWND WINAPI c_SetActiveWindow(HWND h){
 std::lock_guard<std::recursive_mutex> l(mutex);
 HWND old=activeWindow&&liveWindow(activeWindow)?activeWindow:nullptr;
 if(h){auto w=window(h);if(!w)return nullptr;if(w->thread!=GetCurrentThreadId()){SetLastError(ERROR_ACCESS_DENIED);return nullptr;}noteWindowActivated(h,w);}
 activeWindow=h;SetLastError(ERROR_SUCCESS);return old;
}
extern "C" HWND WINAPI c_SetParent(HWND h,HWND parent){
 std::lock_guard<std::recursive_mutex> l(mutex);auto w=window(h);if(!w||w==desktop)return nullptr;
 if(parent==HWND_MESSAGE){HWND old=w->parent;w->parent=nullptr;w->messageOnly=true;return old?old:c_GetDesktopWindow();}
 if(parent&&parent!=(HWND)desktop&&!window(parent))return nullptr;
 for(HWND p=parent;p&&p!=(HWND)desktop;){if(p==h){SetLastError(ERROR_INVALID_PARAMETER);return nullptr;}auto r=window(p);if(!r)break;p=r->parent;}
 HWND old=w->parent?w->parent:c_GetDesktopWindow();
 w->parent=parent==(HWND)desktop?nullptr:parent;w->messageOnly=false;return old;
}
extern "C" int WINAPI c_GetWindowTextLengthW(HWND h){std::lock_guard<std::recursive_mutex> l(mutex);auto w=window(h);return w?int(w->title.size()):0;}
extern "C" int WINAPI c_GetWindowTextLengthA(HWND h){std::lock_guard<std::recursive_mutex> l(mutex);auto w=window(h);return (!w||w->title.empty())?0:int(narrow(w->title).size());}
extern "C" BOOL WINAPI c_SetWindowTextA(HWND h,LPCSTR s){return (BOOL)c_SendMessageA(h,WM_SETTEXT,0,(LPARAM)s);}
extern "C" int WINAPI c_GetWindowTextW(HWND h,LPWSTR out,int size){
 std::lock_guard<std::recursive_mutex> l(mutex);
 if(!out||size<=0)return 0;
 auto w=window(h);if(!w){out[0]=0;return 0;}
 int n=(std::min)(size-1,int(w->title.size()));memcpy(out,w->title.data(),size_t(n)*2);out[n]=0;return n;
}
// ANSI caller: the title converts to the ANSI code page, then truncates to size-1
// bytes (the terminator takes one), as Windows does.
extern "C" int WINAPI c_GetWindowTextA(HWND h,LPSTR out,int size){
 std::lock_guard<std::recursive_mutex> l(mutex);
 if(!out||size<=0)return 0;
 auto w=window(h);if(!w||w->title.empty()){out[0]=0;return 0;}
 std::string text=narrow(w->title);
 if(text.empty()){out[0]=0;return 0;}
 int n=(std::min)(size-1,int(text.size()));memcpy(out,text.data(),size_t(n));out[n]=0;return n;
}
// No compositor applies per-window alpha/colour keys or shapes here; the
// calls are accepted for the window kinds Windows accepts them for.
extern "C" BOOL WINAPI c_SetLayeredWindowAttributes(HWND h,COLORREF,BYTE,DWORD){
 std::lock_guard<std::recursive_mutex> l(mutex);auto w=window(h);if(!w)return FALSE;
 if(!(w->ex&WS_EX_LAYERED)){SetLastError(ERROR_INVALID_PARAMETER);return FALSE;}
 return TRUE;
}
extern "C" int WINAPI c_SetWindowRgn(HWND h,HRGN,BOOL){std::lock_guard<std::recursive_mutex> l(mutex);return window(h)?1:0;}
// SetWindowCompositionAttribute(HWND, WINDOWCOMPOSITIONATTRIBDATA*) (undocumented; blur, accent
// and dark-title policy). No compositor applies any of it, so a valid call refuses with
// ERROR_CALL_NOT_IMPLEMENTED, as Wine 10 does; a bad handle or null data is refused first.
extern "C" BOOL WINAPI c_SetWindowCompositionAttribute(HWND h,void* data){
 std::lock_guard<std::recursive_mutex> l(mutex);
 if(!window(h)){SetLastError(ERROR_INVALID_WINDOW_HANDLE);return FALSE;}
 if(!data){SetLastError(ERROR_INVALID_PARAMETER);return FALSE;}
 SetLastError(ERROR_CALL_NOT_IMPLEMENTED);return FALSE;
}
// Returns whether the window was active before the call; nothing flashes.
extern "C" BOOL WINAPI c_FlashWindowEx(const void* info){
 struct Flash{UINT size;HWND hwnd;DWORD flags;UINT count;DWORD timeout;};
 auto f=(const Flash*)info;if(!f||f->size!=sizeof(Flash)){SetLastError(ERROR_INVALID_PARAMETER);return FALSE;}
 std::lock_guard<std::recursive_mutex> l(mutex);if(!window(f->hwnd))return FALSE;
 return activeWindow==f->hwnd;
}
// One message queue state is shared by every guest thread here.
extern "C" BOOL WINAPI c_AttachThreadInput(DWORD from,DWORD to,BOOL){
 if(from==to){SetLastError(ERROR_INVALID_PARAMETER);return FALSE;}
 return TRUE;
}

// ---- Geometry
extern "C" BOOL WINAPI c_SetRectEmpty(RECT* r){if(!r)return FALSE;*r={};return TRUE;}
extern "C" BOOL WINAPI c_IntersectRect(RECT* d,const RECT* a,const RECT* b){
 if(!d||!a||!b)return FALSE;
 if(c_IsRectEmpty(a)||c_IsRectEmpty(b)||a->left>=b->right||b->left>=a->right||a->top>=b->bottom||b->top>=a->bottom){*d={};return FALSE;}
 *d={(std::max)(a->left,b->left),(std::max)(a->top,b->top),(std::min)(a->right,b->right),(std::min)(a->bottom,b->bottom)};return TRUE;
}
extern "C" HMONITOR WINAPI c_MonitorFromPoint(POINT p,DWORD flags){
 std::lock_guard<std::recursive_mutex> l(mutex);
 bool hit=p.x>=0&&p.y>=0&&p.x<desktopWidth&&p.y<desktopHeight;
 return hit||(flags&3)?(HMONITOR)&monitorToken:nullptr;
}
extern "C" BOOL WINAPI c_GetClipCursor(RECT* r){
 std::lock_guard<std::recursive_mutex> l(mutex);if(!r)return FALSE;
 *r=hasClip?clipRectV:RECT{0,0,desktopWidth,desktopHeight};return TRUE;
}
// The one mode of the record display: anything else is not a valid mode.
extern "C" LONG WINAPI c_ChangeDisplaySettingsExW(LPCWSTR device,DEVMODEW* mode,HWND,DWORD,void*){
 if(device&&wcscmp(device,L"\\\\.\\DISPLAY1"))return DISP_CHANGE_BADPARAM;
 if(!mode)return DISP_CHANGE_SUCCESSFUL;   // restore the registry mode: already current
 if(mode->dmSize<offsetof(DEVMODEW,dmFields)+sizeof(DWORD))return DISP_CHANGE_BADMODE;
 auto has=[&](DWORD flag,size_t endOffset){return (mode->dmFields&flag)&&(mode->dmSize>=endOffset);};
 if(((mode->dmFields&DM_PELSWIDTH)&&!has(DM_PELSWIDTH,offsetof(DEVMODEW,dmPelsWidth)+sizeof(DWORD)))||
    ((mode->dmFields&DM_PELSHEIGHT)&&!has(DM_PELSHEIGHT,offsetof(DEVMODEW,dmPelsHeight)+sizeof(DWORD)))||
    ((mode->dmFields&DM_BITSPERPEL)&&!has(DM_BITSPERPEL,offsetof(DEVMODEW,dmBitsPerPel)+sizeof(DWORD)))||
    ((mode->dmFields&DM_DISPLAYFREQUENCY)&&!has(DM_DISPLAYFREQUENCY,offsetof(DEVMODEW,dmDisplayFrequency)+sizeof(DWORD))))
  return DISP_CHANGE_BADMODE;
 std::lock_guard<std::recursive_mutex> l(mutex);
 if(((mode->dmFields&DM_PELSWIDTH)&&LONG(mode->dmPelsWidth)!=desktopWidth)||((mode->dmFields&DM_PELSHEIGHT)&&LONG(mode->dmPelsHeight)!=desktopHeight)||
    ((mode->dmFields&DM_BITSPERPEL)&&mode->dmBitsPerPel!=32)||((mode->dmFields&DM_DISPLAYFREQUENCY)&&mode->dmDisplayFrequency>1&&mode->dmDisplayFrequency!=60))
  return DISP_CHANGE_BADMODE;
 return DISP_CHANGE_SUCCESSFUL;
}
extern "C" LONG WINAPI c_ChangeDisplaySettingsW(DEVMODEW* mode,DWORD flags){return c_ChangeDisplaySettingsExW(nullptr,mode,nullptr,flags,nullptr);}
extern "C" BOOL WINAPI c_EnumDisplayDevicesW(LPCWSTR device,DWORD num,DISPLAY_DEVICEW* dd,DWORD flags){
 if(!dd)return FALSE;
 std::string narrow;if(device){int n=WideCharToMultiByte(CP_ACP,0,device,-1,nullptr,0,nullptr,nullptr);narrow.resize(n?n:1);if(n)WideCharToMultiByte(CP_ACP,0,device,-1,&narrow[0],n,nullptr,nullptr);narrow.resize(n?n-1:0);}
 DISPLAY_DEVICEA a{};a.cb=sizeof(a);
 if(!c_EnumDisplayDevicesA(device?narrow.c_str():nullptr,num,&a,flags))return FALSE;
 auto copy=[](WCHAR* d,const CHAR* s,int n){MultiByteToWideChar(CP_ACP,0,s,-1,d,n);};
 copy(dd->DeviceName,a.DeviceName,32);copy(dd->DeviceString,a.DeviceString,128);dd->StateFlags=a.StateFlags;
 copy(dd->DeviceID,a.DeviceID,128);copy(dd->DeviceKey,a.DeviceKey,128);return TRUE;
}
extern "C" BOOL WINAPI c_SystemParametersInfoA(UINT action,UINT param,void* pv,UINT ini){return c_SystemParametersInfoW(action,param,pv,ini);}   // non-string actions only
// Only RIDI_DEVICENAME differs between the two: the pad's path is UTF-16, so an
// ANSI caller gets the narrow form of it. Every other command answers the same.
extern "C" UINT WINAPI c_GetRawInputDeviceInfoA(HANDLE device,UINT command,LPVOID data,PUINT size){
 if(command!=RIDI_DEVICENAME)return c_GetRawInputDeviceInfoW(device,command,data,size);
 if(!size){SetLastError(ERROR_INVALID_PARAMETER);return (UINT)-1;}
 WCHAR wide[128];UINT wideSize=sizeof(wide);
 UINT result=c_GetRawInputDeviceInfoW(device,command,wide,&wideSize);
 if(result==(UINT)-1||!result)return result;
 int narrow=WideCharToMultiByte(CP_ACP,0,wide,-1,nullptr,0,nullptr,nullptr);
 if(narrow<=0){SetLastError(ERROR_INVALID_PARAMETER);return (UINT)-1;}
 if(!data){*size=UINT(narrow);return 0;}
 if(*size<UINT(narrow)){*size=UINT(narrow);SetLastError(ERROR_INSUFFICIENT_BUFFER);return (UINT)-1;}
 WideCharToMultiByte(CP_ACP,0,wide,-1,static_cast<char*>(data),narrow,nullptr,nullptr);
 *size=UINT(narrow);
 return UINT(narrow);
}
extern "C" HCURSOR WINAPI c_LoadCursorW(HINSTANCE inst,LPCWSTR name){return (HCURSOR)c_LoadImageW(inst,name,IMAGE_CURSOR,0,0,LR_DEFAULTSIZE|LR_SHARED);}
extern "C" HICON WINAPI c_CreateIconFromResource(BYTE* bits,DWORD size,BOOL icon,DWORD version){return c_CreateIconFromResourceEx(bits,size,icon,version,0,0,0);}
// Icons from caller bitmaps need GDI bitmap contents this user32 cannot read.
extern "C" HICON WINAPI c_CreateIconIndirect(void*){SetLastError(ERROR_NOT_SUPPORTED);return nullptr;}

// ---- Messages: time/position of the last message retrieved on this thread
extern "C" DWORD WINAPI c_GetMessageTime(){return lastMessageTime;}
extern "C" DWORD WINAPI c_GetMessagePos(){return lastMessagePos;}
extern "C" DWORD WINAPI c_GetQueueStatus(UINT flags){
 std::lock_guard<std::recursive_mutex> l(mutex);
 auto& queue=messageQueues[GetCurrentThreadId()];
 DWORD bits=0;
 for(const auto& item:queue)bits|=messageCategories(item.message);
 return MAKELONG(bits&flags,bits&flags);
}
// No hooks are ever called here: refuse installation instead of accepting
// a hook that would silently never run.
extern "C" HHOOK WINAPI c_SetWindowsHookExW(int,void*,HINSTANCE,DWORD){SetLastError(ERROR_NOT_SUPPORTED);return nullptr;}
extern "C" BOOL WINAPI c_UnhookWindowsHookEx(HHOOK){SetLastError(ERROR_INVALID_HOOK_HANDLE);return FALSE;}
extern "C" LRESULT WINAPI c_CallNextHookEx(HHOOK,int,WPARAM,LPARAM){return 0;}

// ---- Painting: record windows have no surface or invalid region.
struct PaintStruct{HDC hdc;BOOL erase;RECT paint;BOOL restore,incUpdate;BYTE reserved[32];};
static_assert(sizeof(PaintStruct)==72,"PAINTSTRUCT layout");
extern "C" HDC WINAPI c_BeginPaint(HWND h,PaintStruct* ps){
 if(!ps){SetLastError(ERROR_INVALID_PARAMETER);return nullptr;}
 std::lock_guard<std::recursive_mutex> l(mutex);auto w=window(h);if(!w)return nullptr;
 *ps={};ps->hdc=c_GetDC(h);ps->paint={0,0,clientWidth(w),clientHeight(w)};return ps->hdc;   // client coordinates, as GetClientRect
}
extern "C" BOOL WINAPI c_EndPaint(HWND h,const PaintStruct* ps){if(ps&&ps->hdc)c_ReleaseDC(h,ps->hdc);return TRUE;}
extern "C" BOOL WINAPI c_GetUpdateRect(HWND h,RECT* r,BOOL){std::lock_guard<std::recursive_mutex> l(mutex);if(!window(h))return FALSE;if(r)*r={};return FALSE;}
extern "C" int WINAPI c_FillRect(HDC,const RECT*,HBRUSH){SetLastError(ERROR_NOT_SUPPORTED);return 0;}
extern "C" int WINAPI c_DrawTextW(HDC,LPCWSTR,int,RECT*,UINT){SetLastError(ERROR_NOT_SUPPORTED);return 0;}

// Menus: UWP-safe record-only menu state (GetSystemMenu, popup menus, item state/queries; TrackPopupMenu fails honestly)
static std::u16string menuTextFromWide(LPCWSTR text){
 if(!text)return {};
 return std::u16string(reinterpret_cast<const char16_t*>(text));
}
static std::uint32_t writeMenuTextWide(std::uintptr_t dstPtr,std::uint32_t cch,const std::u16string& text){
 auto* out=reinterpret_cast<WCHAR*>(dstPtr);
 const std::uint32_t n=(std::min)(cch-1,std::uint32_t(text.size()));
 if(n)memcpy(out,text.data(),size_t(n)*sizeof(WCHAR));
 out[n]=0;return n;
}
extern "C" HMENU WINAPI c_GetMenu(HWND h){std::lock_guard<std::recursive_mutex> l(mutex);window(h);return nullptr;}
extern "C" HMENU WINAPI c_GetSystemMenu(HWND h,BOOL revert){
 std::lock_guard<std::recursive_mutex> l(mutex);
 auto w=window(h);if(!w||w==desktop)return nullptr;
 std::uint32_t err=0;
 HMENU res=reinterpret_cast<HMENU>(menuState.get_system_menu(
  reinterpret_cast<std::uintptr_t>(h),(w->style&WS_SYSMENU)!=0,(w->style&WS_CHILD)!=0,revert!=FALSE,err));
 if(err)SetLastError(err);
 return res;
}
extern "C" HMENU WINAPI c_CreatePopupMenu(){
 std::lock_guard<std::recursive_mutex> l(mutex);
 std::uint32_t err=0;
 HMENU h=reinterpret_cast<HMENU>(menuState.create_popup(err));
 if(!h)SetLastError(err);
 return h;
}
extern "C" BOOL WINAPI c_DestroyMenu(HMENU h){
 std::lock_guard<std::recursive_mutex> l(mutex);
 std::uint32_t err=0;
 if(!menuState.destroy_menu(reinterpret_cast<std::uintptr_t>(h),err)){SetLastError(err);return FALSE;}
 return TRUE;
}
extern "C" BOOL WINAPI c_DeleteMenu(HMENU h,UINT pos,UINT flags){
 std::lock_guard<std::recursive_mutex> l(mutex);
 std::uint32_t err=0;
 if(!menuState.delete_menu(reinterpret_cast<std::uintptr_t>(h),pos,flags,err)){SetLastError(err);return FALSE;}
 return TRUE;
}
extern "C" BOOL WINAPI c_InsertMenuW(HMENU h,UINT pos,UINT flags,UINT_PTR id,LPCWSTR item){
 std::lock_guard<std::recursive_mutex> l(mutex);
 std::uint32_t err=0;
 const std::u16string text=(flags&(u32c_menu::mf_bitmap|u32c_menu::mf_ownerdraw|u32c_menu::mf_separator))?std::u16string():menuTextFromWide(item);
 if(!menuState.insert_menu(reinterpret_cast<std::uintptr_t>(h),pos,flags,std::uintptr_t(id),text,err)){SetLastError(err);return FALSE;}
 return TRUE;
}
extern "C" DWORD WINAPI c_CheckMenuItem(HMENU h,UINT id,UINT flags){
 std::lock_guard<std::recursive_mutex> l(mutex);
 std::uint32_t err=0;
 std::uint32_t prev=menuState.check_menu_item(reinterpret_cast<std::uintptr_t>(h),id,flags,err);
 if(err)SetLastError(err);
 return DWORD(prev);
}
extern "C" BOOL WINAPI c_EnableMenuItem(HMENU h,UINT id,UINT flags){
 std::lock_guard<std::recursive_mutex> l(mutex);
 std::uint32_t err=0;
 std::uint32_t prev=menuState.enable_menu_item(reinterpret_cast<std::uintptr_t>(h),id,flags,err);
 if(err)SetLastError(err);
 return BOOL(std::int32_t(prev));
}
extern "C" BOOL WINAPI c_GetMenuItemInfoW(HMENU h,UINT item,BOOL byPos,void* info){
 std::lock_guard<std::recursive_mutex> l(mutex);
 std::uint32_t err=0;
 if(!menuState.get_menu_item_info(reinterpret_cast<std::uintptr_t>(h),item,byPos!=FALSE,
  static_cast<u32c_menu::MenuItemInfoW*>(info),err,writeMenuTextWide)){SetLastError(err);return FALSE;}
 return TRUE;
}
extern "C" BOOL WINAPI c_SetMenuItemInfoW(HMENU h,UINT item,BOOL byPos,const void* info){
 std::lock_guard<std::recursive_mutex> l(mutex);
 std::uint32_t err=0;
 auto readText=[](std::uintptr_t ptr){return menuTextFromWide(reinterpret_cast<LPCWSTR>(ptr));};
 if(!menuState.set_menu_item_info(reinterpret_cast<std::uintptr_t>(h),item,byPos!=FALSE,
  static_cast<const u32c_menu::MenuItemInfoW*>(info),err,readText)){SetLastError(err);return FALSE;}
 return TRUE;
}
extern "C" BOOL WINAPI c_TrackPopupMenu(HMENU h,UINT,int,int,int,HWND,const RECT*){
 std::lock_guard<std::recursive_mutex> l(mutex);
 SetLastError(menuState.is_menu(reinterpret_cast<std::uintptr_t>(h))?ERROR_NOT_SUPPORTED:u32c_menu::err_invalid_menu_handle);
 return FALSE;
}
extern "C" INT_PTR WINAPI c_DialogBoxIndirectParamW(HINSTANCE i,const void*,HWND owner,DLGPROC proc,LPARAM p){return c_DialogBoxParamW(i,nullptr,owner,proc,p);}

// ---- Clipboard enumeration and change counter
extern "C" UINT WINAPI c_EnumClipboardFormats(UINT format){
 std::lock_guard<std::recursive_mutex> l(mutex);
 if(!clipboardOpen){SetLastError(ERROR_CLIPBOARD_NOT_OPEN);return 0;}
 auto it=format?clipboardData.upper_bound(format):clipboardData.begin();
 SetLastError(ERROR_SUCCESS);return it==clipboardData.end()?0:it->first;
}
extern "C" DWORD WINAPI c_GetClipboardSequenceNumber(){std::lock_guard<std::recursive_mutex> l(mutex);return clipboardSequence;}

// ---- Message boxes: shown by the host (the launcher) when it registers a
// presenter, e.g. as a full-screen dialog; otherwise none can be displayed.
using MessageBoxPresenter=int(WINAPI*)(LPCWSTR text,LPCWSTR caption,UINT type);
static std::atomic<MessageBoxPresenter> messageBoxPresenter{nullptr};
extern "C" void WINAPI uwph_u32c_set_message_box(MessageBoxPresenter p){messageBoxPresenter.store(p,std::memory_order_release);}
extern "C" int WINAPI c_MessageBoxW(HWND,LPCWSTR text,LPCWSTR caption,UINT type){
 auto presenter=messageBoxPresenter.load(std::memory_order_acquire);
 if(!presenter){SetLastError(ERROR_NOT_SUPPORTED);return 0;}
 return presenter(text?text:L"",caption?caption:L"Error",type);
}
extern "C" int WINAPI c_MessageBoxA(HWND h,LPCSTR text,LPCSTR caption,UINT type){
 auto t=wide(text),c=wide(caption);return c_MessageBoxW(h,text?t.c_str():nullptr,caption?c.c_str():nullptr,type);
}
static bool resolveMsgBoxParamString(HINSTANCE inst,std::uintptr_t value,bool ansi,std::wstring& out){
 if(!value)return false;
 if(value<=0xffffu){
  u32c_resources::StringView sv{};
  if(u32c_resources::find_module_string(inst?inst:GetModuleHandleW(nullptr),std::uint32_t(value),sv)&&sv.length){
   out.resize(sv.length);
   memcpy(&out[0],sv.bytes,sv.length*sizeof(WCHAR));
  } else out.clear();
  return true;
 }
 out=ansi?wide(reinterpret_cast<LPCSTR>(value)):std::wstring(reinterpret_cast<LPCWSTR>(value));
 return true;
}
static int messageBoxIndirectImpl(const u32c_placement::MsgBoxParamsA* p,bool ansi){
 if(!p||p->cbSize!=sizeof(*p)){SetLastError(ERROR_INVALID_PARAMETER);return 0;}
 HWND owner=reinterpret_cast<HWND>(p->hwndOwner);
 if(owner){std::lock_guard<std::recursive_mutex> l(mutex);if(!window(owner))return 0;}
 HINSTANCE inst=reinterpret_cast<HINSTANCE>(p->hInstance);
 std::wstring text,caption;
 bool hasText=resolveMsgBoxParamString(inst,p->lpszText,ansi,text);
 bool hasCaption=resolveMsgBoxParamString(inst,p->lpszCaption,ansi,caption);
 return c_MessageBoxW(owner,hasText?text.c_str():nullptr,hasCaption?caption.c_str():nullptr,p->dwStyle);
}
extern "C" int WINAPI c_MessageBoxIndirectA(const void* params){
 return messageBoxIndirectImpl(static_cast<const u32c_placement::MsgBoxParamsA*>(params),true);
}
extern "C" int WINAPI c_MessageBoxIndirectW(const void* params){
 return messageBoxIndirectImpl(static_cast<const u32c_placement::MsgBoxParamsA*>(params),false);
}
extern "C" int WINAPI c_MessageBoxTimeoutA(HWND h,LPCSTR text,LPCSTR caption,UINT type,WORD,DWORD){
 if(h){std::lock_guard<std::recursive_mutex> l(mutex);if(!window(h))return 0;}
 return c_MessageBoxA(h,text,caption,type);
}
extern "C" int WINAPI c_MessageBoxTimeoutW(HWND h,LPCWSTR text,LPCWSTR caption,UINT type,WORD,DWORD){
 if(h){std::lock_guard<std::recursive_mutex> l(mutex);if(!window(h))return 0;}
 return c_MessageBoxW(h,text,caption,type);
}
// Additional Win32 routes (issue #505).
extern "C" HHOOK WINAPI c_SetWindowsHookExA(int,void*,HINSTANCE,DWORD){SetLastError(ERROR_NOT_SUPPORTED);return nullptr;}
extern "C" BOOL WINAPI c_RegisterHotKey(HWND h,int,UINT,UINT){
 if(h){std::lock_guard<std::recursive_mutex> l(mutex);if(!window(h))return FALSE;}
 SetLastError(ERROR_NOT_SUPPORTED);return FALSE;
}
extern "C" BOOL WINAPI c_UnregisterHotKey(HWND h,int){
 if(h){std::lock_guard<std::recursive_mutex> l(mutex);if(!window(h))return FALSE;}
 SetLastError(ERROR_HOTKEY_NOT_REGISTERED);return FALSE;
}
extern "C" BOOL WINAPI c_DrawStateW(HDC,HBRUSH,void*,LPARAM,WPARAM,int,int,int,int,UINT){
 SetLastError(ERROR_NOT_SUPPORTED);return FALSE;
}
extern "C" HCURSOR WINAPI c_LoadCursorFromFileW(LPCWSTR){SetLastError(ERROR_FILE_NOT_FOUND);return nullptr;}
extern "C" BOOL WINAPI c_PostThreadMessageA(DWORD tid,UINT msg,WPARAM w,LPARAM p){return c_PostThreadMessageW(tid,msg,w,p);}
extern "C" int WINAPI c_GetPriorityClipboardFormat(UINT* list,int count){
 if(!list||count<=0)return -1;
 if(!c_EnumClipboardFormats(0))return 0;
 for(int i=0;i<count;++i)if(c_IsClipboardFormatAvailable(list[i]))return int(list[i]);
 return -1;
}
extern "C" BOOL WINAPI c_ChangeClipboardChain(HWND hRemove,HWND){
 if(hRemove){std::lock_guard<std::recursive_mutex> l(mutex);if(!window(hRemove))return FALSE;}
 return FALSE;
}
extern "C" HWND WINAPI c_SetClipboardViewer(HWND h){
 if(h){std::lock_guard<std::recursive_mutex> l(mutex);if(!window(h))return nullptr;}
 return nullptr;
}
extern "C" int WINAPI c_TranslateAcceleratorA(HWND,HACCEL,LPMSG){return 0;}
extern "C" UINT WINAPI c_GetDlgItemTextA(HWND h,int id,LPSTR out,int maxCount){
 HWND item=c_GetDlgItem(h,id);
 if(!item){if(out&&maxCount>0)out[0]=0;return 0;}
 return UINT(c_GetWindowTextA(item,out,maxCount));
}
// A missing dialog or control clears the buffer (when it has room) and returns 0; the
// text truncates to maxCount-1 characters (Wine 11.23).
extern "C" UINT WINAPI c_GetDlgItemTextW(HWND h,int id,LPWSTR out,int maxCount){
 HWND item=c_GetDlgItem(h,id);
 if(!item){if(out&&maxCount>0)out[0]=0;return 0;}
 return UINT(c_GetWindowTextW(item,out,maxCount));
}
extern "C" BOOL WINAPI c_SetDlgItemInt(HWND h,int id,UINT value,BOOL isSigned){
 char buf[32]{};
 if(isSigned) snprintf(buf,sizeof buf,"%d",int(value));
 else snprintf(buf,sizeof buf,"%u",value);
 return c_SetDlgItemTextA(h,id,buf);
}
extern "C" UINT WINAPI c_GetDlgItemInt(HWND h,int id,BOOL* translated,BOOL isSigned){
 if(translated)*translated=FALSE;
 char buf[64]{};
 if(!c_GetDlgItemTextA(h,id,buf,int(sizeof buf)))return 0;
 const char* p=buf;
 while(*p==' '||*p=='\t')++p;
 bool neg=false;
 if(isSigned&&(*p=='-'||*p=='+')){neg=(*p=='-');++p;}
 else if(!isSigned&&*p=='+'){++p;}
 if(*p<'0'||*p>'9')return 0;
 unsigned long long v=0;
 while(*p>='0'&&*p<='9'){
  v=v*10+unsigned(*p-'0');
  if(isSigned){if(v>(neg?2147483648ULL:2147483647ULL))return 0;}
  else if(v>4294967295ULL)return 0;
  ++p;
 }
 if(*p!='\0')return 0;
 if(translated)*translated=TRUE;
 return isSigned?(neg?UINT(0u-uint32_t(v)):UINT(v)):UINT(v);
}
static void collectDescendants(HWND parent,std::vector<HWND>& out,unsigned depth=0){
 if(depth>=64)return;
 std::vector<HWND> children;
 const bool rootIsDesktop=(!parent||parent==(HWND)desktop);
 for(auto& w:windows){
  if(!w->alive||w.get()==desktop||w->messageOnly)continue;
  const bool match=rootIsDesktop
   ?(!(w->style&WS_CHILD)&&(!w->parent||w->parent==(HWND)desktop))
   :(w->parent==parent);
  if(match)children.push_back((HWND)w.get());
 }
 for(HWND child:children){out.push_back(child);collectDescendants(child,out,depth+1);}
}
extern "C" BOOL WINAPI c_EnumChildWindows(HWND parent,EnumProc proc,LPARAM p){
 if(!proc){SetLastError(ERROR_INVALID_PARAMETER);return FALSE;}
 std::vector<HWND> snapshot;
 {
  std::lock_guard<std::recursive_mutex> l(mutex);
  if(parent&&!liveWindow(parent))return TRUE;
  collectDescendants(parent,snapshot,0);
 }
 for(HWND h:snapshot)if(c_IsWindow(h)&&!proc(h,p))return FALSE;
 return TRUE;
}
extern "C" HWND WINAPI c_GetShellWindow(){return nullptr;}
extern "C" int WINAPI c_DrawTextA(HDC hdc,LPCSTR,int,RECT*,UINT){(void)hdc;SetLastError(ERROR_NOT_SUPPORTED);return 0;}
