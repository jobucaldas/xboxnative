// SPDX-License-Identifier: GPL-3.0-or-later
// Off-device: the launcher's CoreWindow keyboard/mouse feed against the
// packaged record DLL (window records, posted-message queue, key state).
#include "corewindow_feed.h"
#include "raw_input.h"
#include <cstdio>
#include <cstdlib>
#include <cstddef>

static_assert(sizeof(u32c_raw_input::RawInputDevice)==sizeof(RAWINPUTDEVICE),"RAWINPUTDEVICE size");
static_assert(sizeof(u32c_raw_input::RawInputDeviceList)==sizeof(RAWINPUTDEVICELIST),"RAWINPUTDEVICELIST size");
static_assert(sizeof(u32c_raw_input::RawInputHeader)==sizeof(RAWINPUTHEADER),"RAWINPUTHEADER size");
static_assert(sizeof(u32c_raw_input::RawMouse)==sizeof(RAWMOUSE),"RAWMOUSE size");
static_assert(sizeof(u32c_raw_input::RawKeyboard)==sizeof(RAWKEYBOARD),"RAWKEYBOARD size");
static_assert(sizeof(u32c_raw_input::RawInput)==sizeof(RAWINPUT),"RAWINPUT size");
static_assert(sizeof(u32c_raw_input::RidDeviceInfo)==sizeof(RID_DEVICE_INFO),"RID_DEVICE_INFO size");
static_assert(offsetof(u32c_raw_input::RawMouse,usButtonFlags)==offsetof(RAWMOUSE,usButtonFlags),"usButtonFlags offset");
static_assert(offsetof(u32c_raw_input::RawMouse,lLastX)==offsetof(RAWMOUSE,lLastX),"lLastX offset");
static_assert(offsetof(u32c_raw_input::RawKeyboard,VKey)==offsetof(RAWKEYBOARD,VKey),"VKey offset");
static_assert(offsetof(u32c_raw_input::RawKeyboard,Message)==offsetof(RAWKEYBOARD,Message),"Message offset");
static_assert(u32c_raw_input::rid_input==RID_INPUT&&u32c_raw_input::rid_header==RID_HEADER,"RID_* match");
static_assert(u32c_raw_input::ridev_nolegacy==RIDEV_NOLEGACY&&u32c_raw_input::ridev_inputsink==RIDEV_INPUTSINK,"RIDEV_* match");
static_assert(u32c_raw_input::ri_key_break==RI_KEY_BREAK&&u32c_raw_input::ri_key_e0==RI_KEY_E0,"RI_KEY_* match");
static_assert(u32c_raw_input::ri_mouse_wheel==RI_MOUSE_WHEEL&&u32c_raw_input::ri_mouse_hwheel==RI_MOUSE_HWHEEL,"RI_MOUSE_* match");

static unsigned checks=0;
#define CHECK(x) do{++checks;if(!(x)){printf("FAIL line %d: %s\n",__LINE__,#x);exit(1);}}while(0)
static HMODULE dll;
template<class F> static F api(const char* name){auto f=reinterpret_cast<F>(GetProcAddress(dll,name));CHECK(f);return f;}
static LRESULT CALLBACK proc(HWND,UINT m,WPARAM,LPARAM){return m==WM_NCCREATE;}
static decltype(&PeekMessageW) peek;
static MSG next(){MSG m{};CHECK(peek(&m,nullptr,0,0,PM_REMOVE));return m;}
static bool empty(){MSG m{};return !peek(&m,nullptr,0,0,PM_REMOVE);}

