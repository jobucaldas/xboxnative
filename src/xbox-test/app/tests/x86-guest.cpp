// SPDX-License-Identifier: GPL-3.0-or-later
// Off-device run of a real i686 CRT program (mingw-built, PE32) through the
// interpreter and the guest OS surface in host/x86/x86_guest.h. The same exe
// runs under Wine (the cross-check): identical stdout and exit code. Usage:
// x86-guest <fixture-crt.exe> [--quiet]
#include <cstdio>
#include <fstream>
#include <iterator>
#include <filesystem>
#include <chrono>
#include "../host/x86/x86_play.h"
#include "../host/x86/x86_file_guard.h"
using namespace x86;
static bool verify_system_info() {
    Memory mem; mem.map(0x1000, 0x2000, PROT_R | PROT_W);
    Host host; Registry reg; Guest guest(mem, host, reg); guest.register_all();
    ThunkTable thunks; Cpu cpu(mem, thunks); cpu.reg[ESP] = 0x2000;
    auto it = reg.map.find({"kernel32.dll", "getsysteminfo"});
    if (it == reg.map.end()) return false;
    mem.w32(cpu.reg[ESP] + 4, 0x1000); it->second.fn(cpu);
    return mem.r32(0x1018) == 586 && mem.r32(0x101c) == 65536;
}
static bool verify_conversion_terminators() {
    Memory mem; mem.map(0x1000, 0x2000, PROT_R | PROT_W);
    Host host; Registry reg; Guest guest(mem, host, reg); guest.register_all();
    ThunkTable thunks; Cpu cpu(mem, thunks); cpu.reg[ESP] = 0x2000;
    mem.w8(0x1000, 'A'); mem.w8(0x1001, 0);
    auto mb = reg.map.find({"kernel32.dll", "multibytetowidechar"});
    auto wc = reg.map.find({"kernel32.dll", "widechartomultibyte"});
    if (mb == reg.map.end() || wc == reg.map.end()) return false;
    auto args = [&](std::initializer_list<uint32_t> values) { unsigned i=0; for (auto v: values) mem.w32(cpu.reg[ESP]+4+4*i++,v); };
    args({1252,0,0x1000,0xffffffffu,0x1100,2});
    if (mb->second.fn(cpu) != 2 || mem.r(0x1100,2) != 'A' || mem.r(0x1102,2) != 0) return false;
    args({1252,0,0x1100,0xffffffffu,0x1200,2,0,0});
    return wc->second.fn(cpu) == 2 && mem.r(0x1200,2) == 'A';
}
static bool verify_cpinfo_layout() {
    Memory mem; mem.map(0x1000, 0x2000, PROT_R | PROT_W);
    Host host; Registry reg; Guest guest(mem, host, reg); guest.register_all();
    ThunkTable thunks; Cpu cpu(mem, thunks); cpu.reg[ESP] = 0x2000;
    auto it = reg.map.find({"kernel32.dll", "getcpinfo"});
    if (it == reg.map.end()) return false;
    for (uint32_t cp : {1252u, 65001u}) {
        mem.w32(cpu.reg[ESP] + 4, cp); mem.w32(cpu.reg[ESP] + 8, 0x1000);
        if (!it->second.fn(cpu) || mem.r32(0x1000) != (cp == 65001 ? 4u : 1u) ||
            mem.r(0x1004, 2) != '?' || mem.r(0x1006, 2) != 0) return false;
    }
    return true;
}
static bool verify_printf_padding() {
    Memory mem; mem.map(0x1000, 0x1000, PROT_R | PROT_W);
    Host host; Registry reg; Guest guest(mem, host, reg);
    mem.w32(0x1000, uint32_t(-42)); mem.w32(0x1004, 42);
    uint32_t ap = 0x1000;
    return guest.format_va("%05d|%#08x", ap) == "-0042|0x00002a";
}
static bool verify_critical_section_routes() {
    Memory mem; mem.map(0x1000, 0x20000, PROT_R | PROT_W); mem.map(TEB_ADDR, 0x1000, PROT_R | PROT_W);
    ThunkTable table; Host host; Registry reg; Guest guest(mem, host, reg); guest.register_all();
    Cpu cpu(mem, table); cpu.reg[ESP] = 0x1f000;
    auto init = reg.map.find({"kernel32.dll", "initializecriticalsectionex"});
    if (init == reg.map.end() || init->second.argc != 3) return false;
    try {
        for (uint32_t i = 0; i < 64; ++i) {
            const uint32_t section = 0x2000 + i * 24;
            mem.w32(cpu.reg[ESP] + 4, section); mem.w32(cpu.reg[ESP] + 8, 0);
            mem.w32(cpu.reg[ESP] + 12, 0x10000000u); // RTL_CRITICAL_SECTION_FLAG_FORCE_DEBUG_INFO
            if (!init->second.fn(cpu) || mem.r32(section + 4) != 0xffffffffu || mem.r32(section + 8) != 0) return false;
            const uint32_t debug = mem.r32(section);
            if (!debug || mem.r32(debug + 4) != section || mem.r32(debug + 8) != debug + 8 ||
                mem.r32(debug + 12) != debug + 8) return false;
            mem.w32(debug + 24, 0x12345678u); // msvcr110!_msvcrt_init_mt_locks writes Spare[0]
            if (mem.r32(debug + 24) != 0x12345678u) return false;
        }
    } catch (const Fault&) { return false; }
    std::fprintf(stderr, "X86-CRITICAL-SECTION PASS: VC110 forced debug records support all 64 CRT locks\n");
    return true;
}
static bool verify_display_routes() {
    Memory mem; mem.map(0x1000, 0x20000, PROT_R | PROT_W | PROT_X); mem.map(TEB_ADDR, 0x1000, PROT_R | PROT_W);
    ThunkTable table; Host host; Registry reg; register_win32(reg, host);
    host.system_metrics=[](int index,int& value) {
        if(index==0){value=1280;return true;}
        if(index==1){value=720;return true;}
        return false;
    };
    Cpu cpu(mem, table); cpu.reg[ESP]=0x1f000; cpu.fs_base=TEB_ADDR;
    auto route = [&](const char* name, unsigned argc, const char* dll="user32.dll") -> Thunk* {
        auto it=reg.map.find({dll,Registry::key_sym(name)});
        if(it==reg.map.end()||it->second.conv!=Conv::Stdcall||it->second.argc!=argc) return nullptr;
        return &it->second;
    };
    auto args = [&](std::initializer_list<uint32_t> values) {
        unsigned i=0; for(uint32_t value:values) mem.w32(cpu.reg[ESP]+4+4*i++,value);
    };
    auto check = [](bool condition,const char* message) {
        if(!condition) std::fprintf(stderr,"X86-DISPLAY FAIL: %s\n",message);
        return condition;
    };
    Thunk* devices=route("EnumDisplayDevicesW",4);
    if(!check(devices!=nullptr,"EnumDisplayDevicesW stdcall argc=4")) return false;
    mem.w32(0x4000,840); args({0,0,0x4000,0});
    if(!check(devices->fn(cpu)==1&&mem.r32(0x4000+324)==1,"DISPLAY_DEVICEW cb=840, StateFlags, and return")) return false;
    if(!check(mem.r(0x4004,2)==92&&mem.r(0x4006,2)==92&&mem.r(0x4004+64,2)=='x',"DISPLAY_DEVICEW name and description fields")) return false;

    Thunk* settings=route("EnumDisplaySettingsW",3);
    Thunk* settings_ex=route("EnumDisplaySettingsExW",4);
    if(!check(settings&&settings_ex,"EnumDisplaySettingsW argc=3 and EnumDisplaySettingsExW argc=4")) return false;
    mem.w32(0x5000+68,220); args({0,0xffffffffu,0x5000});
    if(!check(settings->fn(cpu)==1&&mem.r(0x5000+68,2)==220&&mem.r32(0x5000+72)==0x005c0000u&&
        mem.r32(0x5000+168)==32&&mem.r32(0x5000+172)==1280&&mem.r32(0x5000+176)==720&&mem.r32(0x5000+184)==60,
        "DEVMODEW dmSize=220 and display fields")) return false;
    mem.w32(0x5000+68,219); args({0,0xffffffffu,0x5000,0x40});
    if(!check(settings_ex->fn(cpu)==0,"EnumDisplaySettingsExW rejects undersized DEVMODEW")) return false;
    mem.w32(0x5000+68,220); args({0,0xffffffffu,0x5000,0x40});
    if(!check(settings_ex->fn(cpu)==1,"EnumDisplaySettingsExW four-slot call")) return false;

    Thunk* monitors=route("EnumDisplayMonitors",4);
    Thunk* info=route("GetMonitorInfoW",2);
    if(!check(monitors&&info,"EnumDisplayMonitors argc=4 and GetMonitorInfoW argc=2")) return false;
    const uint8_t callback[]={0x8b,0x44,0x24,0x10,0x3d,0xbe,0xba,0xfe,0xca,0x0f,0x94,0xc0,0x0f,0xb6,0xc0,0xc2,0x10,0x00};
    for(unsigned i=0;i<sizeof(callback);++i) mem.w(0x6000+i,callback[i],1);
    args({0,0,0x6000,0xcafebabeu});
    if(!check(monitors->fn(cpu)==1,"EnumDisplayMonitors passes four callback slots")) return false;
    mem.w32(0x7000,40); mem.w32(0x7028,0xfeedbeefu); args({0xce000001u,0x7000});
    if(!check(info->fn(cpu)==1&&mem.r32(0x700c)==1280&&mem.r32(0x7010)==720&&mem.r32(0x7024)==1&&
        mem.r32(0x7028)==0xfeedbeefu,"MONITORINFO cbSize=40 writes only 40 bytes")) return false;
    mem.w32(0x7000,104); args({0xce000001u,0x7000});
    if(!check(info->fn(cpu)==1&&mem.r(0x7028,2)==92&&mem.r(0x702a,2)==92&&mem.r(0x704c,2)==0,
        "MONITORINFOEXW cbSize=104 writes the 64-WCHAR device field")) return false;

    Thunk* from_window=route("MonitorFromWindow",2);
    Thunk* from_point=route("MonitorFromPoint",3);
    Thunk* from_rect=route("MonitorFromRect",2);
    if(!check(from_window&&from_point&&from_rect,"MonitorFromWindow/Point/Rect stdcall slot counts")) return false;
    args({0x1234,2}); if(!check(from_window->fn(cpu)==0xce000001u,"MonitorFromWindow arguments")) return false;
    args({640,360,2}); if(!check(from_point->fn(cpu)==0xce000001u,"MonitorFromPoint POINT-by-value uses two slots")) return false;
    args({0x7000,2}); if(!check(from_rect->fn(cpu)==0xce000001u,"MonitorFromRect arguments")) return false;
    Thunk* map_key=route("MapVirtualKeyW",2);
    if(!check(map_key!=nullptr,"MapVirtualKeyW argc=2")) return false;
    args({'A',0}); if(!check(map_key->fn(cpu)==0x1e,"MapVirtualKeyW virtual-key to scan-code mapping")) return false;
    Thunk* key_state=route("GetKeyState",1);
    if(!check(key_state!=nullptr,"GetKeyState argc=1")) return false;
    args({0x41}); if(!check(key_state->fn(cpu)==0,"GetKeyState neutral key state")) return false;
    Thunk* load_cursor=route("LoadCursorW",2);
    if(!check(load_cursor!=nullptr,"LoadCursorW argc=2")) return false;
    args({0,0x7f00}); if(!check(load_cursor->fn(cpu)==0u,"LoadCursorW without a host cursor returns NULL, not a token SetCursor rejects")) return false;
    std::fprintf(stderr,"X86-DISPLAY PASS: Win32 display route arity and 840/220/40/104-byte structures\n");
    return true;
}
static bool verify_xinput_routes() {
    Memory mem; mem.map(0x1000, 0x20000, PROT_R | PROT_W); mem.map(TEB_ADDR, 0x1000, PROT_R | PROT_W);
    ThunkTable table; Host host; Registry reg; Guest guest(mem, host, reg); guest.register_all();
    Cpu cpu(mem, table); cpu.reg[ESP]=0x1f000; cpu.fs_base=TEB_ADDR;
    bool saw_set=false, saw_enable=false;
    host.xinput_call=[&](Host::XInputCall& q) {
        q.result=q.kind==Host::XInputCall::Kind::Enable||q.index==1?0:1167;
        if(q.result)return;
        switch(q.kind) {
        case Host::XInputCall::Kind::GetState:
        case Host::XInputCall::Kind::GetStateEx:
            q.output.resize(16);memcpy(q.output.data(),std::array<uint32_t,4>{9,0x1000,0,0}.data(),16);break;
        case Host::XInputCall::Kind::SetState:saw_set=q.input.size()==4&&q.input[0]==0x34;break;
        case Host::XInputCall::Kind::GetCapabilities:
        case Host::XInputCall::Kind::GetCapabilitiesEx:q.output.resize(20);q.output[0]=1;break;
        case Host::XInputCall::Kind::Enable:saw_enable=q.flags==1;break;
        case Host::XInputCall::Kind::GetBatteryInformation:q.result=50;break;
        case Host::XInputCall::Kind::GetKeystroke:q.result=4306;break;
        }
    };
    auto route=[&](const char* dll,const char* name,unsigned argc)->Thunk* {
        auto it=reg.map.find({dll,Registry::key_sym(name)});
        return it!=reg.map.end()&&it->second.argc==argc?&it->second:nullptr;
    };
    for(const char* dll:{"xinput1_3.dll","xinput1_4.dll","xinput9_1_0.dll","xinputuap.dll"}) {
        if(!route(dll,"XInputGetState",2)||!route(dll,"XInputSetState",2)||!route(dll,"XInputGetCapabilities",3)||
           !route(dll,"XInputEnable",1)||!route(dll,"XInputGetBatteryInformation",3)||!route(dll,"XInputGetKeystroke",3))return false;
    }
    auto args=[&](std::initializer_list<uint32_t> values) {unsigned i=0;for(auto value:values)mem.w32(cpu.reg[ESP]+4+4*i++,value);};
    auto* get=route("xinput1_4.dll","XInputGetState",2);args({1,0x3000});
    if(get->fn(cpu)!=0||mem.r32(0x3000)!=9||mem.r32(0x3004)!=0x1000)return false;
    args({0,0x3000});if(get->fn(cpu)!=1167)return false;
    auto* set=route("xinput1_4.dll","XInputSetState",2);mem.w32(0x3100,0x12340034);args({1,0x3100});
    if(set->fn(cpu)!=0||!saw_set)return false;
    auto* caps=route("xinput1_4.dll","XInputGetCapabilities",3);args({1,0,0x3200});
    if(caps->fn(cpu)!=0||mem.r(0x3200,1)!=1)return false;
    auto* enable=route("xinput1_4.dll","XInputEnable",1);args({1});if(enable->fn(cpu)!=0||!saw_enable)return false;
    auto* battery=route("xinput1_4.dll","XInputGetBatteryInformation",3);args({1,0,0x3300});
    if(battery->fn(cpu)!=50)return false;
    auto* key=route("xinput1_4.dll","XInputGetKeystroke",3);args({1,0,0x3400});if(key->fn(cpu)!=4306)return false;
    uint32_t module=guest.load_guest_dll(nullptr,"xinput1_4.dll",table);
    uint32_t ex=guest.get_proc_address(module,100,table);
    const Thunk* ex_thunk=table.at(ex);
    auto ordinal=reg.ordinals.find({"xinput1_4.dll",uint16_t(100)});
    if(!module||!ex_thunk||ex_thunk->name!="XInputGetStateEx"||ex_thunk->argc!=2||ordinal==reg.ordinals.end())return false;
    uint32_t caps_ex=guest.get_proc_address(module,108,table);
    const Thunk* caps_ex_thunk=table.at(caps_ex);
    auto caps_ordinal=reg.ordinals.find({"xinput1_4.dll",uint16_t(108)});
    if(!caps_ex_thunk||caps_ex_thunk->name!="XInputGetCapabilitiesEx"||caps_ex_thunk->argc!=4||caps_ordinal==reg.ordinals.end())return false;
    mem.write_bytes(0x15000,"XInputGetState",15);
    uint32_t named=guest.get_proc_address(module,0x15000,table);
    if(!named||!table.at(named)||table.at(named)->name!="XInputGetState")return false;
    uint32_t uap_mod=guest.load_guest_dll(nullptr,"xinputuap.dll",table);
    if(!uap_mod)return false;
    for(uint16_t ord:{uint16_t(2),uint16_t(3),uint16_t(4),uint16_t(5),uint16_t(7),uint16_t(8),uint16_t(100),uint16_t(108)}) {
        if(guest.get_proc_address(uap_mod,ord,table)!=0||reg.ordinals.find({"xinputuap.dll",ord})!=reg.ordinals.end())return false;
    }
    uint32_t uap_named=guest.get_proc_address(uap_mod,0x15000,table);
    if(!uap_named||!table.at(uap_named)||table.at(uap_named)->name!="XInputGetState")return false;
    std::fprintf(stderr,"X86-XINPUT PASS: 32-bit routes, fake connected/empty slots, LoadLibrary, GetProcAddress ordinals 100/108\n");
    return true;
}
static bool verify_guest_bugbot_routes() {
    Memory mem; mem.map(0x1000, 0x20000, PROT_R | PROT_W); mem.map(TEB_ADDR, 0x1000, PROT_R | PROT_W);
    ThunkTable table; Host host; Registry reg; Guest guest(mem, host, reg); guest.register_all();
    Cpu cpu(mem, table); cpu.reg[ESP] = 0x1f000; cpu.fs_base = TEB_ADDR;
    auto args = [&](std::initializer_list<uint32_t> values) {
        unsigned i=0; for(uint32_t value:values) mem.w32(cpu.reg[ESP]+4+4*i++,value);
    };
    auto route = [&](const char* name) -> Thunk* {
        auto it=reg.map.find({"kernel32.dll",Registry::key_sym(name)});
        return it==reg.map.end()?nullptr:&it->second;
    };
    Thunk* set_heap=route("HeapSetInformation"); Thunk* query_heap=route("HeapQueryInformation");
    if(!set_heap||!query_heap)return false;
    args({0,1,0,0}); if(set_heap->fn(cpu)!=1){std::fprintf(stderr,"guest-route: NULL HeapSetInformation failed\n");return false;}
    args({0,0,0x3000,4,0x3004});
    if(query_heap->fn(cpu)!=1||mem.r32(0x3000)!=2||mem.r32(0x3004)!=4)return false;

    host.nls_call=[](const Host::NlsRequest& request) {
        Host::NlsResponse response{};
        if(request.operation==Host::NlsOperation::LCMapStringW&&(request.flags&0x400u)) {
            response.result=3; response.output={0x41,0x00,0x00};
        }
        return response;
    };
    mem.w(0x4000,'A',2); mem.w32(0x5000,0xccccccccu);
    args({0x0409,0x400,0x4000,1,0x5000,3});
    Thunk* map=route("LCMapStringW");
    if(!map||map->fn(cpu)!=3||mem.r8(0x5000)!=0x41||mem.r8(0x5001)!=0||mem.r8(0x5002)!=0||mem.r8(0x5003)!=0xcc)return false;

    mem.write_bytes(0x6000,"folder",7); bool created=false, find_closed=false;
    host.file_call=[&](Host::FileCall& call) {
        if(call.operation==Host::FileCall::Operation::CreateDirectoryA) {
            created=call.path_a=="folder"; call.succeeded=true;
        } else if(call.kind==Host::FileCall::Kind::FindClose) {
            find_closed=call.handle==77; call.succeeded=true;
        }
    };
    args({0x6000,0x7000}); Thunk* create_dir=route("CreateDirectoryA");
    if(!create_dir||create_dir->fn(cpu)!=1||!created)return false;
    guest.find_handles[0x51000001]=77; args({0x51000001}); Thunk* close=route("CloseHandle");
    if(!close||close->fn(cpu)!=1||!find_closed||guest.find_handles.count(0x51000001))return false;

    Thunk* find_resource_ex=route("FindResourceExW"); Thunk* load_resource=route("LoadResource"); Thunk* lock_resource=route("LockResource");
    if(!find_resource_ex||find_resource_ex->argc!=4||!load_resource||!lock_resource)return false;
    guest.image_base=0x400000; guest.resource_handles[0x74000001]={0x400000,0x8000,4};
    args({0x400000,0x74000001});
    if(load_resource->fn(cpu)!=0x8000)return false;  // the data address, which LockResource also accepts
    args({0x8000});
    if(lock_resource->fn(cpu)!=0x8000)return false;
    args({0x74000001});
    if(lock_resource->fn(cpu)!=0x8000)return false;
    std::fprintf(stderr,"X86-GUEST-ROUTES PASS: NULL heaps, sort-key bytes, security attributes, find CloseHandle, and resource handles\n");
    return true;
}
static bool verify_guest_bugbot_b2_routes() {
    Memory mem; mem.map(0x1000, 0x20000, PROT_R | PROT_W); mem.map(TEB_ADDR, 0x1000, PROT_R | PROT_W);
    ThunkTable table; Host host; Registry reg; Guest guest(mem, host, reg); guest.register_all();
    Cpu cpu(mem, table); cpu.reg[ESP] = 0x1f000; cpu.fs_base = TEB_ADDR;
    auto args = [&](std::initializer_list<uint32_t> values) {
        unsigned i=0; for(uint32_t value:values) mem.w32(cpu.reg[ESP]+4+4*i++,value);
    };
    auto route = [&](const char* dll, const char* name) -> Thunk* {
        auto it=reg.map.find({dll,Registry::key_sym(name)});
        return it==reg.map.end()?nullptr:&it->second;
    };
    auto text8 = [&](uint32_t p) { std::string s; for(uint32_t i=0;mem.r8(p+i);++i) s.push_back(char(mem.r8(p+i))); return s; };
    auto fail = [](const char* what) { std::fprintf(stderr,"X86-GUEST-B2 FAIL: %s\n",what); return false; };

    for(uint32_t i=0;i<16;++i) mem.w8(0x7000+i,'A');
    args({0x7000,16});
    if(route("kernel32.dll","IsBadStringPtrA")->fn(cpu)!=0) return fail("IsBadStringPtrA readable run without a terminator");

    mem.write_bytes(0x7100,"C:foo",6);
    args({0x7100});
    if(route("shlwapi.dll","PathIsRelativeA")->fn(cpu)!=0) return fail("PathIsRelativeA treats C:foo as relative");

    mem.write_bytes(0x7200,"C:\\dir",7); mem.write_bytes(0x7300,"D:\\other",9);
    args({0x7200,0x7300});
    if(route("shlwapi.dll","PathAppendA")->fn(cpu)!=1||text8(0x7200)!="D:\\other") return fail("PathAppendA kept the destination for an absolute suffix");

    host.random_bytes=[](uint8_t* bytes,auto n){for(decltype(n) i=0;i<n;++i)bytes[i]=0xff;return true;};
    args({0x7400});
    if(route("ole32.dll","CoCreateGuid")->fn(cpu)!=0||mem.r8(0x7407)!=0x4f||mem.r8(0x7408)!=0xbf) return fail("CoCreateGuid version nibble or variant byte");
    args({0x7400,0x7500,39});
    if(route("ole32.dll","StringFromGUID2")->fn(cpu)!=39||guest.wstr(0x7500)!=u"{FFFFFFFF-FFFF-4FFF-BFFF-FFFFFFFFFFFF}") return fail("StringFromGUID2 is not uppercase or misplaces the version");

    mem.w32(0x7600+4,1); mem.w32(0x7600+8,0x7700); mem.w32(0x7600+12,0);
    mem.w32(0x7700,0); mem.w32(0x7600+18,0xffffffffu); mem.w32(0x7600+22,0x1234);
    args({0x7600});
    route("shell32.dll","SHFileOperationW")->fn(cpu);
    if(mem.r32(0x7600+18)!=0||mem.r32(0x7600+22)!=0x1234) return fail("SHFILEOPSTRUCT abort flag is not at packed offset 18");

    args({0,1,0,0}); uint32_t manual_event=route("kernel32.dll","CreateEventA")->fn(cpu);
    args({0,1,1,0}); uint32_t signaled_event=route("kernel32.dll","CreateEventA")->fn(cpu);
    mem.w32(0x7800,manual_event); mem.w32(0x7804,signaled_event);
    args({2,0x7800,1,0,0xff});
    if(route("user32.dll","MsgWaitForMultipleObjects")->fn(cpu)!=258) return fail("MsgWaitForMultipleObjects ignored fWaitAll");
    args({2,0x7800,0,0,0xff});
    if(route("user32.dll","MsgWaitForMultipleObjects")->fn(cpu)!=1) return fail("MsgWaitForMultipleObjects wait-any control");
    args({0,0x7800,0,0,1});
    if(route("user32.dll","MsgWaitForMultipleObjectsEx")->fn(cpu)!=258) return fail("empty MWMO_WAITALL returned without waiting");

    mem.w32(TEB_ADDR+0x24,7);
    args({0,1,0}); uint32_t mutex=route("kernel32.dll","CreateMutexA")->fn(cpu);
    guest.abandon_mutexes(7);
    mem.w32(0x7808,mutex); args({1,0x7808,0,0});
    if(route("kernel32.dll","WaitForMultipleObjects")->fn(cpu)!=0x80u) return fail("WaitForMultipleObjects dropped WAIT_ABANDONED_0");

    args({0x72000222u});
    uint32_t bits=guest.heap.alloc(16);
    guest.gdi_objects[0x72000222u]=Guest::GdiObject{1,4,4,bits,32,0,false,false,16};
    if(route("gdi32.dll","DeleteObject")->fn(cpu)!=1||guest.heap.alloc(16)!=bits) return fail("DeleteObject leaked the DIB pixel buffer");

    guest.gdi_objects[0x72000111u]=Guest::GdiObject{1,4,2,0,32,0,false,false,16};
    args({0,0x72000111u,0,2,0,0x7900,0});
    route("gdi32.dll","GetDIBits")->fn(cpu);
    route("gdi32.dll","GetDIBits")->fn(cpu);
    if(mem.r32(0x7900+16)!=3||mem.r32(0x7900+40)!=0x00ff0000u) return fail("GetDIBits requery dropped BI_BITFIELDS masks");

    auto put16=[&](uint32_t p,const char16_t* s){for(size_t i=0;;++i){mem.w(p+uint32_t(i*2),s[i],2);if(!s[i])break;}};
    put16(0x7b00,u"x \"b\"\"c\" d");
    args({0x7b00,0x7c00});
    uint32_t argv=route("shell32.dll","CommandLineToArgvW")->fn(cpu);
    if(!argv||mem.r32(0x7c00)!=3||guest.wstr(mem.r32(argv))!=u"x"||guest.wstr(mem.r32(argv+4))!=u"b\"c"||mem.r32(argv+12)!=0) return fail("CommandLineToArgvW argv terminator or doubled quotes");
    return true;
}
// GDI DIB transfer, fonts, text and BeginPaint/EndPaint, plus MsgWaitForMultipleObjectsEx surviving
// register_win32's fail-closed stub (the guest route is registered after it and must win).
static bool verify_gdi_dib_text_paint() {
    Memory mem; mem.map(0x1000, 0x20000, PROT_R | PROT_W); mem.map(TEB_ADDR, 0x1000, PROT_R | PROT_W);
    ThunkTable table; Host host; Registry reg; Guest guest(mem, host, reg); guest.register_all();
    Cpu cpu(mem, table); cpu.reg[ESP] = 0x1f000; cpu.fs_base = TEB_ADDR;
    auto args = [&](std::initializer_list<uint32_t> values) { unsigned i=0; for(uint32_t value:values) mem.w32(cpu.reg[ESP]+4+4*i++,value); };
    auto route = [&](const char* dll, const char* name) -> Thunk* {
        auto it=reg.map.find({dll,Registry::key_sym(name)}); return it==reg.map.end()?nullptr:&it->second;
    };
    auto call = [&](const char* dll, const char* name, std::initializer_list<uint32_t> values) { args(values); return route(dll,name)->fn(cpu); };
    auto fail = [](const char* what) { std::fprintf(stderr,"X86-GDI FAIL: %s\n",what); return false; };
    auto fails = [&](const char* dll, const char* name, std::initializer_list<uint32_t> values, uint32_t result, uint32_t error) {
        mem.w32(TEB_ADDR+0x34,0); uint32_t got=call(dll,name,values);
        if(got==result&&guest.last_error()==error) return true;
        std::fprintf(stderr,"X86-GDI FAIL: %s returned 0x%x error %u, want 0x%x error %u\n",name,got,guest.last_error(),result,error); return false;
    };
    auto header = [&](uint32_t at, uint32_t w, int32_t h, uint32_t bpp, uint32_t comp=0, uint32_t used=0) {
        for(uint32_t i=0;i<40;i+=4) mem.w32(at+i,0);
        mem.w32(at,40); mem.w32(at+4,w); mem.w32(at+8,uint32_t(h)); mem.w(at+12,1,2); mem.w(at+14,bpp,2); mem.w32(at+16,comp); mem.w32(at+32,used);
    };
    // A 32bpp DIB section selected into a fresh memory DC; its pixel at (x,y) counted from the top.
    struct Surface { uint32_t dc, bitmap, bits, w, h; bool top_down; };
    auto surface = [&](uint32_t w, uint32_t h, bool top_down) {
        header(0x2000,w,top_down?-int32_t(h):int32_t(h),32);
        Surface s{call("gdi32.dll","CreateCompatibleDC",{0}),0,0,w,h,top_down};
        s.bitmap=call("gdi32.dll","CreateDIBSection",{0,0x2000,0,0x2100,0,0}); s.bits=mem.r32(0x2100);
        call("gdi32.dll","SelectObject",{s.dc,s.bitmap}); return s;
    };
    auto px = [&](const Surface& s, int32_t x, int32_t y) { return mem.r32(s.bits+((s.top_down?uint32_t(y):s.h-1-uint32_t(y))*s.w+uint32_t(x))*4); };
    auto put16 = [&](uint32_t p, const char16_t* s) { for(size_t i=0;;++i){ mem.w(p+uint32_t(i*2),s[i],2); if(!s[i]) break; } };
    auto text8 = [&](uint32_t p) { std::string s; for(uint32_t i=0;mem.r8(p+i);++i) s.push_back(char(mem.r8(p+i))); return s; };

    // ---- SetDIBitsToDevice ----
    Surface s=surface(8,8,true);
    header(0x3000,4,2,32);                                             // bottom-up: memory row 0 is scan 0 (the bottom)
    for(uint32_t x=0;x<4;++x){ mem.w32(0x3100+x*4,0x10+x); mem.w32(0x3110+x*4,0x20+x); }
    if(call("gdi32.dll","SetDIBitsToDevice",{s.dc,1,1,4,2,0,0,0,2,0x3100,0x3000,0})!=2) return fail("SetDIBitsToDevice bottom-up return");
    for(int32_t x=0;x<4;++x) if(px(s,1+x,1)!=uint32_t(0x20+x)||px(s,1+x,2)!=uint32_t(0x10+x)) return fail("SetDIBitsToDevice bottom-up row order");
    if(px(s,0,0)||px(s,5,1)||px(s,1,3)) return fail("SetDIBitsToDevice wrote outside the destination rect");
    s=surface(8,8,false);                                              // a bottom-up target takes the same upright image
    call("gdi32.dll","SetDIBitsToDevice",{s.dc,0,0,4,2,0,0,0,2,0x3100,0x3000,0});
    if(px(s,0,0)!=0x20||px(s,3,1)!=0x13) return fail("SetDIBitsToDevice into a bottom-up bitmap");
    header(0x3000,4,-2,32);                                            // top-down: memory row 0 is the top
    call("gdi32.dll","SetDIBitsToDevice",{s.dc,0,4,4,2,0,0,0,2,0x3100,0x3000,0});
    if(px(s,0,4)!=0x10||px(s,3,5)!=0x23) return fail("SetDIBitsToDevice top-down row order");
    header(0x3000,4,4,32);                                             // the buffer holds only scans 1 and 2 of a 4 line DIB
    for(uint32_t x=0;x<4;++x){ mem.w32(0x3100+x*4,0x31+x); mem.w32(0x3110+x*4,0x41+x); }
    s=surface(8,8,true);
    if(call("gdi32.dll","SetDIBitsToDevice",{s.dc,0,0,4,4,0,0,1,2,0x3100,0x3000,0})!=2) return fail("SetDIBitsToDevice StartScan/cLines return");
    if(px(s,0,0)||px(s,0,1)!=0x41||px(s,3,1)!=0x44||px(s,0,2)!=0x31||px(s,0,3)) return fail("SetDIBitsToDevice StartScan/cLines rows");
    if(call("gdi32.dll","SetDIBitsToDevice",{s.dc,0,0,4,4,0,0,2,100,0x3100,0x3000,0})!=2) return fail("SetDIBitsToDevice cLines is clamped to the DIB");
    header(0x3000,4,2,32);
    s=surface(8,8,true);
    if(call("gdi32.dll","SetDIBitsToDevice",{s.dc,uint32_t(-2),6,4,2,0,0,0,2,0x3100,0x3000,0})!=2||px(s,0,6)!=0x43||px(s,1,6)!=0x44||px(s,0,7)!=0x33) return fail("SetDIBitsToDevice clipping against the destination");
    call("gdi32.dll","SetDIBitsToDevice",{s.dc,0,0,4,2,2,0,0,2,0x3100,0x3000,0});
    if(px(s,0,0)!=0x43||px(s,1,0)!=0x44||px(s,2,0)!=0) return fail("SetDIBitsToDevice clipping against the source");
    header(0x3000,3,1,24);                                             // 24bpp, stride 12
    mem.write_bytes(0x3100,"\x11\x22\x33\x44\x55\x66\x77\x88\x99",9);
    s=surface(4,2,true);
    call("gdi32.dll","SetDIBitsToDevice",{s.dc,0,0,3,1,0,0,0,1,0x3100,0x3000,0});
    if(px(s,0,0)!=0x00332211u||px(s,1,0)!=0x00665544u||px(s,2,0)!=0x00998877u) return fail("SetDIBitsToDevice 24bpp");
    header(0x3000,3,1,8,0,2);                                          // 8bpp paletted, two colors; index 5 is outside the table
    mem.w32(0x3028,0x00030201u); mem.w32(0x302c,0x00aabbccu); mem.write_bytes(0x3100,"\x00\x01\x05",3);
    call("gdi32.dll","SetDIBitsToDevice",{s.dc,0,1,3,1,0,0,0,1,0x3100,0x3000,0});
    if(px(s,0,1)!=0x00030201u||px(s,1,1)!=0x00aabbccu||px(s,2,1)!=0) return fail("SetDIBitsToDevice 8bpp palette");
    header(0x3000,2,1,16); mem.w(0x3100,0x7c00,2); mem.w(0x3102,0x03e0,2);       // BI_RGB 16bpp is 555
    call("gdi32.dll","SetDIBitsToDevice",{s.dc,0,0,2,1,0,0,0,1,0x3100,0x3000,0});
    if(px(s,0,0)!=0x00ff0000u||px(s,1,0)!=0x0000ff00u) return fail("SetDIBitsToDevice 16bpp 555");
    header(0x3000,3,1,16,3); mem.w32(0x3028,0xf800); mem.w32(0x302c,0x07e0); mem.w32(0x3030,0x001f);
    mem.w(0x3100,0xf800,2); mem.w(0x3102,0x07e0,2); mem.w(0x3104,0x001f,2);   // BI_BITFIELDS 16bpp 565
    call("gdi32.dll","SetDIBitsToDevice",{s.dc,0,0,3,1,0,0,0,1,0x3100,0x3000,0});
    if(px(s,0,0)!=0x00ff0000u||px(s,1,0)!=0x0000ff00u||px(s,2,0)!=0x000000ffu) return fail("SetDIBitsToDevice 16bpp 565 bitfields");
    // Fully clipped transfer writes nothing and returns 0.
    header(0x3000,4,2,32);
    s=surface(8,8,true);
    if(call("gdi32.dll","SetDIBitsToDevice",{s.dc,8,0,4,2,0,0,0,2,0x3100,0x3000,0})!=0) return fail("SetDIBitsToDevice fully clipped return");
    // Invalid BI_BITFIELDS masks (all-zero, overlapping, non-contiguous, out-of-depth) and 32-bit address wraparound fail closed.
    header(0x3000,2,1,16,3); mem.w32(0x3028,0); mem.w32(0x302c,0); mem.w32(0x3030,0);
    if(!fails("gdi32.dll","SetDIBitsToDevice",{s.dc,0,0,2,1,0,0,0,1,0x3100,0x3000,0},0,87)) return false;
    mem.w32(0x3028,0xf800); mem.w32(0x302c,0x0800); mem.w32(0x3030,0x001f);
    if(!fails("gdi32.dll","SetDIBitsToDevice",{s.dc,0,0,2,1,0,0,0,1,0x3100,0x3000,0},0,87)) return false;
    mem.w32(0x3028,0xa000); mem.w32(0x302c,0x07e0); mem.w32(0x3030,0x001f);
    if(!fails("gdi32.dll","SetDIBitsToDevice",{s.dc,0,0,2,1,0,0,0,1,0x3100,0x3000,0},0,87)) return false;
    mem.w32(0x3028,0x00ff0000u); mem.w32(0x302c,0x0000ff00u); mem.w32(0x3030,0x000000ffu);
    if(!fails("gdi32.dll","SetDIBitsToDevice",{s.dc,0,0,2,1,0,0,0,1,0x3100,0x3000,0},0,87)) return false;
    header(0x3000,2,1,32);
    if(!fails("gdi32.dll","SetDIBitsToDevice",{s.dc,0,0,2,1,0,0,0,1,0xfffffffcu,0x3000,0},0,87)) return false;
    if(!fails("gdi32.dll","SetDIBitsToDevice",{s.dc,0,0,2,1,0,0,0,1,0x3100,0xffffffe0u,0},0,87)) return false;
    if(!fails("gdi32.dll","SetDIBitsToDevice",{0x1234,0,0,2,1,0,0,0,1,0x3100,0x3000,0},0,6)) return false;
    if(!fails("gdi32.dll","SetDIBitsToDevice",{s.dc,0,0,2,1,0,0,0,1,0,0x3000,0},0,87)) return false;
    if(!fails("gdi32.dll","SetDIBitsToDevice",{s.dc,0,0,2,1,0,0,0,1,0x3100,0,0},0,87)) return false;
    if(!fails("gdi32.dll","SetDIBitsToDevice",{s.dc,0,0,2,1,0,0,0,1,0x3100,0xdead0000u,0},0,87)) return false;
    if(!fails("gdi32.dll","SetDIBitsToDevice",{s.dc,0,0,2,1,0,0,0,1,0x30000000u,0x3000,0},0,87)) return false;
    if(!fails("gdi32.dll","SetDIBitsToDevice",{s.dc,0,0,2,1,0,0,5,1,0x3100,0x3000,0},0,87)) return false;
    if(!fails("gdi32.dll","SetDIBitsToDevice",{s.dc,0,0,uint32_t(-1),1,0,0,0,1,0x3100,0x3000,0},0,87)) return false;
    if(!fails("gdi32.dll","SetDIBitsToDevice",{s.dc,0,0,2,1,0,0,0,1,0x3100,0x3000,3},0,87)) return false;
    mem.w(0x300c,2,2); if(!fails("gdi32.dll","SetDIBitsToDevice",{s.dc,0,0,2,1,0,0,0,1,0x3100,0x3000,0},0,87)) return false;   // biPlanes
    header(0x3000,2,1,32,1); if(!fails("gdi32.dll","SetDIBitsToDevice",{s.dc,0,0,2,1,0,0,0,1,0x3100,0x3000,0},0,87)) return false;  // BI_RLE8
    header(0x3000,2,1,32); mem.w32(0x3000,39); if(!fails("gdi32.dll","SetDIBitsToDevice",{s.dc,0,0,2,1,0,0,0,1,0x3100,0x3000,0},0,87)) return false;
    header(0x3000,2,1,8); if(!fails("gdi32.dll","SetDIBitsToDevice",{s.dc,0,0,2,1,0,0,0,1,0x3100,0x3000,1},0,120)) return false;  // DIB_PAL_COLORS

    // ---- StretchDIBits ----
    header(0x3000,2,2,32);                                             // bottom-up 2x2: top row 3,4 and bottom row 1,2
    mem.w32(0x3100,1); mem.w32(0x3104,2); mem.w32(0x3108,3); mem.w32(0x310c,4);
    s=surface(6,6,true);
    if(call("gdi32.dll","StretchDIBits",{s.dc,0,0,4,4,0,0,2,2,0x3100,0x3000,0,0x00cc0020})!=2) return fail("StretchDIBits return");
    for(int32_t y=0;y<4;++y)for(int32_t x=0;x<4;++x) if(px(s,x,y)!=uint32_t(y<2?(x<2?3:4):(x<2?1:2))) return fail("StretchDIBits upscale");
    if(px(s,4,0)||px(s,0,4)) return fail("StretchDIBits wrote outside the destination rect");
    call("gdi32.dll","StretchDIBits",{s.dc,0,0,2,2,1,0,1,1,0x3100,0x3000,0,0x00cc0020});          // source sub rect: bottom-right pixel only
    if(px(s,0,0)!=2||px(s,1,1)!=2||px(s,2,2)!=2||px(s,3,0)!=4) return fail("StretchDIBits source sub rect");
    call("gdi32.dll","StretchDIBits",{s.dc,uint32_t(-1),4,2,2,0,0,2,2,0x3100,0x3000,0,0x00cc0020}); // clipped on the left edge
    if(px(s,0,4)!=4||px(s,0,5)!=2||px(s,1,4)) return fail("StretchDIBits destination clipping");
    if(call("gdi32.dll","StretchDIBits",{s.dc,10,10,2,2,0,0,2,2,0x3100,0x3000,0,0x00cc0020})!=0) return fail("StretchDIBits fully clipped return");
    header(0x3000,4,-4,32);                                            // top-down 4x4 downscaled to 2x2
    for(uint32_t i=0;i<16;++i) mem.w32(0x3100+i*4,i+1);
    s=surface(6,6,false);
    call("gdi32.dll","StretchDIBits",{s.dc,1,1,2,2,0,0,4,4,0x3100,0x3000,0,0x00cc0020});
    if(px(s,1,1)!=1||px(s,2,1)!=3||px(s,1,2)!=9||px(s,2,2)!=11) return fail("StretchDIBits downscale");
    header(0x3000,2,1,24); mem.write_bytes(0x3100,"\x01\x02\x03\x04\x05\x06",6);
    call("gdi32.dll","StretchDIBits",{s.dc,0,0,4,2,0,0,2,1,0x3100,0x3000,0,0x00cc0020});
    if(px(s,0,0)!=0x00030201u||px(s,1,1)!=0x00030201u||px(s,2,0)!=0x00060504u||px(s,3,1)!=0x00060504u) return fail("StretchDIBits 24bpp");
    call("gdi32.dll","StretchDIBits",{s.dc,0,0,2,2,0,0,2,1,0x3100,0x3000,0,0x00ff0062});
    if(px(s,0,0)!=0x00ffffffu||px(s,1,1)!=0x00ffffffu||px(s,2,0)!=0x00060504u) return fail("StretchDIBits WHITENESS");
    call("gdi32.dll","StretchDIBits",{s.dc,0,0,2,2,0,0,2,1,0x3100,0x3000,0,0x00000042});
    if(px(s,0,0)||px(s,1,1)||px(s,2,0)!=0x00060504u) return fail("StretchDIBits BLACKNESS");
    if(!fails("gdi32.dll","StretchDIBits",{s.dc,0,0,2,2,0,0,2,1,0x3100,0x3000,0,0x00660046},0xffffffffu,120)) return false;   // SRCINVERT
    if(!fails("gdi32.dll","StretchDIBits",{s.dc,0,0,uint32_t(-2),2,0,0,2,1,0x3100,0x3000,0,0x00cc0020},0xffffffffu,120)) return false;
    if(!fails("gdi32.dll","StretchDIBits",{s.dc,0,0,0,2,0,0,2,1,0x3100,0x3000,0,0x00cc0020},0,87)) return false;
    if(!fails("gdi32.dll","StretchDIBits",{0x1234,0,0,2,2,0,0,2,1,0x3100,0x3000,0,0x00cc0020},0,6)) return false;
    if(!fails("gdi32.dll","StretchDIBits",{s.dc,0,0,2,2,0,0,2,1,0,0x3000,0,0x00cc0020},0,87)) return false;
    if(!fails("gdi32.dll","StretchDIBits",{s.dc,0,0,2,2,0,0,2,1,0x3100,0,0,0x00cc0020},0,87)) return false;
    if(!fails("gdi32.dll","StretchDIBits",{s.dc,0,0,2,2,0,0,2,1,0x30000000u,0x3000,0,0x00cc0020},0,87)) return false;
    if(!fails("gdi32.dll","StretchDIBits",{s.dc,0,0,2,2,uint32_t(-1),0,2,1,0x3100,0x3000,0,0x00cc0020},0,87)) return false;

    // ---- fonts ----
    mem.write_bytes(0x4000,"Arial",6); put16(0x4100,u"Arial");
    uint32_t font=call("gdi32.dll","CreateFontA",{uint32_t(-20),0,900,1800,700,1,1,1,1,2,3,4,0x22,0x4000});
    if(!font||guest.gdi_objects[font].kind!=3) return fail("CreateFontA did not make a font object");
    if(call("gdi32.dll","GetObjectA",{font,0,0})!=60||call("gdi32.dll","GetObjectA",{font,60,0})!=60||call("gdi32.dll","GetObjectW",{font,0,0})!=92) return fail("GetObject font size query");
    if(call("gdi32.dll","GetObjectA",{font,uint32_t(-1),0x4200})!=0) return fail("GetObjectA accepted a negative length");
    if(!fails("gdi32.dll","GetObjectA",{font,60,0x30000000u},0,87)||!fails("gdi32.dll","GetObjectW",{font,92,0xfffffff0u},0,87)) return false;
    mem.w32(0x4238,0xdeadbeefu);
    if(call("gdi32.dll","GetObjectA",{font,28,0x4200})!=28||mem.r32(0x4200)!=uint32_t(-20)||mem.r32(0x4208)!=900||mem.r32(0x4238)!=0xdeadbeefu) return fail("GetObjectA partial LOGFONTA read");
    if(call("gdi32.dll","GetObjectA",{font,60,0x4200})!=60||mem.r32(0x4200)!=uint32_t(-20)||mem.r32(0x4204)!=0||mem.r32(0x4208)!=900||mem.r32(0x420c)!=1800||mem.r32(0x4210)!=700
        ||mem.r8(0x4214)!=1||mem.r8(0x4215)!=1||mem.r8(0x4216)!=1||mem.r8(0x4217)!=1||mem.r8(0x4218)!=2||mem.r8(0x4219)!=3||mem.r8(0x421a)!=4||mem.r8(0x421b)!=0x22||text8(0x421c)!="Arial")
        return fail("GetObjectA LOGFONTA readback");
    if(call("gdi32.dll","GetObjectW",{font,92,0x4300})!=92||mem.r32(0x4300)!=uint32_t(-20)||mem.r32(0x4304)!=0||mem.r8(0x4315)!=1||guest.wstr(0x431c)!=u"Arial") return fail("GetObjectW LOGFONTW readback");
    uint32_t wide_font=call("gdi32.dll","CreateFontW",{12,6,0,0,0,0,0,0,0,0,0,0,0,0x4100});
    if(!wide_font||call("gdi32.dll","GetObjectA",{wide_font,60,0x4200})!=60||mem.r32(0x4200)!=12||mem.r32(0x4204)!=6||mem.r32(0x4210)!=0||text8(0x421c)!="Arial") return fail("CreateFontW");
    mem.w32(0x4400,uint32_t(-14)); mem.w32(0x4404,7); mem.w32(0x4410,300); mem.w8(0x4414,1); mem.w8(0x4417,2); mem.write_bytes(0x441c,"Mono",5);
    uint32_t indirect=call("gdi32.dll","CreateFontIndirectA",{0x4400});
    if(!indirect||call("gdi32.dll","GetObjectA",{indirect,60,0x4200})!=60||mem.r32(0x4204)!=7||mem.r32(0x4210)!=300||text8(0x421c)!="Mono") return fail("CreateFontIndirectA");
    for(uint32_t i=0;i<92;i+=4) mem.w32(0x4500+i,0);
    mem.w32(0x4500,24); mem.w32(0x4510,900); put16(0x451c,u"Wide");
    uint32_t indirect_w=call("gdi32.dll","CreateFontIndirectW",{0x4500});
    if(!indirect_w||call("gdi32.dll","GetObjectW",{indirect_w,92,0x4300})!=92||mem.r32(0x4300)!=24||mem.r32(0x4304)!=0||guest.wstr(0x431c)!=u"Wide") return fail("CreateFontIndirectW");
    if(!fails("gdi32.dll","CreateFontIndirectA",{0},0,87)||!fails("gdi32.dll","CreateFontIndirectW",{0x30000000u},0,87)) return false;
    if(!fails("gdi32.dll","CreateFontA",{12,0,0,0,0,0,0,0,0,0,0,0,0,0x30000000u},0,87)) return false;
    Surface text=surface(16,16,true);
    if(call("gdi32.dll","SelectObject",{text.dc,font})!=0x7300100du) return fail("SelectObject font did not return the stock font");
    if(!fails("gdi32.dll","DeleteObject",{font},0,170)||!guest.gdi_objects.count(font)) return false;                      // still selected
    if(call("gdi32.dll","SelectObject",{text.dc,0x7300100du})!=font||call("gdi32.dll","DeleteObject",{font})!=1||guest.gdi_objects.count(font)) return fail("DeleteObject after deselecting the font");
    if(call("gdi32.dll","GetObjectA",{font,60,0x4200})!=0) return fail("GetObjectA on a deleted font");

    // ---- text metrics and extents (20 pixel high, 10 pixel wide, weight 700, italic) ----
    font=call("gdi32.dll","CreateFontA",{20,10,0,0,700,1,0,0,2,0,0,0,0x31,0});
    call("gdi32.dll","SelectObject",{text.dc,font});
    if(call("gdi32.dll","GetTextMetricsA",{text.dc,0x5000})!=1||mem.r32(0x5000)!=20||mem.r32(0x5004)!=15||mem.r32(0x5008)!=5||mem.r32(0x5014)!=10||mem.r32(0x5018)!=10||mem.r32(0x501c)!=700
        ||mem.r8(0x502c)!=0x20||mem.r8(0x502d)!=0x7e||mem.r8(0x5030)!=1||mem.r8(0x5033)!=0x31||mem.r8(0x5034)!=2) return fail("GetTextMetricsA");
    if(call("gdi32.dll","GetTextMetricsW",{text.dc,0x5000})!=1||mem.r32(0x5000)!=20||mem.r32(0x501c)!=700||mem.r(0x502c,2)!=0x20||mem.r(0x502e,2)!=0x7e||mem.r8(0x5034)!=1||mem.r8(0x5037)!=0x31||mem.r8(0x5038)!=2) return fail("GetTextMetricsW");
    uint32_t plain=call("gdi32.dll","CreateCompatibleDC",{0});
    if(call("gdi32.dll","GetTextMetricsA",{plain,0x5000})!=1||mem.r32(0x5000)!=16||mem.r32(0x5014)!=8||mem.r32(0x501c)!=400) return fail("GetTextMetricsA stock font defaults");
    if(!fails("gdi32.dll","GetTextMetricsA",{0x1234,0x5000},0,6)||!fails("gdi32.dll","GetTextMetricsW",{text.dc,0},0,87)) return false;
    mem.write_bytes(0x5200,"Hello",6); put16(0x5300,u"Hello");
    if(call("gdi32.dll","GetTextExtentPoint32A",{text.dc,0x5200,5,0x5100})!=1||mem.r32(0x5100)!=50||mem.r32(0x5104)!=20) return fail("GetTextExtentPoint32A");
    if(call("gdi32.dll","GetTextExtentPoint32W",{text.dc,0x5300,3,0x5100})!=1||mem.r32(0x5100)!=30||mem.r32(0x5104)!=20) return fail("GetTextExtentPoint32W");
    if(call("gdi32.dll","GetTextExtentPoint32A",{text.dc,0,0,0x5100})!=1||mem.r32(0x5100)!=0||mem.r32(0x5104)!=20) return fail("GetTextExtentPoint32A empty string");
    if(!fails("gdi32.dll","GetTextExtentPoint32A",{text.dc,0x5200,uint32_t(-1),0x5100},0,87)||!fails("gdi32.dll","GetTextExtentPoint32A",{text.dc,0,5,0x5100},0,87)
       ||!fails("gdi32.dll","GetTextExtentPoint32A",{text.dc,0x5200,5,0},0,87)||!fails("gdi32.dll","GetTextExtentPoint32W",{0x1234,0x5300,3,0x5100},0,6)
       ||!fails("gdi32.dll","GetTextExtentPoint32A",{text.dc,0x30000000u,5,0x5100},0,87)) return false;

    // ---- TextOut: an 8x8 font draws the glyph bitmap one to one ----
    const uint8_t I[8]={0x1E,0x0C,0x0C,0x0C,0x0C,0x0C,0x1E,0x00};
    Surface t=surface(24,24,true);
    uint32_t cell=call("gdi32.dll","CreateFontA",{8,8,0,0,400,0,0,0,0,0,0,0,0,0});
    call("gdi32.dll","SelectObject",{t.dc,cell});
    call("gdi32.dll","SetTextColor",{t.dc,0x00332211u}); call("gdi32.dll","SetBkColor",{t.dc,0x0000ff00u});     // COLORREF is 0x00BBGGRR
    mem.write_bytes(0x5200,"I",2); put16(0x5300,u"I");
    if(call("gdi32.dll","TextOutA",{t.dc,2,3,0x5200,1})!=1) return fail("TextOutA return");
    for(int32_t y=0;y<8;++y)for(int32_t x=0;x<8;++x) if(px(t,2+x,3+y)!=(((I[y]>>x)&1)?0x00112233u:0x0000ff00u)) return fail("TextOutA glyph or OPAQUE background pixel");
    if(px(t,1,3)||px(t,10,3)||px(t,2,2)||px(t,2,11)) return fail("TextOutA wrote outside its cell");
    call("gdi32.dll","SetBkMode",{t.dc,1});
    if(call("gdi32.dll","TextOutW",{t.dc,12,12,0x5300,1})!=1) return fail("TextOutW return");
    for(int32_t y=0;y<8;++y)for(int32_t x=0;x<8;++x) if(px(t,12+x,12+y)!=(((I[y]>>x)&1)?0x00112233u:0u)) return fail("TextOutW TRANSPARENT leaves the background alone");
    cell=call("gdi32.dll","CreateFontA",{16,16,0,0,400,0,0,0,0,0,0,0,0,0});                                  // 2x scaled glyph cell
    Surface big=surface(24,24,false); call("gdi32.dll","SelectObject",{big.dc,cell}); call("gdi32.dll","SetBkMode",{big.dc,1}); call("gdi32.dll","SetTextColor",{big.dc,0x00ffffffu});
    call("gdi32.dll","TextOutA",{big.dc,4,4,0x5200,1});
    if(px(big,6,4)!=0x00ffffffu||px(big,13,5)!=0x00ffffffu||px(big,4,4)||px(big,14,4)||px(big,6,18)) return fail("TextOutA scaled glyph");
    call("gdi32.dll","SetBkMode",{t.dc,2});
    mem.write_bytes(0x5200,"AB\x01",4);
    if(call("gdi32.dll","TextOutA",{t.dc,uint32_t(-4),uint32_t(-4),0x5200,3})!=1||call("gdi32.dll","TextOutA",{t.dc,20,20,0x5200,3})!=1||call("gdi32.dll","TextOutA",{t.dc,0,0,0x5200,0})!=1) return fail("TextOutA clipping");
    if(px(t,0,0)!=0x00112233u||px(t,3,3)!=0x0000ff00u) return fail("TextOutA clipped cell draws the visible part of 'A'");   // 'A' row 4 is 0x3F, row 7 is blank
    if(!fails("gdi32.dll","TextOutA",{0x1234,0,0,0x5200,1},0,6)||!fails("gdi32.dll","TextOutA",{t.dc,0,0,0x5200,uint32_t(-1)},0,87)||!fails("gdi32.dll","TextOutA",{t.dc,0,0,0,1},0,87)
       ||!fails("gdi32.dll","TextOutW",{t.dc,0,0,0x30000000u,2},0,87)||!fails("gdi32.dll","TextOutA",{plain,0,0,0x5200,1},1,0)) return false;   // the stock 1x1 bitmap is a surface

    // ---- BeginPaint / EndPaint ----
    host.window_handles[0x100]=0xabc;
    host.get_dc=[](uintptr_t native){ return native+0x1000; };
    host.release_dc=[](uintptr_t native,uintptr_t dc){ return dc==native+0x1000; };
    host.destroy_window=[](uintptr_t native){ return native==0xabc; };
    host.window_call=[](Host::WindowCall& q){ if(q.name=="GetClientRect"&&q.output.size()==16){ const int32_t r[4]={0,0,640,480}; std::memcpy(q.output.data(),r,16); q.supported=true; q.result=1; } };
    for(uint32_t i=0;i<64;i+=4) mem.w32(0x6000+i,0xaaaaaaaau);
    uint32_t paint_dc=call("user32.dll","BeginPaint",{0x100,0x6000});
    if(!paint_dc||mem.r32(0x6000)!=paint_dc||mem.r32(0x6004)!=1||mem.r32(0x6008)!=0||mem.r32(0x600c)!=0||mem.r32(0x6010)!=640||mem.r32(0x6014)!=480) return fail("BeginPaint PAINTSTRUCT hdc, fErase or rcPaint");
    for(uint32_t i=24;i<64;i+=4) if(mem.r32(0x6000+i)) return fail("BeginPaint left fRestore, fIncUpdate or rgbReserved dirty");
    if(!guest.gdi_dcs.count(paint_dc)||!guest.gdi_dcs[paint_dc].window||!host.dc_handles.count(paint_dc)) return fail("BeginPaint did not hand out a window DC");
    if(!fails("gdi32.dll","TextOutA",{paint_dc,0,0,0x5200,1},0,120)) return false;                   // a window DC has no drawable surface here
    if(call("gdi32.dll","SetBkMode",{paint_dc,1})!=2) return fail("BeginPaint DC takes GDI state calls");
    if(call("user32.dll","EndPaint",{0x100,0x6000})!=1||guest.gdi_dcs.count(paint_dc)||host.dc_handles.count(paint_dc)) return fail("EndPaint did not release the window DC");
    if(!fails("user32.dll","EndPaint",{0x100,0x6000},0,6)) return false;                              // already released
    if(!fails("user32.dll","BeginPaint",{0,0x6000},0,1400)||!fails("user32.dll","BeginPaint",{0x999,0x6000},0,1400)||!fails("user32.dll","BeginPaint",{0x100,0},0,87)
       ||!fails("user32.dll","BeginPaint",{0x100,0x30000000u},0,87)||!fails("user32.dll","EndPaint",{0x999,0x6000},0,1400)||!fails("user32.dll","EndPaint",{0x100,0},0,87)) return false;
    mem.w32(0x6000,0x1234); if(!fails("user32.dll","EndPaint",{0x100,0x6000},0,6)) return false;
    auto client_rect=host.window_call; host.window_call=nullptr;                                       // no client rect: fail closed without leaking the DC
    if(!fails("user32.dll","BeginPaint",{0x100,0x6000},0,120)||!host.dc_handles.empty()) return fail("BeginPaint without a client rect leaked a DC");
    host.window_call=[](Host::WindowCall& q){ if(q.name=="GetClientRect"){ q.supported=true; q.result=0; } };
    if(!fails("user32.dll","BeginPaint",{0x100,0x6000},0,1400)||!host.dc_handles.empty()) return fail("BeginPaint with failed GetClientRect leaked a DC");
    host.window_call=client_rect;
    uint32_t leak_dc=call("user32.dll","BeginPaint",{0x100,0x6000});
    if(!leak_dc||call("user32.dll","DestroyWindow",{0x100})!=1||guest.gdi_dcs.count(leak_dc)||host.dc_handles.count(leak_dc)) return fail("DestroyWindow did not clean up active window DCs");

    // ---- MsgWaitForMultipleObjectsEx: register_all installs register_win32's WAIT_FAILED stub first, the real route replaces it ----
    uint32_t signaled=call("kernel32.dll","CreateEventA",{0,1,1,0}), unsignaled=call("kernel32.dll","CreateEventA",{0,1,0,0});
    mem.w32(0x7000,signaled); mem.w32(0x7004,unsignaled);
    mem.w32(TEB_ADDR+0x34,0);
    if(call("user32.dll","MsgWaitForMultipleObjectsEx",{1,0x7000,0,0xff,0})!=0||guest.last_error()!=0) return fail("MsgWaitForMultipleObjectsEx is shadowed by the unavailable stub");
    if(call("user32.dll","MsgWaitForMultipleObjectsEx",{1,0x7004,0,0xff,0})!=258) return fail("MsgWaitForMultipleObjectsEx unsignaled wait");
    if(call("user32.dll","MsgWaitForMultipleObjectsEx",{2,0x7000,0,0xff,1})!=258) return fail("MsgWaitForMultipleObjectsEx MWMO_WAITALL");
    std::fprintf(stderr,"X86-GDI PASS: DIB transfer, fonts, text, BeginPaint/EndPaint and MsgWaitForMultipleObjectsEx\n");
    return true;
}
static bool verify_nls_size_query_capture() {
    Host::NlsResponse response{}; response.result=5;
    if(!play_capture_nls_output(response,nullptr,0,10,false,0)||response.result!=5||!response.output.empty())return false;
    std::fprintf(stderr,"X86-NLS PASS: zero-capacity size query does not read host output\n");
    return true;
}
static bool verify_file_guard() {
    namespace fs = std::filesystem;
    const fs::path temp = fs::temp_directory_path() / ("x86-file-guard-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::error_code ec;
    fs::create_directories(temp / "game", ec); fs::create_directories(temp / "LocalState", ec);
    fs::create_directories(temp / "otherGame", ec); fs::create_directories(temp / "outside", ec);
    fs::create_directories(temp / "known-folder-like", ec);
    const auto inside = temp / "game" / "owned.dat";
    const auto sibling = temp / "LocalState" / "steam_session.bin";
    const auto other = temp / "otherGame" / "file.dat";
    const auto outside = temp / "outside" / "file.dat";
    const auto knownFolder = temp / "known-folder-like" / "settings.ini";
    for (const auto& p : {inside, sibling, other, outside}) { std::ofstream f(p, std::ios::binary); f << "keep"; }
    unsigned refusals = 0;
    std::vector<std::u16string> protectedRoots{u"C:\\Data\\LocalState", u"D:\\XboxNativeGames", u"C:\\Program Files\\WindowsApps\\XboxNative"};
    std::vector<std::u16string> allowedRoots{u"D:\\XboxNativeGames\\Game", u"C:\\Data\\LocalState\\steam\\1234"};
    x86_file_guard::Policy guard(protectedRoots, allowedRoots, u"D:\\XboxNativeGames\\Game",
        [&](const std::string& message) { if (message.find("x86 file guard: refused ") == 0) ++refusals; });
    if (!guard.allow("DeleteFileA", u"\\\\?\\c:\\data\\xboxnativegames\\game\\sub/../owned.dat")) {
        fs::remove_all(temp, ec); std::fprintf(stderr, "X86-GUARD FAIL: normalized in-game path refused\\n"); return false;
    }
    if (guard.allow("DeleteFileA", u"owned.dat")) fs::remove(inside, ec);
    if (!guard.allow("CreateFileA(CREATE_ALWAYS)", u"C:\\Data\\Users\\Player\\AppData\\LocalLow\\Game\\settings.ini")) {
        fs::remove_all(temp, ec); std::fprintf(stderr, "X86-GUARD FAIL: known-folder write refused\\n"); return false;
    }
    { std::ofstream f(knownFolder, std::ios::binary | std::ios::trunc); f << "settings"; }
    if (!fs::exists(knownFolder) || !guard.allow("DeleteFileA", u"C:\\Data\\Users\\Player\\AppData\\LocalLow\\Game\\settings.ini")) {
        fs::remove_all(temp, ec); std::fprintf(stderr, "X86-GUARD FAIL: known-folder write/delete\n"); return false;
    }
    fs::remove(knownFolder, ec);
    if (fs::exists(knownFolder) || fs::exists(inside) ||
        !guard.allow("CreateFileA(CREATE_ALWAYS)", u"C:\\Data\\LocalState\\steam\\1234\\settings.ini") ||
        guard.allow("DeleteFileA", u"C:\\Data\\LocalState\\steam_session.bin") ||
        guard.allow("DeleteFileA", u"c:/data/localstate/STEAM_SESSION.bin") ||
        guard.allow("DeleteFileA", u"C:\\Data\\LocalState") ||
        guard.allow("DeleteFileA", u"C:\\Data\\LocalState\\logs\\launch.txt") ||
        guard.allow("DeleteFileA", u"..\\otherGame\\file.dat") ||
        guard.allow("DeleteFileA", u"D:\\XboxNativeGames\\OtherGame2\\file.dat") ||
        guard.allow("DeleteFileA", u"\\\\?\\D:\\XboxNativeGames\\outside\\file.dat") ||
        guard.allow("DeleteFileA", u"C:\\Program Files\\WindowsApps\\XboxNative\\main.exe") ||
        !fs::exists(sibling) || !fs::exists(other) || !fs::exists(outside) || refusals != 7) {
        fs::remove_all(temp, ec); std::fprintf(stderr, "X86-GUARD FAIL: containment or refusal logging\n"); return false;
    }
    fs::remove_all(temp, ec);
    std::puts("X86-GUARD PASS: in-game delete allowed; LocalState sibling, traversal and outside paths refused");
    return true;
}
static std::vector<uint8_t> slurp(const char* path) {
    std::ifstream f(path, std::ios::binary); if (!f) { printf("FAIL cannot open %s\n", path); exit(2); }
    return std::vector<uint8_t>{std::istreambuf_iterator<char>(f), {}};
}
int main(int argc, char** argv) {
    if (!verify_system_info()) { std::puts("X86-GUEST FAIL: system info layout"); return 1; }
    if (!verify_conversion_terminators()) { std::puts("X86-GUEST FAIL: conversion terminator counts"); return 1; }
    if (!verify_cpinfo_layout()) { std::puts("X86-GUEST FAIL: GetCPInfo layout"); return 1; }
    if (!verify_printf_padding()) { std::puts("X86-GUEST FAIL: printf sign and prefix zero padding"); return 1; }
    if (!verify_critical_section_routes()) { std::puts("X86-CRITICAL-SECTION FAIL: CRT forced debug-info initialization"); return 1; }
    if (!verify_display_routes()) return 1;
    if (!verify_xinput_routes()) { std::puts("X86-XINPUT FAIL: guest route, layout, ordinal, or fake-pad contract"); return 1; }
    if (!verify_guest_bugbot_routes()) { std::puts("X86-GUEST-ROUTES FAIL: heap, NLS, directory, find-handle, or resource contract"); return 1; }
    if (!verify_guest_bugbot_b2_routes()) { std::puts("X86-GUEST-B2 FAIL: see stderr for the failing route"); return 1; }
    if (!verify_gdi_dib_text_paint()) { std::puts("X86-GDI FAIL: see stderr for the failing route"); return 1; }
    if (!verify_nls_size_query_capture()) { std::puts("X86-NLS FAIL: size-query output capture"); return 1; }
    if (!verify_file_guard()) return 1;
    if (argc < 2) { printf("usage: x86-guest <fixture-crt.exe>\n"); return 2; }
    auto file = slurp(argv[1]);
    Memory mem; ThunkTable table; Host host; Registry reg;
    host.nls_call=[](const Host::NlsRequest& request) {
        Host::NlsResponse response{};
        if(request.operation==Host::NlsOperation::GetUserDefaultLocaleName&&request.output_capacity==85u&&!request.output_null) {
            response.result=6;response.output={'e',0,'n',0,'-',0,'U',0,'S',0,0,0};
        }
        return response;
    };
    host.system_metrics=[](int index,int& value) {
        if(index==0){value=1280;return true;}
        if(index==1){value=720;return true;}
        return false;
    };
    std::map<std::u16string,std::map<std::u16string,std::pair<uint32_t,std::vector<uint8_t>>>> registry;
    std::map<uintptr_t,std::u16string> registry_handles;uintptr_t registry_next=1;
    registry[u"HKCU"]={};
    host.registry_call=[&](Host::RegistryCall& q) {
        auto full_path=[&](const std::u16string& base,const std::u16string& sub){return sub.empty()?base:base+u"\\"+sub;};
        auto resolve=[&](uintptr_t handle)->std::u16string {auto it=registry_handles.find(handle);return it==registry_handles.end()?std::u16string():it->second;};
        if(q.kind==Host::RegistryCall::Kind::Open||q.kind==Host::RegistryCall::Kind::Create){
            std::u16string base=q.root==0x80000001u?u"HKCU":resolve(q.root);
            std::u16string path=full_path(base,q.subkey);
            if(q.kind==Host::RegistryCall::Kind::Open&&!registry.count(path)){q.status=2;return;}
            bool created=!registry.count(path);if(q.kind==Host::RegistryCall::Kind::Create){std::u16string prefix;for(char16_t ch:path){prefix.push_back(ch);if(ch==u'\\')registry.emplace(prefix.substr(0,prefix.size()-1),std::map<std::u16string,std::pair<uint32_t,std::vector<uint8_t>>>{});}registry.emplace(path,std::map<std::u16string,std::pair<uint32_t,std::vector<uint8_t>>>{});}
            if(!created&&q.kind==Host::RegistryCall::Kind::Create)q.disposition=2;else q.disposition=1;
            q.result_handle=++registry_next;registry_handles[q.result_handle]=path;q.status=0;return;
        }
        std::u16string base=resolve(q.handle);if(base.empty()){q.status=6;return;}
        if(q.kind==Host::RegistryCall::Kind::Close){q.status=registry_handles.erase(q.handle)?0:6;return;}
        auto values=registry.find(base);if(values==registry.end()){q.status=6;return;}
        if(q.kind==Host::RegistryCall::Kind::Set){values->second[q.name]={q.type,q.data};q.status=0;return;}
        if(q.kind==Host::RegistryCall::Kind::Query){auto v=values->second.find(q.name);if(v==values->second.end()){q.status=2;return;}q.type=v->second.first;q.data=v->second.second;q.status=0;return;}
        if(q.kind==Host::RegistryCall::Kind::DeleteValue){q.status=values->second.erase(q.name)?0:2;return;}
        if(q.kind==Host::RegistryCall::Kind::DeleteKey){std::u16string path=full_path(base,q.subkey),prefix=path+u"\\";for(const auto& k:registry)if(k.first.compare(0,prefix.size(),prefix)==0){q.status=5;return;}q.status=registry.erase(path)?0:2;return;}
        if(q.kind==Host::RegistryCall::Kind::EnumValue){if(q.index>=values->second.size()){q.status=259;return;}auto it=values->second.begin();std::advance(it,q.index);q.name=it->first;q.type=it->second.first;q.data=it->second.second;q.status=0;return;}
        if(q.kind==Host::RegistryCall::Kind::EnumKey){std::u16string prefix=base+u"\\";std::vector<std::u16string> children;for(const auto& k:registry)if(k.first.compare(0,prefix.size(),prefix)==0){auto tail=k.first.substr(prefix.size());if(tail.find(u'\\')==std::u16string::npos)children.push_back(tail);}if(q.index>=children.size()){q.status=259;return;}q.name=children[q.index];q.status=0;return;}
        q.status=120;
    };
    host.random_bytes=[](uint8_t* out,uint32_t size){for(uint32_t i=0;i<size;++i)out[i]=uint8_t(i+1);return true;};
    Guest guest(mem, host, reg);
    guest.exe_path = "fixture-crt.exe"; guest.cmdline = guest.exe_path;
    guest.register_all();
    reg.add("msvcrt.dll","wcscmp",Conv::Cdecl,2,[&guest](Cpu& c)->uint32_t {
        auto left=guest.wstr(c.arg(0)),right=guest.wstr(c.arg(1));
        return left<right?uint32_t(-1):left>right?1u:0u;
    });
    Image img = load_pe32(mem, table, reg, file);
    guest.image_base = img.base;
    guest.exe_tls = img.tls;
    guest.add_module("fixture-crt.exe", img.base);
    map_thunk_page(mem, table);
    Cpu cpu(mem, table); // X86_DBT=1 enables the same per-process cache used by the thread/TLS fixtures.
    init_process(mem, cpu, img);
    if (mem.r32(PEB_ADDR + 0x18) != 0x50000000u) {
        std::fprintf(stderr, "X86-PEB-HEAP FAIL: ProcessHeap does not match GetProcessHeap\n"); return 1;
    }
    std::string fault;
    try { run_entry(cpu, img); } catch (const Fault& f) { fault = f.what(); }
    printf("guest: base=0x%08x entry=0x%08x imports=%u bound=%u relocs=%u\n", img.base, img.entry, img.imports, img.bound, img.relocations);
    printf("guest: instructions=%llu exit=%u%s%s\n", (unsigned long long)cpu.executed, cpu.exit_code,
           cpu.exited ? "" : " (not exited)", fault.empty() ? "" : (" fault: " + fault).c_str());
    fwrite(host.out.data(), 1, host.out.size(), stdout);
    if (!host.err.empty()) { fputs("--- stderr ---\n", stdout); fwrite(host.err.data(), 1, host.err.size(), stdout); }
    if (!fault.empty() || !cpu.exited) return 1;
    return int(cpu.exit_code);
}
