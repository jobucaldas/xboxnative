// Own trusted regression PE. Game images remain non-executing.
#include <windows.h>
#include "../gameinput/totals.h"
// CRT-free build: Clang lowers aggregate {} zero-initialization to memset.
extern "C" void* memset(void* d, int c, size_t n) {
 volatile unsigned char* p = (volatile unsigned char*)d;
 while (n--) *p++ = (unsigned char)c;
 return d;
}
static const char* volatile anchor="U32C mapped regression PE";
extern "C" __declspec(dllimport) ATOM WINAPI uwph_atom_add(LPCWSTR);
extern "C" __declspec(dllimport) ATOM WINAPI uwph_atom_find(LPCWSTR);
extern "C" __declspec(dllimport) ATOM WINAPI uwph_atom_delete(ATOM);
extern "C" __declspec(dllimport) void WINAPI uwph_u32c_key_event(int,BOOL);
extern "C" __declspec(dllimport) void WINAPI uwph_u32c_input_set_fallback(HWND);
extern "C" __declspec(dllimport) void WINAPI uwph_u32c_input_release_all();
extern "C" __declspec(dllimport) BOOL WINAPI uwph_u32c_input_key(UINT,UINT,BOOL,BOOL,UINT);
extern "C" __declspec(dllimport) BOOL WINAPI uwph_u32c_input_pointer(double,double,double,double,UINT);
extern "C" __declspec(dllimport) BOOL WINAPI uwph_u32c_synthetic_key(UINT,UINT,BOOL,BOOL,UINT);
extern "C" __declspec(dllimport) void WINAPI uwph_u32c_synthetic_release_all();
extern "C" __declspec(dllimport) BOOL WINAPI uwph_u32c_input_totals(uwph_input::Totals*);
extern "C" __declspec(dllimport) void WINAPI uwph_u32c_pads(unsigned);
extern "C" __declspec(dllimport) void WINAPI uwph_u32c_pads_test(unsigned);
extern "C" __declspec(dllimport) void WINAPI uwph_u32c_pads_test_end(void);
extern "C" __declspec(dllimport) unsigned WINAPI uwph_u32c_pads_current(void);
// Popcount of the pad slot mask: the device list must hold exactly one
// RIM_TYPEHID device per published slot.
static unsigned padbits(unsigned mask){unsigned n=0;for(unsigned i=0;i<4;++i)if(mask>>i&1)++n;return n;}
static bool streq(const char* a,const char* b){while(*a&&*b){if(*a++!=*b++)return false;}return *a==*b;}
static bool wstreq(const wchar_t* a,const wchar_t* b){while(*a&&*b){if(*a++!=*b++)return false;}return *a==*b;}
// The test links without a CRT, so it carries its own substring search.
static bool wscontains(const wchar_t* haystack,const wchar_t* needle){
 for(;*haystack;++haystack){const wchar_t* h=haystack;const wchar_t* n=needle;while(*n&&*h==*n){++h;++n;}if(!*n)return true;}
 return !*needle;
}
static int checks,failures,created,destroyed,sizeMessages,moveMessages;static LPARAM sizedParam;
static uwph_input::Totals beforeInput,afterInput;
static void check_result(bool ok,const char* expression){++checks;if(!ok){++failures;OutputDebugStringA(expression);}}
#define check(...) check_result((__VA_ARGS__),"U32C CHECK FAIL " #__VA_ARGS__)
static HANDLE enableDone,enableThread;static bool enableProbed=false,enableInCreate=false;
static DWORD WINAPI enableQueryThread(void*){GetAsyncKeyState('Q');SetEvent(enableDone);return 0;}
static LRESULT CALLBACK enableProbeProc(HWND h,UINT m,WPARAM w,LPARAM p){
 if(m==WM_CREATE){enableInCreate=true;EnableWindow(h,FALSE);EnableWindow(h,TRUE);enableInCreate=false;}
 if(m==WM_ENABLE&&enableInCreate&&!w){uwph_input::Totals inner={};check(uwph_u32c_input_totals(&inner));}
 if(m==WM_ENABLE&&!enableInCreate&&!enableProbed){enableProbed=true;enableDone=CreateEventW(nullptr,TRUE,FALSE,nullptr);enableThread=CreateThread(nullptr,0,enableQueryThread,nullptr,0,nullptr);check(enableDone&&enableThread);if(enableDone)check(WaitForSingleObject(enableDone,2000)==WAIT_OBJECT_0);}
 return DefWindowProcW(h,m,w,p);
}
static LRESULT CALLBACK proc(HWND h,UINT m,WPARAM w,LPARAM p){
 if(m==WM_NCCREATE){auto c=(CREATESTRUCTW*)p;check(c->lpCreateParams==(void*)0x12345678);SetWindowLongPtrW(h,GWLP_USERDATA,(LONG_PTR)0x1234567887654321ULL);++created;}
 if(m==WM_NCDESTROY)++destroyed;
 if(m==WM_SIZE){sizedParam=p;++sizeMessages;}
 if(m==WM_MOVE)++moveMessages;
 return DefWindowProcW(h,m,w,p);
}static LRESULT CALLBACK ansiProc(HWND h,UINT m,WPARAM w,LPARAM p){return DefWindowProcA(h,m,w,p);}
// Procedures that record the buffer they were handed, for CallWindowProcA pass-through checks.
static LPARAM recordedParam;
static LRESULT CALLBACK recordW(HWND,UINT,WPARAM,LPARAM p){recordedParam=p;return 0x57;}
static LRESULT CALLBACK recordA(HWND,UINT,WPARAM,LPARAM p){recordedParam=p;return 0x41;}
static bool testBoxCalled,testBoxTextOk,testBoxCapOk;
static UINT testBoxFlags;
static int WINAPI testBoxPresenter(LPCWSTR t,LPCWSTR c,UINT tp){
 testBoxCalled=true;
 testBoxTextOk=t&&wstreq(t,L"HelloOwned");
 testBoxCapOk=c&&wstreq(c,L"Cap");
 testBoxFlags=tp;
 return IDYES;
}