int main(int argc,char** argv) {
 dll=LoadLibraryA(argc>1?argv[1]:"uwph-u32c.dll");CHECK(dll);
 peek=api<decltype(&PeekMessageW)>("PeekMessageW");
 auto translate=api<decltype(&TranslateMessage)>("TranslateMessage");
 auto async=api<decltype(&GetAsyncKeyState)>("GetAsyncKeyState");
 auto state=api<decltype(&GetKeyState)>("GetKeyState");
 auto setFocus=api<decltype(&SetFocus)>("SetFocus");
 corewindow_input::Feed feed;auto& a=feed.api;
 a.key=api<decltype(a.key)>("uwph_u32c_key_event");a.post=api<decltype(a.post)>("PostMessageW");
 a.focus=api<decltype(a.focus)>("GetFocus");a.foreground=api<decltype(a.foreground)>("GetForegroundWindow");
 a.is_window=api<decltype(a.is_window)>("IsWindow");a.client_rect=api<decltype(a.client_rect)>("GetClientRect");
 a.to_screen=api<decltype(a.to_screen)>("ClientToScreen");a.to_client=api<decltype(a.to_client)>("ScreenToClient");
 a.set_cursor=api<decltype(a.set_cursor)>("SetCursorPos");a.get_cursor=api<decltype(a.get_cursor)>("GetCursorPos");
 CHECK(a.complete());

 // No target window: key state still updates, nothing is posted.
 CHECK(feed.key('Q',0x10,false,true));CHECK(async('Q')&0x8000);CHECK(empty());
 CHECK(feed.key('Q',0x10,false,false));CHECK(!(state('Q')&0x8000));
 // Controller keys from the Xbox shell never reach the guest.
 CHECK(!feed.key(0xC3,0x01,false,true));CHECK(!feed.key(0x8A,0x01,false,true));CHECK(!(state(0xC3)&0x8000));
 // Shell-synthesized keys (no scan code), e.g. Escape from a controller button, are not keyboard input.
 CHECK(!feed.key(VK_ESCAPE,0,false,true));CHECK(!(state(VK_ESCAPE)&0x8000));

 WNDCLASSW cls{};cls.lpfnWndProc=proc;cls.lpszClassName=L"feed-test";cls.hInstance=GetModuleHandleW(nullptr);
 CHECK(api<decltype(&RegisterClassW)>("RegisterClassW")(&cls));
 auto create=api<decltype(&CreateWindowExW)>("CreateWindowExW");
 HWND game=create(0,cls.lpszClassName,L"",WS_POPUP|WS_VISIBLE,100,50,1280,720,nullptr,nullptr,cls.hInstance,nullptr);CHECK(game);
 HWND child=create(0,cls.lpszClassName,L"",WS_CHILD,0,0,10,10,game,nullptr,cls.hInstance,nullptr);CHECK(child);
 // The game never sets focus: the presenting window receives input.
 feed.fallback=game;CHECK(feed.target()==game);

 // Shift+1 -> WM_KEYDOWN (generic VK_SHIFT, left side held) then '!' via TranslateMessage.
 CHECK(feed.key(VK_SHIFT,0x2A,false,true));
 MSG m=next();CHECK(m.hwnd==game&&m.message==WM_KEYDOWN&&m.wParam==VK_SHIFT&&m.lParam==0x002A0001);
 CHECK(state(VK_LSHIFT)&0x8000);CHECK(state(VK_SHIFT)&0x8000);CHECK(!(state(VK_RSHIFT)&0x8000));
 CHECK(feed.key('1',0x02,false,true));m=next();CHECK(m.message==WM_KEYDOWN&&m.wParam=='1');
 CHECK(translate(&m));MSG c=next();CHECK(c.message==WM_CHAR&&c.wParam=='!'&&c.hwnd==game);CHECK(empty());
 // Auto-repeat: previous-state bit set, press bit refreshed.
 CHECK(async('1')&1);CHECK(!(async('1')&1));
 CHECK(feed.key('1',0x02,false,true,1));m=next();CHECK(m.message==WM_KEYDOWN&&(m.lParam&(1<<30)));CHECK(async('1')&1);
 CHECK(feed.key('1',0x02,false,false));m=next();CHECK(m.message==WM_KEYUP&&(DWORD(m.lParam)&0xC0000000u)==0xC0000000u);
 CHECK(feed.key(VK_SHIFT,0x2A,false,false));m=next();CHECK(m.message==WM_KEYUP&&m.wParam==VK_SHIFT);CHECK(!(state(VK_SHIFT)&0x8000));
 // Right Ctrl (extended) keeps its side; Ctrl+C translates to 0x03.
 CHECK(feed.key(VK_CONTROL,0x1D,true,true));m=next();CHECK(m.wParam==VK_CONTROL&&(m.lParam&(1<<24)));CHECK(state(VK_RCONTROL)&0x8000);
 CHECK(feed.key('C',0x2E,false,true));m=next();CHECK(translate(&m));c=next();CHECK(c.message==WM_CHAR&&c.wParam==3);
 CHECK(feed.key('C',0x2E,false,false));next();CHECK(feed.key(VK_CONTROL,0x1D,true,false));next();
 // Alt is a system key; Alt+F4-style combinations post WM_SYSKEY* with the context bit.
 CHECK(feed.key(VK_MENU,0x38,false,true));m=next();CHECK(m.message==WM_SYSKEYDOWN&&m.wParam==VK_MENU&&(m.lParam&(1<<29)));
 CHECK(feed.key(VK_F4,0x3E,false,true));m=next();CHECK(m.message==WM_SYSKEYDOWN&&m.wParam==VK_F4&&(m.lParam&(1<<29)));
 CHECK(feed.key(VK_F4,0x3E,false,false));m=next();CHECK(m.message==WM_SYSKEYUP);
 CHECK(feed.key(VK_MENU,0x38,false,false));m=next();CHECK(m.message==WM_SYSKEYUP&&m.wParam==VK_MENU);
 CHECK(feed.key(VK_F10,0x44,false,true));m=next();CHECK(m.message==WM_SYSKEYDOWN);feed.key(VK_F10,0x44,false,false);next();
 // Caps Lock toggles through the feed.
 feed.key(VK_CAPITAL,0x3A,false,true);feed.key(VK_CAPITAL,0x3A,false,false);next();next();CHECK(state(VK_CAPITAL)&1);
 feed.key(VK_CAPITAL,0x3A,false,true);feed.key(VK_CAPITAL,0x3A,false,false);next();next();CHECK(!(state(VK_CAPITAL)&1));

 // Focus wins over the presenting window.
 setFocus(child);CHECK(feed.target()==child);CHECK(feed.key('Z',0x2C,false,true));m=next();CHECK(m.hwnd==child);
 feed.key('Z',0x2C,false,false);next();setFocus(nullptr);

 // Mouse: the presenting top-level receives pointer messages even when a child owns keyboard focus.
 POINT cursor{};
 setFocus(child);CHECK(feed.target()==child);
 CHECK(feed.pointer(960,540,1920,1080,0));m=next();CHECK(m.message==WM_MOUSEMOVE&&m.hwnd==game&&m.lParam==MAKELPARAM(640,360)&&m.wParam==0);
 setFocus(nullptr);
 CHECK(a.get_cursor(&cursor)&&cursor.x==740&&cursor.y==410);
 CHECK(feed.pointer(0,0,1920,1080,corewindow_input::Left));
 m=next();CHECK(m.message==WM_LBUTTONDOWN&&m.wParam==MK_LBUTTON&&m.lParam==MAKELPARAM(0,0));
 m=next();CHECK(m.message==WM_MOUSEMOVE&&m.wParam==MK_LBUTTON);CHECK(async(VK_LBUTTON)&0x8000);
 CHECK(feed.pointer(1920,1080,1920,1080,corewindow_input::Left|corewindow_input::X2));
 m=next();CHECK(m.message==WM_XBUTTONDOWN&&HIWORD(m.wParam)==XBUTTON2&&(m.wParam&MK_LBUTTON)&&m.lParam==MAKELPARAM(1279,719));next();
 CHECK(feed.pointer(1920,1080,1920,1080,0));
 m=next();CHECK(m.message==WM_LBUTTONUP);m=next();CHECK(m.message==WM_XBUTTONUP&&HIWORD(m.wParam)==XBUTTON2);next();
 CHECK(!(async(VK_LBUTTON)&0x8000));
 // Wheel: signed delta in the high word, screen coordinates, Shift in the state.
 feed.key(VK_SHIFT,0x2A,false,true);next();
 CHECK(feed.wheel(960,540,1920,1080,-120,false));m=next();
 CHECK(m.message==WM_MOUSEWHEEL&&SHORT(HIWORD(m.wParam))==-120&&LOWORD(m.wParam)==MK_SHIFT&&m.lParam==MAKELPARAM(740,410));
 CHECK(feed.wheel(960,540,1920,1080,120,true));m=next();CHECK(m.message==WM_MOUSEHWHEEL&&SHORT(HIWORD(m.wParam))==120);
 CHECK(!feed.pointer(NAN,0,1920,1080,0)&&!feed.pointer(0,0,0,1080,0));

 // Deactivation/menu: everything held is released in the polling state.
 feed.key('W',0x11,false,true);next();feed.pointer(10,10,1920,1080,corewindow_input::Right);next();next();
 CHECK((state('W')&0x8000)&&(async(VK_RBUTTON)&0x8000)&&(state(VK_SHIFT)&0x8000));
 feed.release_all();
 CHECK(!(state('W')&0x8000)&&!(async(VK_RBUTTON)&0x8000)&&!(state(VK_SHIFT)&0x8000)&&!(state(VK_LSHIFT)&0x8000));
 bool keyUp=false,shiftUp=false,buttonUp=false;
 while(peek(&m,nullptr,0,0,PM_REMOVE)) {if(m.hwnd!=game)continue;
  if(m.message==WM_KEYUP&&m.wParam=='W')keyUp=true;
  if(m.message==WM_KEYUP&&m.wParam==VK_SHIFT)shiftUp=true;
  if(m.message==WM_RBUTTONUP)buttonUp=true;
 }
 CHECK(keyUp&&shiftUp&&buttonUp);
 // RawInput: keyboard and mouse WM_INPUT, GetRawInputData, GetRawInputBuffer, RIDEV_NOLEGACY, RIDEV_INPUTSINK.
 {
  a.raw_key=api<decltype(a.raw_key)>("uwph_u32c_raw_key");
  a.raw_mouse=api<decltype(a.raw_mouse)>("uwph_u32c_raw_mouse");
  auto regRaw=api<decltype(&RegisterRawInputDevices)>("RegisterRawInputDevices");
  auto getRawData=api<decltype(&GetRawInputData)>("GetRawInputData");
  auto getRawBuf=api<decltype(&GetRawInputBuffer)>("GetRawInputBuffer");
  auto getRawInfoW=api<decltype(&GetRawInputDeviceInfoW)>("GetRawInputDeviceInfoW");
  auto getRawInfoA=api<decltype(&GetRawInputDeviceInfoA)>("GetRawInputDeviceInfoA");
  auto setFg=api<decltype(&SetForegroundWindow)>("SetForegroundWindow");
  auto destroy=api<decltype(&DestroyWindow)>("DestroyWindow");

  RAWINPUTDEVICE rids[2]={{1,6,0,game},{1,2,0,game}};
  CHECK(regRaw(rids,2,sizeof(RAWINPUTDEVICE)));

  // Keyboard press + release: WM_INPUT + WM_KEY* both arrive.
  CHECK(feed.key(VK_CONTROL,0x1D,true,true));
  MSG m1=next(),m2=next();
  CHECK(empty());
  MSG rawMsg=m1.message==WM_INPUT?m1:m2;
  MSG legMsg=m1.message==WM_INPUT?m2:m1;
  CHECK(rawMsg.message==WM_INPUT&&rawMsg.wParam==RIM_INPUT&&legMsg.message==WM_KEYDOWN);
  UINT sz=0;
  CHECK(getRawData((HRAWINPUT)rawMsg.lParam,RID_HEADER,nullptr,&sz,sizeof(RAWINPUTHEADER))==0&&sz==sizeof(RAWINPUTHEADER));
  RAWINPUTHEADER rh{};
  CHECK(getRawData((HRAWINPUT)rawMsg.lParam,RID_HEADER,&rh,&sz,sizeof(RAWINPUTHEADER))==sizeof(RAWINPUTHEADER)&&rh.dwType==RIM_TYPEKEYBOARD);
  sz=0;
  CHECK(getRawData((HRAWINPUT)rawMsg.lParam,RID_INPUT,nullptr,&sz,sizeof(RAWINPUTHEADER))==0&&sz==sizeof(RAWINPUTHEADER)+sizeof(RAWKEYBOARD));
  sz=sizeof(RAWINPUTHEADER);
  RAWINPUT ri{};
  SetLastError(0);
  CHECK(getRawData((HRAWINPUT)rawMsg.lParam,RID_INPUT,&ri,&sz,sizeof(RAWINPUTHEADER))==(UINT)-1&&GetLastError()==ERROR_INSUFFICIENT_BUFFER);
  CHECK(getRawData((HRAWINPUT)rawMsg.lParam,RID_INPUT,&ri,&sz,sizeof(RAWINPUTHEADER))==sizeof(RAWINPUTHEADER)+sizeof(RAWKEYBOARD));
  CHECK(ri.data.keyboard.VKey==VK_CONTROL&&ri.data.keyboard.MakeCode==0x1D&&(ri.data.keyboard.Flags&RI_KEY_E0)&&!(ri.data.keyboard.Flags&RI_KEY_BREAK)&&ri.data.keyboard.Message==WM_KEYDOWN);
  RID_DEVICE_INFO rdi{};UINT rdiSz=sizeof(rdi);
  CHECK(getRawInfoW(ri.header.hDevice,RIDI_DEVICEINFO,&rdi,&rdiSz)==sizeof(rdi)&&rdi.dwType==RIM_TYPEKEYBOARD);
  char devNameA[128]={};UINT devNameASz=sizeof(devNameA);
  CHECK(getRawInfoA(ri.header.hDevice,RIDI_DEVICENAME,devNameA,&devNameASz)>0&&devNameA[0]=='\\');
  CHECK(feed.key(VK_CONTROL,0x1D,true,false));
  m1=next();m2=next();rawMsg=m1.message==WM_INPUT?m1:m2;
  sz=sizeof(ri);
  CHECK(getRawData((HRAWINPUT)rawMsg.lParam,RID_INPUT,&ri,&sz,sizeof(RAWINPUTHEADER))==sizeof(RAWINPUTHEADER)+sizeof(RAWKEYBOARD));
  CHECK((ri.data.keyboard.Flags&RI_KEY_BREAK)&&ri.data.keyboard.Message==WM_KEYUP);
  SetLastError(0);
  CHECK(getRawData((HRAWINPUT)0x99999,RID_INPUT,&ri,&sz,sizeof(RAWINPUTHEADER))==(UINT)-1&&GetLastError()==ERROR_INVALID_HANDLE);

  // Mouse move + button + wheel: deltas and flags.
  CHECK(feed.pointer(480,270,1920,1080,0));
  while(!empty()){}
  CHECK(feed.pointer(960,540,1920,1080,corewindow_input::Left));
  m1=next();m2=next();MSG m3=next();CHECK(empty());
  rawMsg=m1.message==WM_INPUT?m1:(m2.message==WM_INPUT?m2:m3);
  CHECK(rawMsg.message==WM_INPUT);
  sz=sizeof(ri);
  CHECK(getRawData((HRAWINPUT)rawMsg.lParam,RID_INPUT,&ri,&sz,sizeof(RAWINPUTHEADER))==sizeof(RAWINPUTHEADER)+sizeof(RAWMOUSE));
  CHECK(ri.header.dwType==RIM_TYPEMOUSE&&ri.data.mouse.lLastX==320&&ri.data.mouse.lLastY==180);
  CHECK((ri.data.mouse.usButtonFlags&RI_MOUSE_LEFT_BUTTON_DOWN)!=0);
  rdiSz=sizeof(rdi);
  CHECK(getRawInfoW(ri.header.hDevice,RIDI_DEVICEINFO,&rdi,&rdiSz)==sizeof(rdi)&&rdi.dwType==RIM_TYPEMOUSE);
  CHECK(feed.wheel(960,540,1920,1080,-120,false));
  m1=next();m2=next();rawMsg=m1.message==WM_INPUT?m1:m2;
  sz=sizeof(ri);
  CHECK(getRawData((HRAWINPUT)rawMsg.lParam,RID_INPUT,&ri,&sz,sizeof(RAWINPUTHEADER))==sizeof(RAWINPUTHEADER)+sizeof(RAWMOUSE));
  CHECK((ri.data.mouse.usButtonFlags&RI_MOUSE_WHEEL)!=0&&SHORT(ri.data.mouse.usButtonData)==-120);
  CHECK(feed.pointer(960,540,1920,1080,0));
  while(!empty()){}

  // RIDEV_NOLEGACY: suppresses WM_KEY*/WM_MOUSE*, still updates GetAsyncKeyState and delivers WM_INPUT.
  rids[0].dwFlags=RIDEV_NOLEGACY;rids[1].dwFlags=RIDEV_NOLEGACY;
  CHECK(regRaw(rids,2,sizeof(RAWINPUTDEVICE)));
  CHECK(feed.key('K',0x25,false,true));
  CHECK(async('K')&0x8000);
  m=next();CHECK(m.message==WM_INPUT);CHECK(empty());
  CHECK(feed.key('K',0x25,false,false));
  m=next();CHECK(m.message==WM_INPUT);CHECK(empty());
  CHECK(feed.pointer(1200,720,1920,1080,corewindow_input::Right));
  CHECK(async(VK_RBUTTON)&0x8000);
  m=next();CHECK(m.message==WM_INPUT);CHECK(empty());
  CHECK(feed.pointer(1200,720,1920,1080,0));
  m=next();CHECK(m.message==WM_INPUT);CHECK(empty());

  // GetRawInputBuffer: drain queued packets and clear WM_INPUT from the thread queue.
  CHECK(feed.key('M',0x32,false,true));
  CHECK(feed.key('M',0x32,false,false));
  CHECK(feed.wheel(1200,720,1920,1080,120,true));
  sz=0;
  CHECK(getRawBuf(nullptr,&sz,sizeof(RAWINPUTHEADER))==0&&sz>=sizeof(RAWINPUTHEADER)+sizeof(RAWKEYBOARD));
  BYTE rawBuf[512]={};UINT rawBufSz=sizeof(rawBuf);
  CHECK(getRawBuf(reinterpret_cast<PRAWINPUT>(rawBuf),&rawBufSz,sizeof(RAWINPUTHEADER))==3);
  auto nextBlock=[](const RAWINPUT* p){
   return reinterpret_cast<const RAWINPUT*>(reinterpret_cast<const BYTE*>(p)+((p->header.dwSize+7u)&~7u));
  };
  const RAWINPUT* b0=reinterpret_cast<const RAWINPUT*>(rawBuf);
  const RAWINPUT* b1=nextBlock(b0);
  const RAWINPUT* b2=nextBlock(b1);
  CHECK(b0->header.dwType==RIM_TYPEKEYBOARD&&b0->data.keyboard.VKey=='M'&&b0->data.keyboard.Message==WM_KEYDOWN);
  CHECK(b1->header.dwType==RIM_TYPEKEYBOARD&&b1->data.keyboard.VKey=='M'&&b1->data.keyboard.Message==WM_KEYUP);
  CHECK(b2->header.dwType==RIM_TYPEMOUSE&&(b2->data.mouse.usButtonFlags&RI_MOUSE_HWHEEL)&&SHORT(b2->data.mouse.usButtonData)==120);
  CHECK(empty());

  // RIDEV_INPUTSINK: delivers RIM_INPUTSINK when target is not foreground.
  HWND bg=create(0,cls.lpszClassName,L"",WS_POPUP|WS_VISIBLE,0,0,100,100,nullptr,nullptr,cls.hInstance,nullptr);
  CHECK(bg&&setFg(bg));
  rids[0]={1,6,RIDEV_INPUTSINK|RIDEV_NOLEGACY,game};
  rids[1]={1,2,RIDEV_REMOVE,nullptr};
  CHECK(regRaw(rids,2,sizeof(RAWINPUTDEVICE)));
  CHECK(feed.key('N',0x31,false,true));
  m=next();CHECK(m.hwnd==game&&m.message==WM_INPUT&&m.wParam==RIM_INPUTSINK);
  sz=sizeof(ri);
  CHECK(getRawData((HRAWINPUT)m.lParam,RID_INPUT,&ri,&sz,sizeof(RAWINPUTHEADER))==sizeof(RAWINPUTHEADER)+sizeof(RAWKEYBOARD));
  CHECK(ri.header.wParam==RIM_INPUTSINK&&ri.data.keyboard.VKey=='N');
  CHECK(feed.key('N',0x31,false,false));
  while(!empty()){}
  rids[0]={1,6,RIDEV_REMOVE,nullptr};
  CHECK(regRaw(rids,1,sizeof(RAWINPUTDEVICE)));
  CHECK(setFg(game));
  CHECK(destroy(bg));
  while(!empty()){}
  feed.haveLastPos=false;
  a.raw_key=nullptr;
  a.raw_mouse=nullptr;
 }
 // A destroyed presenting window stops delivery without failing the feed.
 CHECK(api<decltype(&DestroyWindow)>("DestroyWindow")(game));while(!empty()){}
 CHECK(feed.target()==nullptr);CHECK(feed.key('A',0x1E,false,true));CHECK(empty());CHECK(!feed.pointer(1,1,2,2,0));
 printf("PASS: corewindow feed %u checks (off-device; no console input claimed)\n",checks);
}
