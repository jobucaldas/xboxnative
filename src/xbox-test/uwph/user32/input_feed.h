#pragma once
// SPDX-License-Identifier: GPL-3.0-or-later
// Physical CoreWindow input and synthetic SendInput/scripted input keep separate
// edge state even though they publish through the same user32 records.
// Included inside namespace u32c after the window, cursor and message code;
// core.cpp includes corewindow_feed.h at file scope.
static corewindow_input::Feed makeFeed() {
    corewindow_input::Feed f;auto& a=f.api;
    a.key=&uwph_u32c_key_event;a.post=&c_PostMessageW;a.focus=&c_GetFocus;a.foreground=&c_GetForegroundWindow;
    a.is_window=&c_IsWindow;a.client_rect=&c_GetClientRect;a.to_screen=&c_ClientToScreen;a.to_client=&c_ScreenToClient;
    a.set_cursor=&c_SetCursorPos;a.get_cursor=&c_GetCursorPos;
    a.raw_key=&uwph_u32c_raw_key;a.raw_mouse=&uwph_u32c_raw_mouse;
    return f;
}
static corewindow_input::Feed& sharedFeed() { static corewindow_input::Feed feed=makeFeed(); return feed; }
static corewindow_input::Feed& syntheticFeed() { static corewindow_input::Feed feed=makeFeed(); return feed; }
// The launcher's exports below are the hardware feed: while one runs (under
// mutex), raw packets also count toward GameInput's totals (core.cpp).
struct HardwareFeed{HardwareFeed(){hardwareFeed=true;}~HardwareFeed(){hardwareFeed=false;}};
struct SyntheticInputScope{bool previous;SyntheticInputScope():previous(hardwareFeed){hardwareFeed=false;}~SyntheticInputScope(){hardwareFeed=previous;}};
extern "C" BOOL WINAPI uwph_u32c_input_key(UINT vk,UINT scan,BOOL extended,BOOL pressed,UINT repeats){BOOL result;{std::lock_guard<std::recursive_mutex> l(mutex);HardwareFeed feed;result=sharedFeed().key(vk,scan,extended!=FALSE,pressed!=FALSE,repeats);}flush_hardware_totals();return result;}
extern "C" BOOL WINAPI uwph_u32c_input_pointer(double x,double y,double w,double h,UINT pressed){BOOL result;{std::lock_guard<std::recursive_mutex> l(mutex);HardwareFeed feed;result=sharedFeed().pointer(x,y,w,h,pressed);}flush_hardware_totals();return result;}
extern "C" BOOL WINAPI uwph_u32c_input_wheel(double x,double y,double w,double h,int delta,BOOL horizontal){BOOL result;{std::lock_guard<std::recursive_mutex> l(mutex);HardwareFeed feed;result=sharedFeed().wheel(x,y,w,h,delta,horizontal!=FALSE);}flush_hardware_totals();return result;}
extern "C" void WINAPI uwph_u32c_input_release_all(){{std::lock_guard<std::recursive_mutex> l(mutex);{HardwareFeed feed;sharedFeed().release_all();}{SyntheticInputScope synthetic;syntheticFeed().release_all();}}flush_hardware_totals();}
extern "C" BOOL WINAPI uwph_u32c_synthetic_key(UINT vk,UINT scan,BOOL extended,BOOL pressed,UINT repeats){std::lock_guard<std::recursive_mutex> l(mutex);SyntheticInputScope synthetic;return syntheticFeed().key(vk,scan,extended!=FALSE,pressed!=FALSE,repeats);}
extern "C" void WINAPI uwph_u32c_synthetic_release_all(){std::lock_guard<std::recursive_mutex> l(mutex);SyntheticInputScope synthetic;syntheticFeed().release_all();}
extern "C" BOOL WINAPI uwph_u32c_input_totals(uwph_input::Totals* out){if(!out)return FALSE;std::lock_guard<std::mutex> l(hardwareTotalsMutex);*out=hardwareTotals;return TRUE;}
extern "C" void WINAPI uwph_u32c_input_set_fallback(HWND h){std::lock_guard<std::recursive_mutex> l(mutex);sharedFeed().fallback=h;syntheticFeed().fallback=h;}