static LRESULT CALLBACK subclass(HWND h,UINT m,WPARAM w,LPARAM p){if(m==WM_APP)return 42;return CallWindowProcW(proc,h,m,w,p);}
// Publishing while another thread holds the record mutex inside a window proc.
// The proc signals `inProc`, waits for `releaseProc`, and the publisher has to
// answer (signal `published`) without that mutex ever being released.
static HANDLE inProc,releaseProc,published;
static LRESULT CALLBACK holdProc(HWND h,UINT m,WPARAM w,LPARAM p){
 if(m==WM_USER){SetEvent(inProc);WaitForSingleObject(releaseProc,10000);return 0;}
 return DefWindowProcW(h,m,w,p);
}
static DWORD WINAPI holdMutex(void*){
 WNDCLASSW c={};c.lpfnWndProc=holdProc;c.hInstance=GetModuleHandleW(0);c.lpszClassName=L"U32cHold";
 if(!RegisterClassW(&c))return 1;
 HWND h=CreateWindowExW(0,c.lpszClassName,L"hold",0,0,0,10,10,0,0,c.hInstance,0);
 if(!h)return 2;
 SendMessageW(h,WM_USER,0,0);   // enters holdProc, which takes the record mutex
 DestroyWindow(h);UnregisterClassW(c.lpszClassName,c.hInstance);
 return 0;
}
static DWORD WINAPI publishWhileHeld(void*){uwph_u32c_pads(1);SetEvent(published);return 0;}
// The launcher's UI thread publishes every frame while the test owns the mask.
// Ownership and the mask are one atomic word, so a publish racing the takeover
// must never land: the publisher spins here until the test is done. It counts
// its iterations so the race check below cannot pass by never running.
static volatile LONG hammerStop,hammerRuns;
static DWORD WINAPI hammerPublisher(void*){
 while(!hammerStop){uwph_u32c_pads(1);InterlockedIncrement(&hammerRuns);}
 return 0;
}
static int rejectedDestroyed,rejectedCreated;
static LRESULT CALLBACK reject(HWND,UINT m,WPARAM,LPARAM){if(m==WM_NCDESTROY)++rejectedDestroyed;if(m==WM_CREATE)++rejectedCreated;return 0;}
static BOOL CALLBACK count(HWND,LPARAM p){++*(int*)p;return TRUE;}
static __attribute__((noinline)) void test_owned_window_routes(HMODULE u32cMod){
 // IntersectRect + GetWindowRect
 {
  RECT ra{10,20,100,80},rb{50,40,150,120},rc{};
  check(IntersectRect(&rc,&ra,&rb)&&rc.left==50&&rc.top==40&&rc.right==100&&rc.bottom==80);
  rc=ra;check(IntersectRect(&rc,&rc,&rb)&&rc.left==50&&rc.bottom==80);
  RECT touch{100,20,200,80};check(!IntersectRect(&rc,&ra,&touch)&&rc.left==0&&rc.right==0);
 }

 // DisableProcessWindowsGhosting preserves LastError
 {
  using GhostFn=void(WINAPI*)();
  auto ghost=u32cMod?(GhostFn)(void*)GetProcAddress(u32cMod,"DisableProcessWindowsGhosting"):nullptr;
  check(ghost!=nullptr);
  if(ghost){SetLastError(0x1357);ghost();check(GetLastError()==0x1357);}
 }

 // SetWindowCompositionAttribute: no compositor, so a valid window refuses; bad handle and null data are refused first
 {
  using CompositionFn=BOOL(WINAPI*)(HWND,void*);
  auto compose=u32cMod?(CompositionFn)(void*)GetProcAddress(u32cMod,"SetWindowCompositionAttribute"):nullptr;
  check(compose!=nullptr);
  if(compose){
   WNDCLASSW kc{};kc.lpfnWndProc=DefWindowProcW;kc.lpszClassName=L"U32cCompose";
   check(RegisterClassW(&kc)!=0);
   HWND target=CreateWindowExW(0,L"U32cCompose",L"c",WS_OVERLAPPEDWINDOW,0,0,64,64,0,0,0,0);
   check(target!=0);
   DWORD blob[8]={};
   SetLastError(0);check(!compose(target,blob)&&GetLastError()==ERROR_CALL_NOT_IMPLEMENTED);
   SetLastError(0);check(!compose(target,nullptr)&&GetLastError()==ERROR_INVALID_PARAMETER);
   SetLastError(0);check(!compose((HWND)(UINT_PTR)0x9999,blob)&&GetLastError()==ERROR_INVALID_WINDOW_HANDLE);
   check(DestroyWindow(target));check(UnregisterClassW(L"U32cCompose",0));
  }
 }

 // Window hierarchy, GetClassNameA, FindWindowW/ExA, WindowFromPoint, GetWindowInfo, SetWindowPlacement, GetCapture, GetLastActivePopup, SetWindowTextA, GetWindowTextLengthA, GetSystemMenu
 {
  WNDCLASSW ow{};ow.lpfnWndProc=DefWindowProcW;ow.lpszClassName=L"U32cOwnedTop";
  ATOM topAtom=RegisterClassW(&ow);check(topAtom!=0);
  WNDCLASSW cw{};cw.lpfnWndProc=DefWindowProcW;cw.lpszClassName=L"U32cOwnedChild";
  check(RegisterClassW(&cw)!=0);

  HWND owner=CreateWindowExW(WS_EX_APPWINDOW,L"U32cOwnedTop",L"Top Title",WS_OVERLAPPEDWINDOW|WS_VISIBLE,50,60,320,240,0,0,0,0);
  check(owner!=0);
  check(SetForegroundWindow(owner)&&GetActiveWindow()==owner);

  RECT owr{};check(GetWindowRect(owner,&owr)&&owr.left==50&&owr.top==60&&owr.right==370&&owr.bottom==300);
  WINDOWINFO wi{};
  check(GetWindowInfo(owner,&wi)&&wi.cbSize==sizeof(WINDOWINFO));
  check(wi.rcWindow.left==50&&wi.rcWindow.top==60&&wi.rcWindow.right==370&&wi.rcWindow.bottom==300);
  check(wi.rcClient.left>wi.rcWindow.left&&wi.rcClient.top>wi.rcWindow.top);
  check(wi.dwWindowStatus==WS_ACTIVECAPTION&&wi.cxWindowBorders>0&&wi.cyWindowBorders>0);
  check(wi.atomWindowType==topAtom&&wi.wCreatorVersion==0x0400);

  WINDOWINFO dwi{};check(GetWindowInfo(GetDesktopWindow(),&dwi)&&dwi.atomWindowType==0x8001);
  SetLastError(0);check(!GetWindowInfo((HWND)0x99999,&dwi)&&GetLastError()==ERROR_INVALID_WINDOW_HANDLE);

  // GetClassNameA/W + truncation + desktop #32769
  char cna[32]{};WCHAR cnw[32]{};
  check(GetClassNameA(owner,cna,sizeof(cna))==12&&streq(cna,"U32cOwnedTop"));
  check(GetClassNameA(owner,cna,5)==4&&streq(cna,"U32c"));
  check(GetClassNameW(owner,cnw,32)==12&&wstreq(cnw,L"U32cOwnedTop"));
  check(GetClassNameA(GetDesktopWindow(),cna,sizeof(cna))==6&&streq(cna,"#32769"));
  SetLastError(0);check(GetClassNameA((HWND)0x99999,cna,sizeof(cna))==0&&GetLastError()==ERROR_INVALID_WINDOW_HANDLE);

  // SetWindowTextA + GetWindowTextLengthA
  check(SetWindowTextA(owner,"Owned Ansi Name"));
  check(GetWindowTextLengthA(owner)==15);
  char ta[32]{};check(GetWindowTextA(owner,ta,sizeof(ta))==15&&streq(ta,"Owned Ansi Name"));
  check(SetWindowTextA(owner,"")&&GetWindowTextLengthA(owner)==0);
  check(SetWindowTextA(owner,"Owned Restored")&&GetWindowTextLengthA(owner)==14);

  // Child windows + FindWindowW + FindWindowExA + WindowFromPoint + GetCapture
  HWND c1=CreateWindowExW(0,L"U32cOwnedChild",L"Child A",WS_CHILD|WS_VISIBLE,10,10,80,40,owner,(HMENU)1,0,0);
  HWND c2=CreateWindowExW(0,L"U32cOwnedChild",L"Child B",WS_CHILD|WS_VISIBLE,10,60,80,40,owner,(HMENU)2,0,0);
  HWND dis=CreateWindowExW(0,L"U32cOwnedChild",L"Disabled",WS_CHILD|WS_VISIBLE|WS_DISABLED,10,110,80,40,owner,(HMENU)3,0,0);
  HWND msg=CreateWindowExW(0,L"U32cOwnedChild",L"MsgOnly",0,0,0,10,10,HWND_MESSAGE,0,0,0);
  check(c1&&c2&&dis&&msg);

  check(FindWindowW(L"u32cownedtop",L"owned restored")==owner);
  check(FindWindowA("U32COWNEDTOP","Owned Restored")==owner);
  check(FindWindowW((LPCWSTR)(ULONG_PTR)topAtom,L"Owned Restored")==owner);
  check(FindWindowW(L"",L"Owned Restored")==0);
  check(FindWindowW(L"U32cOwnedChild",L"Child A")==0); // top-level only
  check(FindWindowExA(owner,0,"u32cownedchild","child a")==c1);
  check(FindWindowExA(owner,0,"U32cOwnedChild",0)==dis);
  check(FindWindowExW(owner,dis,L"U32cOwnedChild",L"Child B")==c2);
  check(FindWindowExA(owner,dis,"U32cOwnedChild",0)==c2);
  check(FindWindowExA(owner,c2,"U32cOwnedChild",0)==c1);
  check(FindWindowExA(owner,c1,"U32cOwnedChild",0)==0);
  check(FindWindowExA(HWND_MESSAGE,0,"U32cOwnedChild","MsgOnly")==msg);

  // Point inside c1 in screen coords hits c1; point inside disabled hits owner; offscreen hits null
  POINT ptHit{wi.rcClient.left+20,wi.rcClient.top+20};
  check(WindowFromPoint(ptHit)==c1);
  POINT ptDis{wi.rcClient.left+20,wi.rcClient.top+120};
  check(WindowFromPoint(ptDis)==owner);
  POINT ptDesk{1919,1079};check(WindowFromPoint(ptDesk)==GetDesktopWindow());
  POINT ptOut{-10,5};check(WindowFromPoint(ptOut)==0);
  POINT ptOut2{1920,0};check(WindowFromPoint(ptOut2)==0);

  // GetCapture + destruction clearing capture
  check(GetCapture()==0);
  check(SetCapture(c1)==0&&GetCapture()==c1);
  check(SetCapture(c2)==c1&&GetCapture()==c2);
  check(!SetCapture((HWND)0x99999)&&GetCapture()==c2);
  check(DestroyWindow(c2)&&GetCapture()==0);
  check(DestroyWindow(c1)&&DestroyWindow(dis)&&DestroyWindow(msg));

  // SetWindowPlacement + ShowWindow max/min/restore roundtrip
  WINDOWPLACEMENT wp{};wp.length=sizeof(wp);
  check(GetWindowPlacement(owner,&wp)&&wp.showCmd==SW_SHOWNORMAL&&wp.rcNormalPosition.left==50&&wp.rcNormalPosition.right==370);
  wp.showCmd=SW_SHOWMAXIMIZED;wp.rcNormalPosition={40,50,360,290};
  check(SetWindowPlacement(owner,&wp));
  RECT maxR{};check(GetWindowRect(owner,&maxR)&&maxR.left==0&&maxR.top==0&&maxR.right==1920&&maxR.bottom==1080);
  check(ShowWindow(owner,SW_RESTORE));
  check(GetWindowRect(owner,&maxR)&&maxR.left==40&&maxR.top==50&&maxR.right==360&&maxR.bottom==290);
  WINDOWPLACEMENT badWp{};badWp.length=4;
  SetLastError(0);check(!SetWindowPlacement(owner,&badWp)&&GetLastError()==ERROR_INVALID_PARAMETER);
  check(!SetWindowPlacement(GetDesktopWindow(),&wp));

  HWND extremeWin=CreateWindowExW(0,L"U32cOwnedTop",L"Extreme",WS_POPUP|WS_VISIBLE,2147483640,2147483640,100,100,0,0,0,0);
  check(extremeWin!=0);
  WINDOWINFO ewi{};check(GetWindowInfo(extremeWin,&ewi)&&ewi.rcWindow.right==2147483647&&ewi.rcWindow.bottom==2147483647);
  check(WindowFromPoint(POINT{2147483646,2147483646})==extremeWin);
  check(DestroyWindow(extremeWin));

  // GetLastActivePopup
  check(GetLastActivePopup(GetDesktopWindow())==GetDesktopWindow());
  SetLastError(0);check(GetLastActivePopup((HWND)0x99999)==0&&GetLastError()==ERROR_INVALID_WINDOW_HANDLE);
  HWND pop=CreateWindowExW(0,L"U32cOwnedTop",L"OwnedPopup",WS_POPUP|WS_VISIBLE,10,10,100,100,owner,0,0,0);
  check(pop!=0);
  check(GetLastActivePopup(owner)==pop);
  check(SetActiveWindow(owner)!=0);
  check(GetLastActivePopup(owner)==owner);
  check(ShowWindow(pop,SW_SHOW));
  check(GetLastActivePopup(owner)==pop);
  check(DestroyWindow(pop));
  check(GetLastActivePopup(owner)==owner);

  // GetSystemMenu (valid, revert, no-sysmenu) and popup menu APIs
  HMENU sys=GetSystemMenu(owner,FALSE);check(sys!=0&&GetSystemMenu(owner,FALSE)==sys);
  check(EnableMenuItem(sys,SC_CLOSE,MF_BYCOMMAND|MF_GRAYED)==0);
  check(GetSystemMenu(owner,TRUE)==0);
  HMENU sys2=GetSystemMenu(owner,FALSE);check(sys2!=0&&sys2!=sys);
  check(EnableMenuItem(sys2,SC_CLOSE,MF_BYCOMMAND)==0);
  HWND noSys=CreateWindowExW(0,L"U32cOwnedTop",L"Plain",WS_POPUP,0,0,20,20,0,0,0,0);
  check(noSys!=0&&GetSystemMenu(noSys,FALSE)==0&&DestroyWindow(noSys));
  HMENU popMenu=CreatePopupMenu();check(popMenu!=0);
  check(InsertMenuW(popMenu,0,MF_BYPOSITION,501,L"Action"));
  check(CheckMenuItem(popMenu,501,MF_BYCOMMAND|MF_CHECKED)==MF_UNCHECKED);
  MENUITEMINFOW mii{};mii.cbSize=sizeof(mii);mii.fMask=MIIM_STATE|MIIM_STRING;
  WCHAR mtext[16]{};mii.dwTypeData=mtext;mii.cch=16;
  check(GetMenuItemInfoW(popMenu,501,FALSE,&mii)&&(mii.fState&MF_CHECKED)&&wstreq(mtext,L"Action"));
  mii.fMask=MIIM_STRING;mii.dwTypeData=(LPWSTR)L"Done";
  check(SetMenuItemInfoW(popMenu,501,FALSE,&mii));
  SetLastError(0);check(!TrackPopupMenu(popMenu,0,0,0,0,owner,0)&&GetLastError()==ERROR_NOT_SUPPORTED);
  check(DeleteMenu(popMenu,501,MF_BYCOMMAND));
  check(DestroyMenu(popMenu));

  // ChangeDisplaySettingsW / ChangeDisplaySettingsExW
  DEVMODEW dm{};dm.dmSize=sizeof(dm);
  dm.dmFields=DM_PELSWIDTH|DM_PELSHEIGHT|DM_BITSPERPEL|DM_DISPLAYFREQUENCY;
  dm.dmPelsWidth=1920;dm.dmPelsHeight=1080;dm.dmBitsPerPel=32;dm.dmDisplayFrequency=60;
  check(ChangeDisplaySettingsW(&dm,CDS_TEST)==DISP_CHANGE_SUCCESSFUL);
  dm.dmPelsWidth=1280;
  check(ChangeDisplaySettingsW(&dm,CDS_TEST)==DISP_CHANGE_BADMODE);
  check(ChangeDisplaySettingsW(0,0)==DISP_CHANGE_SUCCESSFUL);
  check(ChangeDisplaySettingsExW(L"\\\\.\\NOPE",0,0,0,0)==DISP_CHANGE_BADPARAM);

  // Additional Win32 routes (issue #505)
  {
   HWND dlgChild=CreateWindowExW(0,L"U32cOwnedChild",L"0",WS_CHILD|WS_VISIBLE,0,0,10,10,owner,(HMENU)77,0,0);
   HWND grandChild=CreateWindowExW(0,L"U32cOwnedChild",L"gc",WS_CHILD|WS_VISIBLE,0,0,5,5,dlgChild,(HMENU)78,0,0);
   check(dlgChild&&grandChild);
   check(SetDlgItemInt(owner,77,UINT(-42),TRUE));
   char dt[32]{};
   check(GetDlgItemTextA(owner,77,dt,sizeof(dt))==3&&streq(dt,"-42"));
   BOOL tr=FALSE;
   check(int(GetDlgItemInt(owner,77,&tr,TRUE))==-42&&tr);
   check(SetDlgItemInt(owner,77,UINT(-2147483648LL),TRUE));
   check(int(GetDlgItemInt(owner,77,&tr,TRUE))==(-2147483647-1)&&tr);
   check(SetDlgItemInt(owner,77,3000000000u,FALSE));
   check(GetDlgItemInt(owner,77,&tr,FALSE)==3000000000u&&tr);
   check(SetDlgItemTextA(owner,77,"42x"));
   check(GetDlgItemInt(owner,77,&tr,FALSE)==0&&!tr);
   check(SetDlgItemTextA(owner,77,"4294967296"));
   check(GetDlgItemInt(owner,77,&tr,FALSE)==0&&!tr);
   int childCount=0;
   check(EnumChildWindows(owner,count,(LPARAM)&childCount)&&childCount==2);
   int allCount=0;
   check(EnumChildWindows(0,count,(LPARAM)&allCount)&&allCount>=3);
   check(DestroyWindow(grandChild)&&DestroyWindow(dlgChild));

   using ShellWinFn=HWND(WINAPI*)();
   using HookAFn=HHOOK(WINAPI*)(int,void*,HINSTANCE,DWORD);
   using RegHotFn=BOOL(WINAPI*)(HWND,int,UINT,UINT);
   using UnregHotFn=BOOL(WINAPI*)(HWND,int);
   using DrawStateFn=BOOL(WINAPI*)(HDC,HBRUSH,void*,LPARAM,WPARAM,int,int,int,int,UINT);
   using LoadCurFileFn=HCURSOR(WINAPI*)(LPCWSTR);
   using PostThreadAFn=BOOL(WINAPI*)(DWORD,UINT,WPARAM,LPARAM);
   using PrioClipFn=int(WINAPI*)(UINT*,int);
   using ChangeClipFn=BOOL(WINAPI*)(HWND,HWND);
   using SetClipViewFn=HWND(WINAPI*)(HWND);
   using TransAccelAFn=int(WINAPI*)(HWND,HACCEL,LPMSG);
   using DrawTextAFn=int(WINAPI*)(HDC,LPCSTR,int,RECT*,UINT);
   auto getShell=u32cMod?(ShellWinFn)(void*)GetProcAddress(u32cMod,"GetShellWindow"):nullptr;
   auto setHookA=u32cMod?(HookAFn)(void*)GetProcAddress(u32cMod,"SetWindowsHookExA"):nullptr;
   auto regHot=u32cMod?(RegHotFn)(void*)GetProcAddress(u32cMod,"RegisterHotKey"):nullptr;
   auto unregHot=u32cMod?(UnregHotFn)(void*)GetProcAddress(u32cMod,"UnregisterHotKey"):nullptr;
   auto drawState=u32cMod?(DrawStateFn)(void*)GetProcAddress(u32cMod,"DrawStateW"):nullptr;
   auto loadCurFile=u32cMod?(LoadCurFileFn)(void*)GetProcAddress(u32cMod,"LoadCursorFromFileW"):nullptr;
   auto postThreadA=u32cMod?(PostThreadAFn)(void*)GetProcAddress(u32cMod,"PostThreadMessageA"):nullptr;
   auto prioClip=u32cMod?(PrioClipFn)(void*)GetProcAddress(u32cMod,"GetPriorityClipboardFormat"):nullptr;
   auto changeClip=u32cMod?(ChangeClipFn)(void*)GetProcAddress(u32cMod,"ChangeClipboardChain"):nullptr;
   auto setClipView=u32cMod?(SetClipViewFn)(void*)GetProcAddress(u32cMod,"SetClipboardViewer"):nullptr;
   auto transAccelA=u32cMod?(TransAccelAFn)(void*)GetProcAddress(u32cMod,"TranslateAcceleratorA"):nullptr;
   auto drawTextA=u32cMod?(DrawTextAFn)(void*)GetProcAddress(u32cMod,"DrawTextA"):nullptr;
   check(getShell&&setHookA&&regHot&&unregHot&&drawState&&loadCurFile&&postThreadA&&prioClip&&changeClip&&setClipView&&transAccelA&&drawTextA);
   if(getShell)check(getShell()==0);
   SetLastError(0);if(setHookA)check(!setHookA(0,0,0,0)&&GetLastError()==ERROR_NOT_SUPPORTED);
   SetLastError(0);if(regHot)check(!regHot(owner,1,0,'A')&&GetLastError()==ERROR_NOT_SUPPORTED);
   SetLastError(0);if(unregHot)check(!unregHot(owner,1)&&GetLastError()==ERROR_HOTKEY_NOT_REGISTERED);
   SetLastError(0);if(drawState)check(!drawState(0,0,0,0,0,0,0,0,0,0)&&GetLastError()==ERROR_NOT_SUPPORTED);
   SetLastError(0);if(loadCurFile)check(!loadCurFile(L"missing.cur")&&GetLastError()==ERROR_FILE_NOT_FOUND);
   if(postThreadA){check(postThreadA(GetCurrentThreadId(),WM_APP+9,1,2));MSG pm{};check(PeekMessageA(&pm,0,WM_APP+9,WM_APP+9,PM_REMOVE)&&pm.wParam==1&&pm.lParam==2);}
   if(prioClip){UINT list[1]{CF_TEXT};check(prioClip(list,1)==0);check(prioClip(0,0)==-1);}
   if(setClipView)check(setClipView(owner)==0);
   if(changeClip)check(!changeClip(owner,0));
   if(transAccelA){MSG tm{};check(transAccelA(owner,0,&tm)==0);}
   SetLastError(0);if(drawTextA){RECT dr{0,0,10,10};check(drawTextA(0,"x",1,&dr,0)==0&&GetLastError()==ERROR_NOT_SUPPORTED);}
  }

  check(DestroyWindow(owner));
  check(UnregisterClassW(L"U32cOwnedChild",0));
  check(UnregisterClassW(L"U32cOwnedTop",0));
 }
}
static __attribute__((noinline)) void test_owned_input_clip_routes(){
 // GetKeyNameTextA, RegisterClipboardFormatA, ToAscii/ToAsciiEx
 char kname[32]{};
 check(GetKeyNameTextA(0x1eL<<16,kname,sizeof(kname))==1&&streq(kname,"A"));
 check(GetKeyNameTextA(0x1cL<<16,kname,sizeof(kname))==5&&streq(kname,"Enter"));
 check(GetKeyNameTextA((0x1cL<<16)|(1L<<24),kname,sizeof(kname))==9&&streq(kname,"Num Enter"));
 check(GetKeyNameTextA((0x1cL<<16)|(1L<<24),kname,4)==3&&streq(kname,"Num"));
 check(GetKeyNameTextA(0x7fL<<16,kname,sizeof(kname))==0&&streq(kname,""));

 UINT cf1=RegisterClipboardFormatA("U32cTestClipFmt");
 UINT cf2=RegisterClipboardFormatA("u32ctestclipfmt");
 UINT cfw=RegisterClipboardFormatW(L"U32CTESTCLIPFMT");
 check(cf1>=0xc000&&cf1==cf2&&cf1==cfw);
 WCHAR cfwName[32]{};
 check(GetClipboardFormatNameW(cf1,cfwName,32)==15&&wstreq(cfwName,L"U32cTestClipFmt"));
 SetLastError(0);check(GetClipboardFormatNameW(cf1+0x10000u,cfwName,32)==0&&GetLastError()==ERROR_INVALID_PARAMETER);
 SetLastError(0);check(RegisterClipboardFormatA("")==0&&GetLastError()==ERROR_INVALID_NAME);
 SetLastError(0);check(RegisterClipboardFormatA(0)==0&&GetLastError()==ERROR_INVALID_NAME);

 BYTE ks[256]{};WORD ch=0x55aa;
 check(ToAscii('A',0x1e,ks,&ch,0)==1&&ch==(WORD)'a');
 ks[VK_SHIFT]=0x80;
 check(ToAscii('A',0x1e,ks,&ch,0)==1&&ch==(WORD)'A');
 ch=0xbeef;
 check(ToAscii('A',0x801e,ks,&ch,0)==0&&ch==0xbeef); // key break returns 0 without overwriting *lpChar
 check(ToAsciiEx(VK_F1,0x3b,ks,&ch,0,0)==0);
}
// GetKeyboardLayoutList/LoadKeyboardLayoutA/UnloadKeyboardLayout, keybd_event, BringWindowToTop,
// GetDlgItemTextW; the Wine-comparable results were probed against Wine 11.23.
static __attribute__((noinline)) void test_layout_key_dialog_routes(){
 HKL list[2]={(HKL)1,(HKL)1};
 check(GetKeyboardLayoutList(0,0)==1);
 check(GetKeyboardLayoutList(2,list)==1&&list[0]==GetKeyboardLayout(0)&&list[1]==(HKL)1);
 SetLastError(0);check(GetKeyboardLayoutList(1,0)==0&&GetLastError()==ERROR_INVALID_PARAMETER);
 check(LoadKeyboardLayoutA("00000409",0)==GetKeyboardLayout(0));
 SetLastError(0);check(!LoadKeyboardLayoutA("00000407",0)&&GetLastError()==ERROR_INVALID_PARAMETER);
 SetLastError(0);check(!LoadKeyboardLayoutA(0,0)&&GetLastError()==ERROR_INVALID_PARAMETER);
 SetLastError(0);check(!UnloadKeyboardLayout(GetKeyboardLayout(0))&&GetLastError()==ERROR_ACCESS_DENIED);
 SetLastError(0);check(!UnloadKeyboardLayout((HKL)(ULONG_PTR)0x12340000)&&GetLastError()==ERROR_INVALID_KEYBOARD_HANDLE);
 // keybd_event reaches the key table like SendInput, down and up.
 check(!(GetAsyncKeyState('C')&0x8000));
 keybd_event('C',0,0,0);check(GetAsyncKeyState('C')&0x8000);
 keybd_event('C',0,KEYEVENTF_KEYUP,0);check(!(GetAsyncKeyState('C')&0x8000));
 WNDCLASSW wc={};wc.lpfnWndProc=DefWindowProcW;wc.lpszClassName=L"u32czx";check(RegisterClassW(&wc));
 HWND a=CreateWindowExW(0,L"u32czx",L"a",0,0,0,10,10,0,0,0,0),b=CreateWindowExW(0,L"u32czx",L"b",0,0,0,10,10,0,0,0,0);
 HWND p=CreateWindowExW(0,L"u32czx",L"p",0,0,0,10,10,0,0,0,0);
 HWND k1=CreateWindowExW(0,L"u32czx",L"hello",WS_CHILD,0,0,5,5,p,(HMENU)7,0,0),k2=CreateWindowExW(0,L"u32czx",L"x",WS_CHILD,0,0,5,5,p,(HMENU)8,0,0);
 check(a&&b&&p&&k1&&k2);
 // Siblings run newest first; BringWindowToTop moves a window to the front of its own siblings only.
 check(GetTopWindow(0)==p&&GetTopWindow(p)==k2);
 check(BringWindowToTop(a)&&GetTopWindow(0)==a&&GetWindow(a,GW_HWNDNEXT)==p&&GetTopWindow(p)==k2);
 check(BringWindowToTop(k1)&&GetTopWindow(p)==k1&&GetWindow(k1,GW_HWNDNEXT)==k2&&GetTopWindow(0)==a);
 check(BringWindowToTop(k1)&&GetTopWindow(p)==k1);
 SetLastError(0);check(!BringWindowToTop(0)&&GetLastError()==ERROR_INVALID_WINDOW_HANDLE);
 SetLastError(0);check(!BringWindowToTop((HWND)(ULONG_PTR)0x12340)&&GetLastError()==ERROR_INVALID_WINDOW_HANDLE);
 WCHAR t[8];
 for(auto& c:t)c=L'Z';check(GetDlgItemTextW(p,7,t,8)==5&&wstreq(t,L"hello"));
 for(auto& c:t)c=L'Z';check(GetDlgItemTextW(p,7,t,3)==2&&wstreq(t,L"he"));
 for(auto& c:t)c=L'Z';check(GetDlgItemTextW(p,7,t,1)==0&&t[0]==0);
 for(auto& c:t)c=L'Z';check(GetDlgItemTextW(p,7,t,0)==0&&t[0]==L'Z');
 for(auto& c:t)c=L'Z';check(GetDlgItemTextW(p,99,t,8)==0&&t[0]==0);
 for(auto& c:t)c=L'Z';SetLastError(0);check(GetDlgItemTextW((HWND)(ULONG_PTR)0x12340,7,t,8)==0&&t[0]==0&&GetLastError()==ERROR_INVALID_WINDOW_HANDLE);
 check(DestroyWindow(p)&&DestroyWindow(a)&&DestroyWindow(b)&&UnregisterClassW(L"u32czx",0));
}
static __attribute__((noinline)) void test_owned_resource_msgbox_routes(HMODULE u32cMod){
 // LoadStringA + MessageBoxIndirectA + MessageBoxTimeoutA/W using in-memory PE32+ image
 alignas(4) static unsigned char pe[1024];
 for(unsigned i=0;i<sizeof(pe);++i)pe[i]=0;
 auto pu16=[&](unsigned off,WORD v){pe[off]=BYTE(v&0xff);pe[off+1]=BYTE(v>>8);};
 auto pu32=[&](unsigned off,DWORD v){pe[off]=BYTE(v);pe[off+1]=BYTE(v>>8);pe[off+2]=BYTE(v>>16);pe[off+3]=BYTE(v>>24);};
 const unsigned lfanew=0x80,opt=lfanew+24,root=0x200;
 pu16(0,0x5a4d);pu32(60,lfanew);pu32(lfanew,0x4550);pu16(lfanew+20,240);
 pu16(opt,0x020b);pu32(opt+56,sizeof(pe));pu32(opt+108,16);pu32(opt+112+2*8,root);
 pu16(root+14,1);pu32(root+16,6);pu32(root+20,0x80000000u|24u);
 const unsigned bdir=root+24;pu16(bdir+14,1);pu32(bdir+16,1);pu32(bdir+20,0x80000000u|(bdir-root+24));
 const unsigned ldir=bdir+24;pu16(ldir+14,1);pu32(ldir+16,0x409);pu32(ldir+20,ldir-root+24);
 const unsigned dent=ldir+24,sdata=dent+16;
 unsigned pos=sdata;
 // slot 0: empty, slot 1: "HelloOwned"
 pu16(pos,0);pos+=2;
 const wchar_t* txt=L"HelloOwned";
 pu16(pos,10);pos+=2;
 for(unsigned i=0;i<10;++i){pu16(pos,WORD(txt[i]));pos+=2;}
 pu32(dent,sdata);pu32(dent+4,pos-sdata);

 char sb[32]{};
 check(LoadStringA((HINSTANCE)pe,1,sb,sizeof(sb))==10&&streq(sb,"HelloOwned"));
 check(LoadStringA((HINSTANCE)pe,1,sb,6)==5&&streq(sb,"Hello"));
 SetLastError(0);check(LoadStringA((HINSTANCE)pe,99,sb,sizeof(sb))==0&&GetLastError()==ERROR_RESOURCE_NAME_NOT_FOUND);

 using Presenter=int(WINAPI*)(LPCWSTR,LPCWSTR,UINT);
 using SetPresenterFn=void(WINAPI*)(Presenter);
 using MsgTimeoutAFn=int(WINAPI*)(HWND,LPCSTR,LPCSTR,UINT,WORD,DWORD);
 using MsgTimeoutWFn=int(WINAPI*)(HWND,LPCWSTR,LPCWSTR,UINT,WORD,DWORD);
 auto setPresenter=u32cMod?(SetPresenterFn)(void*)GetProcAddress(u32cMod,"uwph_u32c_set_message_box"):nullptr;
 auto msgTimeoutA=u32cMod?(MsgTimeoutAFn)(void*)GetProcAddress(u32cMod,"MessageBoxTimeoutA"):nullptr;
 auto msgTimeoutW=u32cMod?(MsgTimeoutWFn)(void*)GetProcAddress(u32cMod,"MessageBoxTimeoutW"):nullptr;
 check(setPresenter!=nullptr&&msgTimeoutA!=nullptr&&msgTimeoutW!=nullptr);

 testBoxCalled=false;testBoxTextOk=false;testBoxCapOk=false;testBoxFlags=0;
 MSGBOXPARAMSA mbp{};mbp.cbSize=sizeof(mbp);mbp.hInstance=(HINSTANCE)pe;
 mbp.lpszText=MAKEINTRESOURCEA(1);mbp.lpszCaption="Cap";mbp.dwStyle=MB_YESNO|MB_ICONQUESTION;
 SetLastError(0);check(MessageBoxIndirectA(&mbp)==0&&GetLastError()==ERROR_NOT_SUPPORTED);
 if(setPresenter){
  setPresenter(testBoxPresenter);
  check(MessageBoxIndirectA(&mbp)==IDYES&&testBoxCalled&&testBoxTextOk&&testBoxCapOk&&testBoxFlags==(MB_YESNO|MB_ICONQUESTION));
  testBoxCalled=false;testBoxTextOk=false;testBoxCapOk=false;
  MSGBOXPARAMSW mbpw{};mbpw.cbSize=sizeof(mbpw);mbpw.hInstance=(HINSTANCE)pe;
  mbpw.lpszText=MAKEINTRESOURCEW(1);mbpw.lpszCaption=L"Cap";mbpw.dwStyle=MB_OK;
  check(MessageBoxIndirectW(&mbpw)==IDYES&&testBoxCalled&&testBoxTextOk&&testBoxCapOk&&testBoxFlags==MB_OK);
  testBoxCalled=false;testBoxTextOk=false;testBoxCapOk=false;
  if(msgTimeoutA)check(msgTimeoutA(0,"HelloOwned","Cap",MB_OK,0,500)==IDYES&&testBoxCalled&&testBoxTextOk&&testBoxCapOk);
  testBoxCalled=false;testBoxTextOk=false;testBoxCapOk=false;
  if(msgTimeoutW)check(msgTimeoutW(0,L"HelloOwned",L"Cap",MB_OKCANCEL,0,500)==IDYES&&testBoxCalled&&testBoxTextOk&&testBoxCapOk&&testBoxFlags==MB_OKCANCEL);
  setPresenter(nullptr);
 }
 mbp.cbSize=4;SetLastError(0);check(MessageBoxIndirectA(&mbp)==0&&GetLastError()==ERROR_INVALID_PARAMETER);
 if(msgTimeoutA){SetLastError(0);check(msgTimeoutA((HWND)0x99999,"x","y",0,0,1)==0&&GetLastError()==ERROR_INVALID_WINDOW_HANDLE);}
}
extern "C" DWORD WINAPI u32c_entry(){
 // The gate is re-entrant: a second run in one process is normal (a launcher
 // that did not restart between Plays, or a self-test step that ran a PE32
 // fixture and then the gate). Every counter below and every class this PE
 // registers is module/process state, so it is reset here instead of assumed
 // fresh; the classes are also unregistered where they are registered.
 checks=failures=created=destroyed=sizeMessages=moveMessages=0;sizedParam=0;
 rejectedDestroyed=rejectedCreated=0;
 OutputDebugStringA(anchor);
 WNDCLASSEXW wc={};wc.cbSize=sizeof(wc);wc.lpfnWndProc=proc;wc.lpszClassName=L"U32cClass";wc.cbWndExtra=16;wc.cbClsExtra=8;
 ATOM a=RegisterClassExW(&wc);check(a!=0);
 check(!RegisterClassExW(&wc)&&GetLastError()==ERROR_CLASS_ALREADY_EXISTS);
 WNDCLASSEXW info={};info.cbSize=sizeof(info);check(GetClassInfoExW(0,L"u32cclass",&info)&&info.cbWndExtra==16&&info.lpfnWndProc==proc);
 {HWND edit=CreateWindowExW(0,L"EDIT",L"",WS_CHILD,0,0,8,8,0,0,0,0);check(edit&&DestroyWindow(edit));check(GetClassInfoExW(0,L"Button",&info)&&(info.style&CS_GLOBALCLASS));SetLastError(0);check(!CreateWindowExW(0,L"u32cnoclass",L"",0,0,0,1,1,0,0,0,0)&&GetLastError()==ERROR_CANNOT_FIND_WND_CLASS);} // predefined system classes exist
 {HWND lower=CreateWindowExW(0,L"edit",L"",WS_CHILD,0,0,8,8,0,0,0,0),upper=CreateWindowExW(0,L"BUTTON",L"",WS_CHILD,0,0,8,8,0,0,0,0);check(lower&&DestroyWindow(lower));check(upper&&DestroyWindow(upper));} // class names are case-insensitive
 {HWND dlg=CreateWindowExW(0,MAKEINTATOM(0x8002),L"",WS_CHILD,0,0,8,8,0,0,0,0),menu=CreateWindowExW(0,MAKEINTATOM(0x8000),L"",WS_CHILD,0,0,8,8,0,0,0,0);check(dlg&&DestroyWindow(dlg));check(menu&&DestroyWindow(menu));} // #32770 and #32768 by fixed atom
 {WNDCLASSEXW dup={};dup.cbSize=sizeof(dup);dup.lpfnWndProc=proc;dup.lpszClassName=L"Edit";SetLastError(0);check(!RegisterClassExW(&dup)&&GetLastError()==ERROR_CLASS_ALREADY_EXISTS);}
 {SetLastError(0);check(!UnregisterClassW(L"Edit",0)&&GetLastError()==ERROR_CLASS_DOES_NOT_EXIST);HWND again=CreateWindowExW(0,L"Edit",L"",WS_CHILD,0,0,8,8,0,0,0,0);check(again&&DestroyWindow(again));} // predefined classes cannot be unregistered
 HWND h=CreateWindowExW(0,MAKEINTATOM(a),L"first",WS_VISIBLE,23,47,320,240,0,0,0,(void*)0x12345678);
 check(h&&created==1);check(GetWindowLongPtrW(h,GWLP_USERDATA)==(LONG_PTR)0x1234567887654321ULL);
 check(SetWindowLongPtrW(h,GWLP_USERDATA,7)==(LONG_PTR)0x1234567887654321ULL);check(GetWindowLongPtrW(h,GWLP_USERDATA)==7);
 if(!failures)OutputDebugStringA("U32C RegisterClassExW/CreateWindowExW/GetWindowLongPtrW roundtrip OK");
 check(SetWindowLongPtrW(h,0,(LONG_PTR)0x76543210abcdef01ULL)==0);check(GetWindowLongPtrW(h,0)==(LONG_PTR)0x76543210abcdef01ULL);
 check(GetWindowLongA(h,0)==(LONG)0xabcdef01);SetLastError(0);check(GetWindowLongPtrW(h,12)==0&&GetLastError()==ERROR_INVALID_INDEX);
 check(!UnregisterClassW(wc.lpszClassName,0)&&GetLastError()==ERROR_CLASS_HAS_WINDOWS);
 check(SetPropW(h,L"CaseSensitive",(HANDLE)0x1234));check(GetPropA(h,"CaseSensitive")== (HANDLE)0x1234);check(GetPropW(h,L"casesensitive")== (HANDLE)0x1234);
 check(SetPropW(h,MAKEINTATOM(123),(HANDLE)0x5678));check(GetPropW(h,MAKEINTATOM(123))==(HANDLE)0x5678);
 ATOM prop=uwph_atom_add(L"AtomProperty");check(prop>=0xc000);check(uwph_atom_find(L"atomproperty")==prop);check(SetPropW(h,MAKEINTATOM(prop),(HANDLE)0x7777));check(GetPropW(h,L"AtomProperty")== (HANDLE)0x7777);check(RemovePropW(h,L"atomproperty")== (HANDLE)0x7777);check(!uwph_atom_delete(prop));
 check(RemovePropW(h,L"CaseSensitive")== (HANDLE)0x1234);check(!GetPropW(h,L"CaseSensitive"));
 check(SetWindowLongPtrW(h,GWLP_WNDPROC,(LONG_PTR)subclass)==(LONG_PTR)proc);check(SendMessageW(h,WM_APP,0,0)==42);check(GetWindowLongPtrW(h,GWLP_WNDPROC)==(LONG_PTR)subclass);
 SetLastError(0);check(!GetWindowLongA(h,GWLP_WNDPROC)&&GetLastError()==ERROR_INVALID_INDEX);
 // CallWindowProcA: a null procedure returns 0; the caller's ANSI buffer reaches each procedure unchanged (Wine 11.23), DefWindowProcA converts itself.
 check(CallWindowProcA(nullptr,h,WM_APP,0,0)==0);
 check(CallWindowProcA(DefWindowProcA,h,WM_SETTEXT,0,(LPARAM)"abc")==TRUE&&CallWindowProcA(DefWindowProcA,h,WM_GETTEXTLENGTH,0,0)==3);
 check(CallWindowProcW(DefWindowProcW,h,WM_SETTEXT,0,(LPARAM)L"ab")==TRUE&&CallWindowProcW(DefWindowProcW,h,WM_GETTEXTLENGTH,0,0)==2);
 {const char ansi[]="abc";
  WNDCLASSA ca={};ca.lpfnWndProc=ansiProc;ca.lpszClassName="u32cCwpAnsi";check(RegisterClassA(&ca));
  HWND ah=CreateWindowExA(0,"u32cCwpAnsi","",0,0,0,10,10,0,0,0,0);check(ah);
  check(CallWindowProcA(recordW,ah,WM_APP+1,0,(LPARAM)ansi)==0x57&&recordedParam==(LPARAM)ansi); // ANSI window, Unicode procedure
  check(SetWindowLongPtrW(ah,GWLP_WNDPROC,(LONG_PTR)recordW)!=0);                                // ANSI window subclassed with a Unicode procedure
  check(CallWindowProcA(recordW,ah,WM_APP+2,0,(LPARAM)ansi)==0x57&&recordedParam==(LPARAM)ansi);
  check(CallWindowProcA(recordA,h,WM_APP+1,0,(LPARAM)ansi)==0x41&&recordedParam==(LPARAM)ansi);  // Unicode window, ANSI procedure
  check(DestroyWindow(ah));check(UnregisterClassA("u32cCwpAnsi",0));}
 HWND child=CreateWindowExW(0,wc.lpszClassName,L"child",WS_CHILD|WS_VISIBLE,2,3,10,20,h,(HMENU)77,0,(void*)0x12345678);check(child&&GetParent(child)==h&&GetDlgItem(h,77)==child);check(SetDlgItemTextW(h,77,L"child text"));
 check(GetAncestor(child,GA_PARENT)==h&&GetAncestor(child,GA_ROOT)==h&&GetAncestor(child,GA_ROOTOWNER)==h&&GetAncestor(h,GA_PARENT)==GetDesktopWindow()&&GetAncestor(h,GA_ROOT)==h);
 {MSG dm={};dm.hwnd=child;check(!IsDialogMessageW(h,&dm));SetLastError(0);check(!CreateDialogParamW(0,MAKEINTRESOURCEW(1),h,nullptr,0)&&GetLastError()==ERROR_NOT_SUPPORTED);check(!CheckDlgButton(h,9999,BST_CHECKED)&&IsDlgButtonChecked(h,9999)==0);}
 POINT cp={0,0};check(ClientToScreen(child,&cp)&&cp.x==25&&cp.y==50);
 POINT mp[2]={{0,0},{1,1}};check(MapWindowPoints(child,0,mp,2)==MAKELONG(25,50)&&mp[0].x==25&&mp[0].y==50&&mp[1].x==26&&mp[1].y==51);
 check(MapWindowPoints(0,h,mp,1)==MAKELONG(-23,-47)&&mp[0].x==2&&mp[0].y==3);
 check(GetWindow(h,GW_CHILD)==child&&GetTopWindow(h)==child&&!GetWindow(child,GW_HWNDNEXT)&&!GetWindow(child,GW_HWNDPREV));
 check(GetWindow(child,GW_HWNDFIRST)==child&&!GetWindow(child,GW_OWNER)&&GetTopWindow(0)==h&&GetWindow(h,GW_HWNDFIRST)==h);
 {RECT a={1,2,3,4},b={1,2,3,4},c={1,2,3,5};check(EqualRect(&a,&b)&&!EqualRect(&a,&c));}
 {WCHAR text[32];check(wsprintfW(text,L"%d-%s",7,L"x")==3&&!lstrcmpW(text,L"7-x"));check(*CharNextW(L"ab")==L'b');}
 check(GetClassLongPtrW(h,GCLP_WNDPROC)==(ULONG_PTR)proc&&GetClassLongPtrW(h,GCL_CBCLSEXTRA)==8);
 check(SetClassLongPtrW(h,0,0x55)==0&&GetClassLongPtrW(h,0)==0x55);
 {DWORD_PTR result=7;check(SendMessageTimeoutW(h,WM_APP,0,0,SMTO_NORMAL,100,&result)&&result==42);}
 SetLastError(0);check(!GetClassLongPtrW(h,4)&&GetLastError()==ERROR_INVALID_INDEX);
 check(IsWindow(h)&&IsWindowVisible(h)&&!IsIconic(h));check(ShowWindow(h,SW_HIDE));check(!IsWindowVisible(h)&&!IsWindowVisible(child));check(!ShowWindow(h,SW_SHOW));
 POINT p={1,2};check(ClientToScreen(h,&p)&&p.x==24&&p.y==49);check(ScreenToClient(h,&p)&&p.x==1&&p.y==2);
 RECT r={};check(GetClientRect(h,&r)&&r.right==320&&r.bottom==240);check(GetWindowRect(h,&r)&&r.left==23&&r.top==47&&r.right==343);
 check(SetWindowTextW(h,L"changed"));WCHAR title[16];check(SendMessageW(h,WM_GETTEXT,16,(LPARAM)title)==7&&title[0]==L'c');
 check(MoveWindow(h,3,4,123,234,FALSE));check(GetWindowRect(h,&r)&&r.left==3&&r.bottom==238);
 int n=0;check(EnumWindows(count,(LPARAM)&n)&&n>=1);
 RECT x={1,2,5,6},y={};check(CopyRect(&y,&x)&&y.left==1);check(PtInRect(&x,POINT{1,2})&&!PtInRect(&x,POINT{5,6}));check(OffsetRect(&y,2,3)&&y.left==3&&y.top==5);
 check(InflateRect(&y,1,1)&&y.left==2);check(UnionRect(&r,&x,&y)&&r.left==1&&r.bottom==10);
 check(DestroyWindow(h)&&destroyed==2&&!IsWindow(child));check(!IsWindow(h));SetLastError(0);check(!GetWindowLongPtrW(h,GWLP_USERDATA)&&GetLastError()==ERROR_INVALID_WINDOW_HANDLE);
 // A framed window: its client area is the window minus the frame that
 // AdjustWindowRectEx adds, so "client + frame" sizing round-trips.
 {RECT want={0,0,1280,720};check(AdjustWindowRectEx(&want,WS_OVERLAPPEDWINDOW,FALSE,0)&&want.left<0&&want.top<want.left);
  HWND framed=CreateWindowExW(0,MAKEINTATOM(a),L"framed",WS_OVERLAPPEDWINDOW,10,20,want.right-want.left,want.bottom-want.top,0,0,0,(void*)0x12345678);
  RECT fr={};check(framed&&GetClientRect(framed,&fr)&&fr.right==1280&&fr.bottom==720);
  POINT fp={0,0};check(ClientToScreen(framed,&fp)&&fp.x==10-want.left&&fp.y==20-want.top);check(ScreenToClient(framed,&fp)&&!fp.x&&!fp.y);
  check(GetWindowRect(framed,&fr)&&fr.left==10&&fr.top==20&&fr.right-fr.left==want.right-want.left);
  sizedParam=0;sizeMessages=moveMessages=0;check(SetWindowPos(framed,0,0,0,want.right-want.left+100,want.bottom-want.top,SWP_NOMOVE|SWP_NOZORDER)&&sizedParam==MAKELPARAM(1380,720)&&sizeMessages==1);
  check(ShowWindow(framed,SW_SHOW)==FALSE&&sizeMessages==2&&moveMessages==1);
  check(DestroyWindow(framed));}
 {HWND first=CreateWindowExW(0,MAKEINTATOM(a),L"first active",WS_VISIBLE,0,0,100,80,0,0,0,(void*)0x12345678);
  HWND next=CreateWindowExW(0,MAKEINTATOM(a),L"next visible",WS_VISIBLE,0,0,100,80,0,0,0,(void*)0x12345678);
  check(first&&next);check(GetForegroundWindow()==first);check(DestroyWindow(first));check(GetForegroundWindow()==next&&GetActiveWindow()==next&&GetFocus()==next);
  check(ShowWindow(next,SW_HIDE)&&!GetForegroundWindow());
  HWND shown=CreateWindowExW(0,MAKEINTATOM(a),L"shown by pos",0,0,0,100,80,0,0,0,(void*)0x12345678);
  check(shown&&!GetForegroundWindow());
  check(SetWindowPos(shown,0,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_SHOWWINDOW));
  check(GetForegroundWindow()==shown&&GetActiveWindow()==shown&&GetFocus()==shown);check(DestroyWindow(next)&&DestroyWindow(shown));}
 check(UnregisterClassW(wc.lpszClassName,0));check(!CreateWindowExW(0,MAKEINTATOM(a),0,0,0,0,1,1,0,0,0,0));
 wc.lpszClassName=L"U32cReject";wc.lpfnWndProc=reject;check(RegisterClassExW(&wc)!=0);check(!CreateWindowExW(0,wc.lpszClassName,0,0,0,0,1,1,0,0,0,0));check(rejectedDestroyed==1&&rejectedCreated==0);check(UnregisterClassW(wc.lpszClassName,0));
 {USEROBJECTFLAGS flags{};DWORD n=0;WCHAR station[16]{};HWINSTA ws=GetProcessWindowStation();
  check(ws&&GetUserObjectInformationW(ws,UOI_FLAGS,&flags,sizeof flags,&n)&&n==sizeof flags&&(flags.dwFlags&WSF_VISIBLE));
  check(GetUserObjectInformationW(ws,UOI_NAME,station,sizeof station,&n)&&n==16&&!lstrcmpW(station,L"WinSta0"));
  check(!GetUserObjectInformationW(ws,UOI_NAME,station,4,&n)&&GetLastError()==ERROR_INSUFFICIENT_BUFFER&&n==16);
  check(GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()),UOI_FLAGS,&flags,sizeof flags,&n)&&!(flags.dwFlags&WSF_VISIBLE));
  check(!GetUserObjectInformationW((HANDLE)h,UOI_FLAGS,&flags,sizeof flags,&n)&&GetLastError()==ERROR_INVALID_HANDLE);}
 HMONITOR monitor=MonitorFromWindow(h,MONITOR_DEFAULTTOPRIMARY);MONITORINFO mi={sizeof(mi)};check(GetMonitorInfoW(monitor,&mi)&&mi.rcMonitor.right==1920);check(GetSystemMetrics(SM_CMONITORS)==1);check(IsWindow(GetDesktopWindow()));
 {RECT onScreen={0,0,1,1},offScreen={3000,3000,3100,3100};HMONITOR fromRect=MonitorFromRect(&onScreen,0);check(fromRect==monitor&&!MonitorFromRect(&offScreen,0));MONITORINFOEXA info{};info.cbSize=sizeof(info);check(GetMonitorInfoA(fromRect,&info)&&info.rcMonitor.right==1920&&!lstrcmpA(info.szDevice,"\\\\.\\DISPLAY1"));}
 check(AllowSetForegroundWindow(ASFW_ANY));
 // item 44: input/cursor/focus
 WNDCLASSEXW wc2={};wc2.cbSize=sizeof(wc2);wc2.lpfnWndProc=proc;wc2.lpszClassName=L"U32cItem44";
 check(RegisterClassExW(&wc2)!=0);HWND h2=CreateWindowExW(0,wc2.lpszClassName,L"focus",WS_VISIBLE,0,0,10,10,0,0,0,(void*)0x12345678);check(h2!=0);
 // The first visible top-level window is activated, as Windows does (Unity ignores pads otherwise).
 check(GetForegroundWindow()==h2&&GetActiveWindow()==h2&&GetFocus()==h2);
 check(SetFocus(0)==h2&&!GetFocus());check(SetFocus(h2)==0&&GetFocus()==h2);
 check(SetForegroundWindow(h2)&&GetForegroundWindow()==h2&&GetActiveWindow()==h2);
 check(!SetCapture(0));check(SetCapture(h2)==0);check(ReleaseCapture());
 check(!(GetAsyncKeyState('A')&0x8000));uwph_u32c_key_event('A',TRUE);
 {SHORT s=GetAsyncKeyState('A');check((s&0x8000)&&(s&1));}check(!(GetAsyncKeyState('A')&1));check(GetKeyState('A')&0x8000);
 uwph_u32c_key_event('A',FALSE);check(!(GetAsyncKeyState('A')&0x8000));check(!(GetKeyState('A')&0x8000));
 // SendInput: keys reach the key table; absolute mouse moves map 0..65535 to the desktop; Unicode keystrokes are refused.
 {INPUT in[2]={};in[0].type=INPUT_KEYBOARD;in[0].ki.wVk='B';in[1].type=INPUT_MOUSE;in[1].mi.dx=32768;in[1].mi.dy=32768;in[1].mi.dwFlags=MOUSEEVENTF_MOVE|MOUSEEVENTF_ABSOLUTE;
  check(SendInput(2,in,sizeof(INPUT))==2&&(GetAsyncKeyState('B')&0x8000));
  POINT pt;check(GetCursorPos(&pt)&&pt.x==GetSystemMetrics(SM_CXSCREEN)/2&&pt.y==GetSystemMetrics(SM_CYSCREEN)/2);
  in[0].ki.dwFlags=KEYEVENTF_KEYUP;check(SendInput(1,in,sizeof(INPUT))==1&&!(GetAsyncKeyState('B')&0x8000));
  in[0].ki.dwFlags=KEYEVENTF_UNICODE;in[0].ki.wVk=0;in[0].ki.wScan='x';SetLastError(0);check(SendInput(1,in,sizeof(INPUT))==0&&GetLastError()==ERROR_NOT_SUPPORTED);
  SetLastError(0);check(SendInput(1,in,sizeof(INPUT)-1)==0&&GetLastError()==ERROR_INVALID_PARAMETER);}
 {char layout[KL_NAMELENGTH]={};check(GetKeyboardLayoutNameA(layout)&&!lstrcmpA(layout,"00000409"));}
 // SendInput and the launcher feed are one path: same target (focus, then
 // foreground, then the presenting window), lParams, system keys, sides, mirror.
 {WNDCLASSW fc={};fc.lpfnWndProc=enableProbeProc;fc.lpszClassName=L"u32cfeed";check(RegisterClassW(&fc));
  HWND fw=CreateWindowExW(0,L"u32cfeed",L"",0,0,0,640,360,0,0,0,0);check(fw);SetFocus(0);check(SetForegroundWindow(fw));
  enableProbed=false;enableDone=nullptr;enableThread=nullptr;
  check(!EnableWindow(fw,FALSE)&&EnableWindow(fw,TRUE));
  check(enableThread&&WaitForSingleObject(enableThread,2000)==WAIT_OBJECT_0);
  if(enableThread)CloseHandle(enableThread);if(enableDone)CloseHandle(enableDone);
  uwph_u32c_input_set_fallback(fw);MSG fm;while(PeekMessageW(&fm,fw,0,0,PM_REMOVE)){}
  check(uwph_u32c_input_totals(&beforeInput));
  check(uwph_u32c_synthetic_key('S',0x1F,FALSE,TRUE,1));check(uwph_u32c_synthetic_key('S',0x1F,FALSE,FALSE,1));
  check(uwph_u32c_input_totals(&afterInput)&&afterInput.keyboard_events==beforeInput.keyboard_events&&afterInput.input_sequence==beforeInput.input_sequence);
  uwph_u32c_synthetic_release_all();
  check(uwph_u32c_input_key('Q',0x10,FALSE,TRUE,1));check(uwph_u32c_input_totals(&afterInput)&&afterInput.keyboard_events==beforeInput.keyboard_events+1);
  check(uwph_u32c_input_key('Q',0x10,FALSE,FALSE,1));check(uwph_u32c_input_totals(&afterInput)&&afterInput.keyboard_events==beforeInput.keyboard_events+2);
  while(PeekMessageW(&fm,fw,0,0,PM_REMOVE)){}
  check(uwph_u32c_input_key(VK_SHIFT,0x2A,FALSE,TRUE,1));check(uwph_u32c_input_key(VK_SHIFT,0x36,FALSE,TRUE,1));
  check(uwph_u32c_input_totals(&beforeInput)&&beforeInput.keys[0x2A]&&beforeInput.keys[0x36]);
  uwph_u32c_input_release_all();
  check(uwph_u32c_input_totals(&afterInput)&&!afterInput.keys[0x2A]&&!afterInput.keys[0x36]);
  while(PeekMessageW(&fm,fw,0,0,PM_REMOVE)){}
  INPUT k={};k.type=INPUT_KEYBOARD;k.ki.wVk='B';check(SendInput(1,&k,sizeof k)==1);
  check(PeekMessageW(&fm,fw,0,0,PM_REMOVE)&&fm.message==WM_KEYDOWN&&fm.wParam=='B'&&fm.lParam==LPARAM(1|(0x30<<16)));
  k.ki.dwFlags=KEYEVENTF_KEYUP;check(SendInput(1,&k,sizeof k)==1&&PeekMessageW(&fm,fw,0,0,PM_REMOVE)&&fm.message==WM_KEYUP&&(fm.lParam&0xC0000000)==0xC0000000);
  INPUT alt[2]={};alt[0].type=alt[1].type=INPUT_KEYBOARD;alt[0].ki.wVk=VK_MENU;alt[1].ki.wVk='F';check(SendInput(2,alt,sizeof(INPUT))==2);
  check((GetKeyState(VK_LMENU)&0x8000)&&(GetKeyState(VK_MENU)&0x8000));
  check(PeekMessageW(&fm,fw,0,0,PM_REMOVE)&&fm.message==WM_SYSKEYDOWN&&fm.wParam==VK_MENU);
  check(PeekMessageW(&fm,fw,0,0,PM_REMOVE)&&fm.message==WM_SYSKEYDOWN&&fm.wParam=='F'&&(fm.lParam&(1<<29)));
  check(uwph_u32c_input_totals(&beforeInput));
  uwph_u32c_input_release_all();check(!(GetAsyncKeyState('F')&0x8000)&&!(GetKeyState(VK_LMENU)&0x8000)); // one mirror
  check(uwph_u32c_input_totals(&afterInput)&&afterInput.keyboard_events==beforeInput.keyboard_events);
  while(PeekMessageW(&fm,fw,0,0,PM_REMOVE)){}
  INPUT m={};m.type=INPUT_MOUSE;m.mi.dx=m.mi.dy=32768;m.mi.dwFlags=MOUSEEVENTF_MOVE|MOUSEEVENTF_ABSOLUTE|MOUSEEVENTF_LEFTDOWN;check(SendInput(1,&m,sizeof m)==1);
  check(PeekMessageW(&fm,fw,0,0,PM_REMOVE)&&fm.message==WM_LBUTTONDOWN&&(fm.wParam&MK_LBUTTON));
  check(PeekMessageW(&fm,fw,0,0,PM_REMOVE)&&fm.message==WM_MOUSEMOVE&&(fm.wParam&MK_LBUTTON));
  m.mi.dwFlags=MOUSEEVENTF_LEFTUP;check(SendInput(1,&m,sizeof m)==1&&PeekMessageW(&fm,fw,0,0,PM_REMOVE)&&fm.message==WM_LBUTTONUP);
  check(uwph_u32c_input_totals(&beforeInput));m.mi.dwFlags=MOUSEEVENTF_LEFTDOWN;check(SendInput(1,&m,sizeof m)==1);
  check(uwph_u32c_input_totals(&afterInput)&&afterInput.mouse_events==beforeInput.mouse_events);
  while(PeekMessageW(&fm,fw,0,0,PM_REMOVE)){}
  check(uwph_u32c_input_pointer(10,10,640,360,MK_LBUTTON));
  check(uwph_u32c_input_totals(&afterInput)&&afterInput.mouse_events==beforeInput.mouse_events+1);
  check(PeekMessageW(&fm,fw,0,0,PM_REMOVE)&&fm.message==WM_LBUTTONDOWN);
  while(PeekMessageW(&fm,fw,0,0,PM_REMOVE)){}
  check(uwph_u32c_input_pointer(10,10,640,360,0));
  check(uwph_u32c_input_totals(&afterInput)&&afterInput.mouse_events==beforeInput.mouse_events+2);
  m.mi.dwFlags=MOUSEEVENTF_LEFTUP;check(SendInput(1,&m,sizeof m)==1);
  check(uwph_u32c_input_totals(&afterInput)&&afterInput.mouse_events==beforeInput.mouse_events+2);
  while(PeekMessageW(&fm,fw,0,0,PM_REMOVE)){}
  check(uwph_u32c_input_key('Q',0x10,FALSE,TRUE,1)&&(GetAsyncKeyState('Q')&0x8000));uwph_u32c_input_release_all();check(!(GetAsyncKeyState('Q')&0x8000));
   while(PeekMessageW(&fm,fw,0,0,PM_REMOVE)){}
   // RawInput: keyboard and mouse WM_INPUT, GetRawInputData, GetRawInputBuffer, RIDEV_NOLEGACY, GetQueueStatus.
   {RAWINPUTDEVICE rids[2]={{1,6,RIDEV_NOLEGACY,fw},{1,2,RIDEV_NOLEGACY,fw}};
    check(RegisterRawInputDevices(rids,2,sizeof(RAWINPUTDEVICE)));
    INPUT rk={};rk.type=INPUT_KEYBOARD;rk.ki.wVk='R';rk.ki.wScan=0x13;
    check(SendInput(1,&rk,sizeof(INPUT))==1&&(GetAsyncKeyState('R')&0x8000));
    check((GetQueueStatus(QS_RAWINPUT)&QS_RAWINPUT)!=0);
    check(PeekMessageW(&fm,fw,0,0,PM_REMOVE)&&fm.message==WM_INPUT&&fm.wParam==RIM_INPUT);
    check(!PeekMessageW(&fm,fw,0,0,PM_REMOVE)); // RIDEV_NOLEGACY suppressed WM_KEYDOWN
    UINT rsz=0;
    check(GetRawInputData((HRAWINPUT)fm.lParam,RID_INPUT,0,&rsz,sizeof(RAWINPUTHEADER))==0&&rsz==sizeof(RAWINPUTHEADER)+sizeof(RAWKEYBOARD));
    RAWINPUT ri={};check(GetRawInputData((HRAWINPUT)fm.lParam,RID_INPUT,&ri,&rsz,sizeof(RAWINPUTHEADER))==sizeof(RAWINPUTHEADER)+sizeof(RAWKEYBOARD));
    check(ri.header.dwType==RIM_TYPEKEYBOARD&&ri.data.keyboard.VKey=='R'&&ri.data.keyboard.MakeCode==0x13&&ri.data.keyboard.Message==WM_KEYDOWN);
    RID_DEVICE_INFO rdi={};UINT rdiSz=sizeof(rdi);
    check(GetRawInputDeviceInfoW(ri.header.hDevice,RIDI_DEVICEINFO,&rdi,&rdiSz)==sizeof(rdi)&&rdi.dwType==RIM_TYPEKEYBOARD);
    rk.ki.dwFlags=KEYEVENTF_KEYUP;check(SendInput(1,&rk,sizeof(INPUT))==1&&PeekMessageW(&fm,fw,0,0,PM_REMOVE)&&fm.message==WM_INPUT);
    while(PeekMessageW(&fm,fw,0,0,PM_REMOVE)){}
    INPUT rm={};rm.type=INPUT_MOUSE;rm.mi.dx=15;rm.mi.dy=-10;rm.mi.dwFlags=MOUSEEVENTF_MOVE|MOUSEEVENTF_LEFTDOWN;
    check(SendInput(1,&rm,sizeof(INPUT))==1);
    check(PeekMessageW(&fm,fw,0,0,PM_REMOVE)&&fm.message==WM_INPUT);
    check(!PeekMessageW(&fm,fw,0,0,PM_REMOVE)); // RIDEV_NOLEGACY suppressed WM_LBUTTONDOWN/WM_MOUSEMOVE
    rsz=sizeof(ri);check(GetRawInputData((HRAWINPUT)fm.lParam,RID_INPUT,&ri,&rsz,sizeof(RAWINPUTHEADER))==sizeof(RAWINPUTHEADER)+sizeof(RAWMOUSE));
    check(ri.header.dwType==RIM_TYPEMOUSE&&ri.data.mouse.lLastX==15&&ri.data.mouse.lLastY==-10&&(ri.data.mouse.usButtonFlags&RI_MOUSE_LEFT_BUTTON_DOWN));
    rdiSz=sizeof(rdi);check(GetRawInputDeviceInfoW(ri.header.hDevice,RIDI_DEVICEINFO,&rdi,&rdiSz)==sizeof(rdi)&&rdi.dwType==RIM_TYPEMOUSE);
    char mname[128]={};UINT mnameSz=sizeof(mname);
    check(GetRawInputDeviceInfoA(ri.header.hDevice,RIDI_DEVICENAME,mname,&mnameSz)>0&&mname[0]=='\\');
    rm.mi.dx=0;rm.mi.dy=0;rm.mi.dwFlags=MOUSEEVENTF_LEFTUP|MOUSEEVENTF_WHEEL;rm.mi.mouseData=DWORD(-120);
    check(SendInput(1,&rm,sizeof(INPUT))==1);
    // Test GetRawInputBuffer on the queued packet(s).
    BYTE rbuf[256]={};UINT rbufSz=sizeof(rbuf);
    // Earlier packets left the queue through PeekMessage: only left-up and the wheel remain.
    check(GetRawInputBuffer((PRAWINPUT)rbuf,&rbufSz,sizeof(RAWINPUTHEADER))==2);
    check(!PeekMessageW(&fm,fw,0,0,PM_REMOVE));
    // Relative SendInput reports its own dx/dy to raw input even after SetCursorPos moved the cursor.
    SetCursorPos(300,200);
    rm.mi.dx=7;rm.mi.dy=-3;rm.mi.dwFlags=MOUSEEVENTF_MOVE;rm.mi.mouseData=0;
    check(SendInput(1,&rm,sizeof(INPUT))==1&&PeekMessageW(&fm,fw,0,0,PM_REMOVE)&&fm.message==WM_INPUT);
    rsz=sizeof(ri);check(GetRawInputData((HRAWINPUT)fm.lParam,RID_INPUT,&ri,&rsz,sizeof(RAWINPUTHEADER))==sizeof(RAWINPUTHEADER)+sizeof(RAWMOUSE));
    check(ri.data.mouse.lLastX==7&&ri.data.mouse.lLastY==-3);
    check(!PeekMessageW(&fm,fw,0,0,PM_REMOVE));
    rids[0].dwFlags=RIDEV_REMOVE;rids[0].hwndTarget=0;rids[1].dwFlags=RIDEV_REMOVE;rids[1].hwndTarget=0;
    check(RegisterRawInputDevices(rids,2,sizeof(RAWINPUTDEVICE)));
    uwph_u32c_input_release_all();SetCursorPos(960,540);}
   uwph_u32c_input_set_fallback(0);while(PeekMessageW(&fm,fw,0,0,PM_REMOVE)){}check(DestroyWindow(fw));check(UnregisterClassW(fc.lpszClassName,0));}
 // ANSI class and messages over the W records: window text converts, posted messages pass through.
 {WNDCLASSA ac={};ac.lpfnWndProc=ansiProc;ac.lpszClassName="u32cansi";check(RegisterClassA(&ac));
  HWND ah=CreateWindowExA(0,"u32cansi","",0,0,0,10,10,0,0,0,0);check(ah);
  check(SendMessageA(ah,WM_SETTEXT,0,(LPARAM)"ansi text"));char text[32]={};
  check(SendMessageA(ah,WM_GETTEXT,sizeof text,(LPARAM)text)==9&&!lstrcmpA(text,"ansi text"));
  char small[5]={};check(SendMessageA(ah,WM_GETTEXT,sizeof small,(LPARAM)small)==4&&!lstrcmpA(small,"ansi"));
  check(SetWindowTextW(ah,L"wide text"));WCHAR wtext[32]={};check(SendMessageW(ah,WM_GETTEXT,32,(LPARAM)wtext)==9&&!lstrcmpW(wtext,L"wide text"));
  check(SendMessageA(ah,WM_GETTEXT,sizeof text,(LPARAM)text)==9&&!lstrcmpA(text,"wide text"));
  WCHAR wsmall[5]={};check(SendMessageW(ah,WM_GETTEXT,5,(LPARAM)wsmall)==4&&!lstrcmpW(wsmall,L"wide"));
  check(PostMessageA(ah,WM_USER+5,7,9));MSG am;check(PeekMessageA(&am,ah,WM_USER+5,WM_USER+5,PM_REMOVE)&&am.wParam==7&&am.lParam==9);
  check(!IsWindowUnicode(ah));HDC adc=GetDC(ah);check(adc&&WindowFromDC(adc)==ah);ReleaseDC(ah,adc);check(!WindowFromDC(adc));
  check(DestroyWindow(ah));check(UnregisterClassA("u32cansi",0));}
 check(SetProcessDPIAware()&&SetProcessDPIAware());
 // DPI awareness contexts (SDL3/Unity probe these at runtime). The process has
 // already chosen SYSTEM_AWARE above, so the thread reports it, flagged.
 check(IsProcessDPIAware());
 DPI_AWARENESS_CONTEXT processContext=GetThreadDpiAwarenessContext();
 check(processContext==(DPI_AWARENESS_CONTEXT)(UINT_PTR)0x6011);
 check(GetAwarenessFromDpiAwarenessContext(processContext)==DPI_AWARENESS_SYSTEM_AWARE);
 check(GetDpiFromDpiAwarenessContext(processContext)==96);
 check(IsValidDpiAwarenessContext(processContext));
 check(AreDpiAwarenessContextsEqual(processContext,DPI_AWARENESS_CONTEXT_SYSTEM_AWARE));
 check(!AreDpiAwarenessContextsEqual(processContext,DPI_AWARENESS_CONTEXT_UNAWARE));
 check(GetAwarenessFromDpiAwarenessContext((DPI_AWARENESS_CONTEXT)(UINT_PTR)0x1234)==DPI_AWARENESS_INVALID);
 check(!IsValidDpiAwarenessContext((DPI_AWARENESS_CONTEXT)(UINT_PTR)0x1234));
 SetLastError(0);check(!SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_UNAWARE)&&GetLastError()==ERROR_ACCESS_DENIED);
 // A thread override wins; the previous value carries the PROCESS flag because
 // the thread was following the process context. Passing a flagged context
 // back clears the override, as win32u's set_thread_dpi_awareness_context does.
 check(SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)==(DPI_AWARENESS_CONTEXT)(UINT_PTR)0x80006011);
 check(GetThreadDpiAwarenessContext()==(DPI_AWARENESS_CONTEXT)(UINT_PTR)0x22);
 check(GetAwarenessFromDpiAwarenessContext(GetThreadDpiAwarenessContext())==DPI_AWARENESS_PER_MONITOR_AWARE);
 check(SetThreadDpiAwarenessContext((DPI_AWARENESS_CONTEXT)(UINT_PTR)0x80006011)==(DPI_AWARENESS_CONTEXT)(UINT_PTR)0x22);
 check(GetThreadDpiAwarenessContext()==processContext);
 SetLastError(0);check(!SetThreadDpiAwarenessContext((DPI_AWARENESS_CONTEXT)(UINT_PTR)0x1234)&&GetLastError()==ERROR_INVALID_PARAMETER);
 check(GetThreadDpiAwarenessContext()==processContext);
 // No pointer device exists, so no touch handle is ever issued.
 SetLastError(0);check(!GetTouchInputInfo((HTOUCHINPUT)1,0,0,sizeof(TOUCHINPUT))&&GetLastError()==ERROR_CALL_NOT_IMPLEMENTED);
 SetLastError(0);check(!CloseTouchInputHandle((HTOUCHINPUT)1)&&GetLastError()==ERROR_CALL_NOT_IMPLEMENTED);
 UINT32 pointerCount=0xffffffff;check(GetPointerDevices(&pointerCount,0)&&pointerCount==0);
 POINT cp2; check(GetCursorPos(&cp2)&&cp2.x==960&&cp2.y==540);check(SetCursorPos(10,10)&&GetCursorPos(&cp2)&&cp2.x==10&&cp2.y==10);
 RECT clip{0,0,5,5};check(ClipCursor(&clip));check(GetCursorPos(&cp2)&&cp2.x==4&&cp2.y==4);check(ClipCursor(0));
 int shown=ShowCursor(TRUE);check(ShowCursor(FALSE)==shown-1);
 check(MapVirtualKeyW('A',MAPVK_VK_TO_VSC)==0x1E);check(MapVirtualKeyW(0x1E,MAPVK_VSC_TO_VK)=='A');check(MapVirtualKeyW(VK_LEFT,MAPVK_VK_TO_VSC)==0x4B);
 check(MapVirtualKeyA(VK_RETURN,MAPVK_VK_TO_VSC)==0x1C);check(MapVirtualKeyExA(VK_SHIFT,MAPVK_VK_TO_VSC,0)==0x2A);
 WCHAR layoutName[KL_NAMELENGTH];check(GetKeyboardLayout(0)==(HKL)(ULONG_PTR)0x04090409);check(GetKeyboardLayoutNameW(layoutName)&&wstreq(layoutName,L"00000409"));
 int monitors=0;check(EnumDisplayMonitors(0,0,[](HMONITOR,HDC,RECT* r,LPARAM p)->BOOL{++*(int*)p;return r->right==1920;},(LPARAM)&monitors)&&monitors==1);
 DEVMODEW dm={};check(EnumDisplaySettingsW(0,0,&dm)&&dm.dmPelsWidth==1920&&dm.dmPelsHeight==1080);
 // The extended query reports the same mode; index 0 is it, index 1 is past the end.
 DEVMODEW ext={};check(EnumDisplaySettingsExW(0,ENUM_CURRENT_SETTINGS,&ext,0)&&ext.dmPelsWidth==1920&&ext.dmPelsHeight==1080);
 check(EnumDisplaySettingsExW(0,0,&ext,0)&&ext.dmPelsWidth==1920&&ext.dmPelsHeight==1080);check(!EnumDisplaySettingsExW(0,1,&ext,0));
 // Enabled state is the record's own WS_DISABLED bit; ANSI titles truncate to size-1 bytes.
 check(!IsWindowEnabled(0)&&IsWindowEnabled(h2));check(EnableWindow(h2,FALSE)==FALSE&&!IsWindowEnabled(h2));check(EnableWindow(h2,TRUE)&&IsWindowEnabled(h2));
 char ansi[16]={};check(GetWindowTextA(h2,ansi,sizeof ansi)==5&&streq(ansi,"focus"));check(GetWindowTextA(h2,ansi,3)==2&&streq(ansi,"fo"));check(GetWindowTextA(h2,ansi,0)==0);
 DISPLAY_DEVICEA dd={};dd.cb=sizeof(dd);check(EnumDisplayDevicesA(0,0,&dd,0)&&streq(dd.DeviceName,"\\\\.\\DISPLAY1"));check(!EnumDisplayDevicesA(0,1,&dd,0));
 WINDOWPLACEMENT wp={sizeof(wp)};check(GetWindowPlacement(h2,&wp)&&wp.showCmd==SW_SHOWNORMAL&&wp.rcNormalPosition.right==10);
 RAWINPUTDEVICE rid={1,6,0,h2};check(RegisterRawInputDevices(&rid,1,sizeof(rid)));UINT rc=0;
 // The launcher's UI thread publishes the connected pad slots every frame in
 // this same process, so the device list is NOT empty when a pad is connected.
 // These checks take the mask over (uwph_u32c_pads_test makes the launcher's
 // publishes no-ops until uwph_u32c_pads_test_end), which makes the counts below
 // deterministic both on a console with a pad and in CI without one, and keeps
 // them strict: the list must hold exactly one device per set bit of the mask
 // the readers are acting on.
 uwph_u32c_pads_test(0);
 check(uwph_u32c_pads_current()==0);
 check(GetRawInputDeviceList(0,&rc,sizeof(RAWINPUTDEVICELIST))==0&&rc==padbits(0));
 // The launcher publishes every frame in this process. Take the mask over while
 // other threads publish continuously: no publish may land, so the counts below
 // cannot be changed under the test. The publishers store a mask (1) that differs
 // from each take-over below, unpaced, and every take-over is released first:
 // the race is a publisher that already passed the ownership check and stores
 // after the test's snapshot, so holding the mask would close that window after
 // the first iteration and the check would never exercise it.
 hammerStop=0;hammerRuns=0;HANDLE hammers[2];
 for(int i=0;i<2;++i)hammers[i]=CreateThread(0,0,hammerPublisher,0,0,0);
 // Wait until both publishers are scheduled and storing before racing them: the
 // take-over loop is short enough to finish before a new thread ever runs, and a
 // check that never raced the publisher would prove nothing.
 for(int i=0;i<500&&hammerRuns<1000;++i)Sleep(1);
 check(hammerRuns>=1000);
 int races=0;
 for(int i=0;i<200000;++i){
  uwph_u32c_pads_test_end();
  uwph_u32c_pads_test(0);
  if(uwph_u32c_pads_current()!=0)++races;
  uwph_u32c_pads_test_end();
  uwph_u32c_pads_test(0x5);
  if(uwph_u32c_pads_current()!=0x5)++races;
 }
 InterlockedExchange(&hammerStop,1);
 for(int i=0;i<2;++i)if(hammers[i]){WaitForSingleObject(hammers[i],5000);CloseHandle(hammers[i]);}
 check(races==0);
 check(uwph_u32c_pads_current()==0x5);
 // A mask naming a slot that does not exist is refused, not stored. Checked on
 // the test entry, which carries the same range guard as the launcher's; the
 // launcher's own call is dropped here by the ownership above.
 uwph_u32c_pads_test(0);
 uwph_u32c_pads_test(0x10);check(uwph_u32c_pads_current()==0);
 uwph_u32c_pads_test(0xffffffff);check(uwph_u32c_pads_current()==0);
 // A pad the launcher publishes in an XInput slot is one RIM_TYPEHID device
 // (hid/pad_device.h); Unity's legacy joystick enumeration needs exactly this.
 uwph_u32c_pads_test(1);
 check(uwph_u32c_pads_current()==1);
 check(GetRawInputDeviceList(0,&rc,sizeof(RAWINPUTDEVICELIST))==0&&rc==padbits(1));
 RAWINPUTDEVICELIST devs[2]={};rc=2;check(GetRawInputDeviceList(devs,&rc,sizeof(RAWINPUTDEVICELIST))==1&&rc==1&&devs[0].dwType==RIM_TYPEHID);
 rc=0;check(GetRawInputDeviceList(devs,&rc,sizeof(RAWINPUTDEVICELIST))==(UINT)-1&&GetLastError()==ERROR_INSUFFICIENT_BUFFER&&rc==1);
 UINT infoSize=0;check(GetRawInputDeviceInfoW(devs[0].hDevice,RIDI_DEVICEINFO,0,&infoSize)==0&&infoSize==sizeof(RID_DEVICE_INFO));
 RID_DEVICE_INFO deviceInfo={};deviceInfo.cbSize=sizeof(deviceInfo);infoSize=sizeof(deviceInfo);
 check(GetRawInputDeviceInfoW(devs[0].hDevice,RIDI_DEVICEINFO,&deviceInfo,&infoSize)==sizeof(deviceInfo)&&deviceInfo.dwType==RIM_TYPEHID);
 check(deviceInfo.hid.dwVendorId==0x045e&&deviceInfo.hid.dwProductId==0x028e&&deviceInfo.hid.usUsagePage==1&&deviceInfo.hid.usUsage==5);
 WCHAR name[128]={};UINT nameSize=sizeof(name);
 check(GetRawInputDeviceInfoW(devs[0].hDevice,RIDI_DEVICENAME,name,&nameSize)>0&&wscontains(name,L"IG_")&&name[0]=='\\');
 check(GetRawInputDeviceInfoW((HANDLE)0x1234,RIDI_DEVICEINFO,&deviceInfo,&infoSize)==(UINT)-1&&GetLastError()==ERROR_INVALID_HANDLE);
 // Two pads in non-adjacent slots: one device per set bit, in slot order, each
 // answering for its own slot's path, and the count query agreeing with the
 // snapshot. A device whose slot is not published is not a device.
 uwph_u32c_pads_test(0x5);
 check(uwph_u32c_pads_current()==0x5);
 check(GetRawInputDeviceList(0,&rc,sizeof(RAWINPUTDEVICELIST))==0&&rc==padbits(0x5));
 RAWINPUTDEVICELIST two[2]={};rc=2;
 check(GetRawInputDeviceList(two,&rc,sizeof(RAWINPUTDEVICELIST))==2&&rc==2&&two[0].dwType==RIM_TYPEHID&&two[1].dwType==RIM_TYPEHID&&two[0].hDevice!=two[1].hDevice);
 rc=1;check(GetRawInputDeviceList(two,&rc,sizeof(RAWINPUTDEVICELIST))==(UINT)-1&&GetLastError()==ERROR_INSUFFICIENT_BUFFER&&rc==2);
 WCHAR name2[128]={};UINT name2Size=sizeof(name2);
 check(GetRawInputDeviceInfoW(two[1].hDevice,RIDI_DEVICENAME,name2,&name2Size)>0&&wscontains(name2,L"IG_")&&!wstreq(name,name2));
 uwph_u32c_pads_test(0x1);
 check(GetRawInputDeviceList(0,&rc,sizeof(RAWINPUTDEVICELIST))==0&&rc==padbits(0x1));
 check(GetRawInputDeviceInfoW(two[1].hDevice,RIDI_DEVICEINFO,&deviceInfo,&infoSize)==(UINT)-1&&GetLastError()==ERROR_INVALID_HANDLE);
 uwph_u32c_pads_test(0);
 // Hand the mask back before the lock-free check below: that one has to drive
 // the launcher's real publisher, which is a no-op while the test owns the mask.
 uwph_u32c_pads_test_end();
 // The launcher publishes the slot mask every frame from its UI thread, and the
 // record DLL holds its mutex across guest window procedures. Publishing must
 // therefore never wait for that mutex: a guest proc that blocks (on the
 // launcher's dispatcher, say) while the UI thread waits for the mutex would
 // deadlock both. A second thread holds the mutex inside its window proc; the
 // publisher has to answer while it is held.
 {inProc=CreateEventW(0,TRUE,FALSE,0);releaseProc=CreateEventW(0,TRUE,FALSE,0);published=CreateEventW(0,TRUE,FALSE,0);
  check(inProc&&releaseProc&&published);
  HANDLE holder=CreateThread(0,0,holdMutex,0,0,0);check(holder!=0);
  if(holder){
   check(WaitForSingleObject(inProc,5000)==WAIT_OBJECT_0);   // the proc now holds the mutex
   HANDLE publisher=CreateThread(0,0,publishWhileHeld,0,0,0);check(publisher!=0);
   bool answered=publisher&&WaitForSingleObject(published,2000)==WAIT_OBJECT_0;
   SetEvent(releaseProc);                                   // unblock the proc either way
   if(publisher){WaitForSingleObject(publisher,5000);CloseHandle(publisher);}
   WaitForSingleObject(holder,5000);CloseHandle(holder);
   check(answered);
  }
  CloseHandle(inProc);CloseHandle(releaseProc);CloseHandle(published);}
 // With every slot clear the list is empty again, and the mask is handed back so
 // the launcher's next frame publish restores whatever is really connected.
 uwph_u32c_pads_test(0);
 check(uwph_u32c_pads_current()==0);
 check(GetRawInputDeviceList(0,&rc,sizeof(RAWINPUTDEVICELIST))==0&&rc==padbits(0));
 uwph_u32c_pads_test_end();
 // CCD describes the one record display (Unity's display layout needs it).
 UINT32 npath=0,nmode=0;check(GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS,&npath,&nmode)==ERROR_SUCCESS&&npath==1&&nmode==2);
 check(GetDisplayConfigBufferSizes(0,&npath,&nmode)==ERROR_INVALID_PARAMETER);
 DISPLAYCONFIG_PATH_INFO paths[1]={};DISPLAYCONFIG_MODE_INFO modes[2]={};npath=1;nmode=2;
 check(QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS,&npath,paths,&nmode,modes,0)==ERROR_SUCCESS&&npath==1&&modes[0].sourceMode.width==1920);
 check(QueryDisplayConfig(0,0,0,0,0,0)==ERROR_INVALID_PARAMETER);check(DisplayConfigGetDeviceInfo(0)==ERROR_INVALID_PARAMETER);
 // batch 2: clipboard, timers/tracking, dialog/message helpers, metrics, geometry
 check(!CloseClipboard());check(OpenClipboard(h2));check(!OpenClipboard(0)&&GetLastError()==ERROR_ACCESS_DENIED);
 check(!IsClipboardFormatAvailable(CF_TEXT));check(SetClipboardData(CF_TEXT,(HANDLE)0xABCD)==(HANDLE)0xABCD);
 check(IsClipboardFormatAvailable(CF_TEXT));check(GetClipboardData(CF_TEXT)==(HANDLE)0xABCD);
 check(EmptyClipboard());check(!GetClipboardData(CF_TEXT));check(CloseClipboard());check(!CloseClipboard());
 UINT_PTR t1=SetTimer(h2,0,100,0);check(t1!=0);UINT_PTR t2=SetTimer(h2,42,100,0);check(t2==42);
 check(SetTimer(h2,42,200,0)==42);check(KillTimer(h2,42));check(!KillTimer(h2,42));check(KillTimer(h2,t1));
 TRACKMOUSEEVENT tme{sizeof(tme),TME_LEAVE,h2,0};check(TrackMouseEvent(&tme));
 tme.dwFlags=TME_CANCEL;check(TrackMouseEvent(&tme));
 UINT wm=RegisterWindowMessageA("U32cCustomMessage");check(wm>=0xc000);check(RegisterWindowMessageA("u32ccustommessage")==wm);
 HWND item=CreateWindowExW(0,wc2.lpszClassName,L"item",WS_CHILD,0,0,5,5,h2,(HMENU)77,0,(void*)0x12345678);check(item!=0);
 check(SendDlgItemMessageA(h2,77,WM_APP,0,0)==0);check(SetDlgItemTextA(h2,77,"ansi text"));check(DestroyWindow(item));
 DWORD_PTR smResult=0;check(SendMessageTimeoutA(h2,WM_APP+1,5,0,0,0,&smResult));check(smResult==0);
 check(GetCaretBlinkTime()==530);check(GetDoubleClickTime()==500);
 HANDLE desk=GetThreadDesktop(GetCurrentThreadId());check(desk!=0);
 char uoiBuf[32];DWORD uoiNeed=0;check(GetUserObjectInformationA(desk,UOI_NAME,uoiBuf,sizeof(uoiBuf),&uoiNeed)&&streq(uoiBuf,"Default"));
 check(!GetUserObjectInformationA((HANDLE)0x1,UOI_NAME,uoiBuf,sizeof(uoiBuf),&uoiNeed)&&GetLastError()==ERROR_INVALID_HANDLE);
 RECT work{};check(SystemParametersInfoW(SPI_GETWORKAREA,0,&work,0)&&work.right==1920);
 SetLastError(0);check(!SystemParametersInfoW(9999,0,&work,0)&&GetLastError()==ERROR_NOT_SUPPORTED);
 RECT adj{10,10,100,100};check(AdjustWindowRect(&adj,WS_OVERLAPPEDWINDOW,FALSE)&&adj.left<10&&adj.top<10&&adj.right>100);
 check(SetWindowPos(h2,0,5,6,20,30,0));RECT wr{};check(GetWindowRect(h2,&wr)&&wr.left==5&&wr.top==6&&wr.right==25);
 check(SetWindowPos(h2,0,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_HIDEWINDOW));check(!IsWindowVisible(h2));
 check(ValidateRect(h2,0));check(UpdateWindow(h2));check(!ValidateRect((HWND)0x99999,0));
 check(InvalidateRect(h2,0,TRUE));check(InvalidateRect(0,0,FALSE));SetLastError(0);check(!InvalidateRect((HWND)0x99999,0,TRUE)&&GetLastError()==ERROR_INVALID_WINDOW_HANDLE);
 BYTE keyState[256]={};keyState[VK_SHIFT]=0x80;WCHAR tu[4]={};check(ToUnicode('A',0,keyState,tu,4,0)==1&&tu[0]==L'A');
 keyState[VK_SHIFT]=0;check(ToUnicode('A',0,keyState,tu,4,0)==1&&tu[0]==L'a');check(ToUnicode(VK_F1,0,keyState,tu,4,0)==0);
 // batch 3: GetDC/ReleaseDC, standard cursor/icon loading, CreateIconFromResourceEx+LookupIconIdFromDirectoryEx
 {HDC wdc=GetWindowDC(h2);check(wdc&&WindowFromDC(wdc)==h2&&ReleaseDC(h2,wdc)==1);check(GetWindowDC((HWND)0x99999)==0);}
 HDC dc=GetDC(h2);check(dc!=0);check(ReleaseDC(h2,dc)==1);check(ReleaseDC(h2,dc)==0);check(GetDC((HWND)0x99999)==0);
 HCURSOR arrow=LoadCursorA(0,MAKEINTRESOURCEA(32512));check(arrow!=0);check(LoadCursorA(0,MAKEINTRESOURCEA(32512))==arrow);
 check(!LoadCursorA((HINSTANCE)0x1234,MAKEINTRESOURCEA(32512))&&GetLastError()==ERROR_RESOURCE_DATA_NOT_FOUND);
 HICON appIcon=LoadIconA(0,MAKEINTRESOURCEA(32512));check(appIcon!=0);check(LoadIconW(0,MAKEINTRESOURCEW(32512))==appIcon);check(appIcon!=(HICON)arrow);
 HANDLE img=LoadImageW(0,MAKEINTRESOURCEW(32513),IMAGE_CURSOR,0,0,LR_DEFAULTSIZE);check(img&&img!=arrow);
 check(!LoadImageW(0,MAKEINTRESOURCEW(1),IMAGE_BITMAP,0,0,0)&&GetLastError()==ERROR_NOT_SUPPORTED);
 {HANDLE icon=LoadImageW(0,MAKEINTRESOURCEW(32512),IMAGE_ICON,0,0,LR_DEFAULTSIZE);check(icon);
  HANDLE copy=CopyImage(icon,IMAGE_ICON,48,48,0);check(copy&&copy!=icon);
  ICONINFO ci{};check(GetIconInfo((HICON)copy,&ci)&&ci.fIcon&&ci.xHotspot==24&&ci.yHotspot==24);
  HANDLE moved=CopyImage(copy,IMAGE_CURSOR,0,0,LR_COPYDELETEORG);check(moved&&moved!=copy);
  SetLastError(0);check(!DestroyIcon((HICON)copy)&&GetLastError()==ERROR_INVALID_CURSOR_HANDLE); // original deleted
  check(DestroyIcon((HICON)moved));check(DestroyIcon((HICON)icon)); // shared system icon survives LR_COPYDELETEORG
  SetLastError(0);check(!CopyImage(icon,IMAGE_BITMAP,0,0,0)&&GetLastError()==ERROR_NOT_SUPPORTED);
  SetLastError(0);check(!CopyImage((HANDLE)0x4242,IMAGE_ICON,0,0,0)&&GetLastError()==ERROR_INVALID_CURSOR_HANDLE);}
 check(!LoadImageW(0,L"file.cur",IMAGE_CURSOR,0,0,LR_LOADFROMFILE)&&GetLastError()==ERROR_FILE_NOT_FOUND);
 check(DestroyIcon(appIcon));check(DestroyIcon(appIcon)); // shared/system icon destroy is always a TRUE no-op.
 check(!DestroyIcon((HICON)0x7777)&&GetLastError()==ERROR_INVALID_CURSOR_HANDLE);
 BITMAPINFOHEADER bmihdr{};bmihdr.biWidth=16;bmihdr.biHeight=32;BYTE iconBits[sizeof(BITMAPINFOHEADER)];memcpy(iconBits,&bmihdr,sizeof(bmihdr));
 HICON custom=CreateIconFromResourceEx(iconBits,sizeof(iconBits),TRUE,0x00030000,0,0,0);check(custom!=0);
 ICONINFO ii{};check(GetIconInfo(custom,&ii)&&ii.fIcon&&ii.xHotspot==8&&ii.yHotspot==8&&!ii.hbmMask&&!ii.hbmColor);
 check(DestroyIcon(custom));check(!DestroyIcon(custom)&&GetLastError()==ERROR_INVALID_CURSOR_HANDLE); // own (non-shared) handle is actually freed.
 check(!CreateIconFromResourceEx(nullptr,0,TRUE,0,0,0,0)&&GetLastError()==ERROR_INVALID_PARAMETER);
 check(!CreateIconFromResourceEx((BYTE*)"RIFFxxxxACONxxxx",16,TRUE,0x00030000,0,0,0)&&GetLastError()==ERROR_NOT_SUPPORTED);
 #pragma pack(push,1)
 struct DirEntry{BYTE w,h,c,r;WORD planes,bits;DWORD bytes;WORD id;};
 struct Dir{WORD reserved,type,count;DirEntry entries[2];};
 #pragma pack(pop)
 Dir dir{0,1,2,{{16,16,0,0,1,32,0,101},{64,64,0,0,1,32,0,102}}};
 check(LookupIconIdFromDirectoryEx((BYTE*)&dir,TRUE,16,16,0)==101);
 check(LookupIconIdFromDirectoryEx((BYTE*)&dir,TRUE,64,64,0)==102);
 #pragma pack(push,1)
 struct CursorEntry{WORD w,h;WORD planes,bits;DWORD bytes;WORD id;}; // CursorDir2's wWidth/wHeight, not the icon BYTE quad.
 struct CDir{WORD reserved,type,count;CursorEntry entries[2];};
 #pragma pack(pop)
 CDir cdir{0,2,2,{{16,16,1,1,0,201},{64,64,1,1,0,202}}};
 check(LookupIconIdFromDirectoryEx((BYTE*)&cdir,FALSE,20,20,0)==201);
 check(LookupIconIdFromDirectoryEx((BYTE*)&cdir,FALSE,100,100,0)==202);
 CDir emptyCursor{0,2,0,{}};check(LookupIconIdFromDirectoryEx((BYTE*)&emptyCursor,FALSE,20,20,0)==0);
 Dir bad{1,1,1,{{16,16,0,0,1,32,0,1}}};check(LookupIconIdFromDirectoryEx((BYTE*)&bad,TRUE,16,16,0)==0); // idReserved!=0: invalid directory.
 // batch 4: owned-game user32 routes (window queries/placement, find/class/text, capture, menu, keys, clipboard, strings, message boxes)
 {
  HMODULE u32cMod=GetModuleHandleW(L"uwph-u32c.dll");
  if(!u32cMod)u32cMod=GetModuleHandleW(L"user32.dll");
  check(u32cMod!=nullptr);
  test_owned_window_routes(u32cMod);
  test_owned_input_clip_routes();
  test_layout_key_dialog_routes();
  test_owned_resource_msgbox_routes(u32cMod);
 }
 check(DestroyWindow(h2));check(UnregisterClassW(wc2.lpszClassName,0));
 if(failures){OutputDebugStringA("U32C TEST FAILED");return 1;}OutputDebugStringA("U32C TEST PASS class/long/property/geometry/lifecycle");return 42;
}
