// SPDX-License-Identifier: GPL-3.0-or-later
// Run a 32-bit (PE32) executable in the in-process x86 interpreter, with the
// guest OS surface in x86_guest.h serving its imports.
//
// This is the launcher's PE32 entry point. It is deliberately one function with
// a structured result: a guest that faults reports the fault kind, the guest
// EIP and the instruction bytes, and the imports it could not bind are listed by
// name, so a milestone subset is never mistaken for general Win32 support.
// Nothing here touches the host's address space with a guest pointer: the guest
// address space is the interpreter's own page table (x86_mem.h).
#pragma once
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <condition_variable>
#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>
#if defined(_WIN32)
#include <winsock2.h>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#include "x86_guest.h"
#include "x86_play_result.h"
#include "x86_file_guard.h"
#if defined(_WIN32)
#include "../../../uwph/kernel32/route.h"
#endif
namespace x86 {
inline bool play_capture_nls_output(Host::NlsResponse& response, const void* output, size_t output_bytes,
                                    size_t required_bytes, bool output_null, uint32_t capacity) {
    if (!response.result || output_null || !capacity) return true;
    if (required_bytes > output_bytes || (required_bytes && !output)) return false;
    if (required_bytes) {
        const auto* bytes = static_cast<const uint8_t*>(output);
        response.output.assign(bytes, bytes + required_bytes);
    }
    return true;
}
#if defined(_WIN32)
inline void play_locale_call(Host::LocaleCall& q) {
    SYSTEMTIME st{}; if(q.has_system_time) memcpy(&st,q.system_time,sizeof(st));
    std::wstring fmt; if(q.has_format) fmt.assign(q.format.begin(),q.format.end());
    std::vector<wchar_t> out(q.buffer_chars>0?size_t(q.buffer_chars):0);
    wchar_t locale_name[LOCALE_NAME_MAX_LENGTH]{};
    SetLastError(ERROR_SUCCESS);
    if(!LCIDToLocaleName(q.locale,locale_name,LOCALE_NAME_MAX_LENGTH,0)){q.error=GetLastError();q.succeeded=false;q.result=0;return;}
    SetLastError(ERROR_SUCCESS);
    wchar_t* output=q.has_output_buffer&&!out.empty()?out.data():nullptr;
    int n=q.date?GetDateFormatEx(locale_name,q.flags,q.has_system_time?&st:nullptr,q.has_format?fmt.c_str():nullptr,output,q.buffer_chars,nullptr)
                :GetTimeFormatEx(locale_name,q.flags,q.has_system_time?&st:nullptr,q.has_format?fmt.c_str():nullptr,output,q.buffer_chars);
    q.result=n; q.succeeded=n!=0; q.error=q.succeeded?0:GetLastError();
    if(q.succeeded&&output){q.data.resize(size_t(n)*sizeof(wchar_t));memcpy(q.data.data(),out.data(),q.data.size());}
}
inline void play_socket_call(Host::SocketCall& q) {
    struct SockFdSet {
        uint32_t count = 0;
        uintptr_t array[1024]{};
    };
    struct SockTimeval {
        int32_t tv_sec = 0;
        int32_t tv_usec = 0;
    };
    struct SockInAddr {
        uint32_t addr_val = 0;
    };
    struct SockHostent {
        char* h_name;
        char** h_aliases;
        short h_addrtype;
        short h_length;
        char** h_addr_list;
    };
    static HMODULE module = LoadLibraryExW(L"ws2_32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    auto proc = [](const char* name) -> FARPROC {
        return module ? GetProcAddress(module, name) : nullptr;
    };
    using LastErrorFn = int (WSAAPI*)();
    auto last = reinterpret_cast<LastErrorFn>(proc("WSAGetLastError"));
    auto fail_last = [&](int fallback = 0) {
        q.last_error = last ? uint32_t(last()) : uint32_t(fallback);
    };
    switch (q.kind) {
    case Host::SocketCall::Kind::Startup: {
        using StartupFn = int (WSAAPI*)(WORD, LPWSADATA);
        auto startup = reinterpret_cast<StartupFn>(proc("WSAStartup"));
        q.supported = true;
        if (!startup) { q.result = 10091; q.last_error = 10091; return; }
        WSADATA native{};
        q.result = startup(q.version, &native);
        if (q.result) { q.last_error = uint32_t(q.result); return; }
        q.data.assign(400, 0);
        memcpy(q.data.data(), &native.wVersion, 2);
        memcpy(q.data.data() + 2, &native.wHighVersion, 2);
        memcpy(q.data.data() + 4, native.szDescription, std::min<size_t>(257, sizeof(native.szDescription)));
        memcpy(q.data.data() + 261, native.szSystemStatus, std::min<size_t>(129, sizeof(native.szSystemStatus)));
        memcpy(q.data.data() + 390, &native.iMaxSockets, 2);
        memcpy(q.data.data() + 392, &native.iMaxUdpDg, 2);
        return;
    }
    case Host::SocketCall::Kind::Cleanup: {
        using CleanupFn = int (WSAAPI*)();
        auto cleanup = reinterpret_cast<CleanupFn>(proc("WSACleanup"));
        q.supported = true;
        q.result = cleanup ? cleanup() : -1;
        if (q.result) fail_last(10093);
        return;
    }
    case Host::SocketCall::Kind::LastError:
        q.supported = true;
        q.result = last ? last() : 10093;
        return;
    case Host::SocketCall::Kind::Socket: {
        using Fn = uintptr_t (WSAAPI*)(int, int, int);
        auto fn = reinterpret_cast<Fn>(proc("socket"));
        if (!fn) return;
        q.supported = true;
        const uintptr_t s = fn(int(q.args[0]), int(q.args[1]), int(q.args[2]));
        if (s == ~uintptr_t(0)) { q.socket = ~uintptr_t(0); q.result = -1; fail_last(10022); }
        else { q.socket = s; q.result = 0; }
        return;
    }
    case Host::SocketCall::Kind::CloseSocket: {
        using Fn = int (WSAAPI*)(uintptr_t);
        auto fn = reinterpret_cast<Fn>(proc("closesocket"));
        if (!fn) return;
        q.supported = true;
        q.result = fn(q.socket);
        if (q.result < 0) fail_last(10038);
        return;
    }
    case Host::SocketCall::Kind::Bind:
    case Host::SocketCall::Kind::Connect: {
        using Fn = int (WSAAPI*)(uintptr_t, const void*, int);
        auto fn = reinterpret_cast<Fn>(proc(q.kind == Host::SocketCall::Kind::Bind ? "bind" : "connect"));
        if (!fn) return;
        q.supported = true;
        q.result = fn(q.socket, q.addr.empty() ? nullptr : q.addr.data(), int(q.addr.size()));
        if (q.result < 0) fail_last(10038);
        return;
    }
    case Host::SocketCall::Kind::Listen: {
        using Fn = int (WSAAPI*)(uintptr_t, int);
        auto fn = reinterpret_cast<Fn>(proc("listen"));
        if (!fn) return;
        q.supported = true;
        q.result = fn(q.socket, int(q.args[0]));
        if (q.result < 0) fail_last(10038);
        return;
    }
    case Host::SocketCall::Kind::Accept: {
        using Fn = uintptr_t (WSAAPI*)(uintptr_t, void*, int*);
        auto fn = reinterpret_cast<Fn>(proc("accept"));
        if (!fn) return;
        q.supported = true;
        int len = int(q.args[0] > 4096u ? 4096u : q.args[0]);
        std::vector<uint8_t> buf(size_t(len > 0 ? len : 1), 0);
        // A caller that passed an address with zero capacity must still hand Winsock a non-null pointer, so it reports WSAEFAULT.
        const uintptr_t s = fn(q.socket, q.has_addr ? buf.data() : nullptr, q.has_addr ? &len : nullptr);
        if (s == ~uintptr_t(0)) { q.socket = ~uintptr_t(0); q.result = -1; fail_last(10038); }
        else {
            q.socket = s;
            q.result = 0;
            if (q.has_addr) {
                q.args[0] = uint32_t(len < 0 ? 0 : len);
                const size_t n = len < 0 ? 0u : (len > 4096 ? 4096u : size_t(len));
                buf.resize(n);
                q.addr = std::move(buf);
            }
        }
        return;
    }
    case Host::SocketCall::Kind::Shutdown: {
        using Fn = int (WSAAPI*)(uintptr_t, int);
        auto fn = reinterpret_cast<Fn>(proc("shutdown"));
        if (!fn) return;
        q.supported = true;
        q.result = fn(q.socket, int(q.args[0]));
        if (q.result < 0) fail_last(10038);
        return;
    }
    case Host::SocketCall::Kind::Send: {
        using Fn = int (WSAAPI*)(uintptr_t, const char*, int, int);
        auto fn = reinterpret_cast<Fn>(proc("send"));
        if (!fn) return;
        q.supported = true;
        q.result = fn(q.socket, q.data.empty() ? "" : reinterpret_cast<const char*>(q.data.data()), int(q.data.size()), int(q.args[0]));
        if (q.result < 0) fail_last(10038);
        return;
    }
    case Host::SocketCall::Kind::Recv: {
        using Fn = int (WSAAPI*)(uintptr_t, char*, int, int);
        auto fn = reinterpret_cast<Fn>(proc("recv"));
        if (!fn) return;
        q.supported = true;
        const uint32_t cap = q.args[0] > (16u << 20) ? (16u << 20) : q.args[0];
        q.data.resize(cap ? cap : 1u);
        q.result = fn(q.socket, reinterpret_cast<char*>(q.data.data()), int(cap), int(q.args[1]));
        if (q.result < 0) {
            fail_last(10038);
            // WSAEMSGSIZE still delivers the truncated prefix of the datagram.
            if (q.last_error == 10040) q.data.resize(cap); else q.data.clear();
        }
        else q.data.resize(size_t(q.result));
        return;
    }
    case Host::SocketCall::Kind::SendTo: {
        using Fn = int (WSAAPI*)(uintptr_t, const char*, int, int, const void*, int);
        auto fn = reinterpret_cast<Fn>(proc("sendto"));
        if (!fn) return;
        q.supported = true;
        const void* to = (q.has_addr && !q.addr.empty()) ? q.addr.data() : nullptr;
        const int tolen = q.has_addr ? int(q.addr.size()) : 0;
        q.result = fn(q.socket, q.data.empty() ? "" : reinterpret_cast<const char*>(q.data.data()), int(q.data.size()), int(q.args[0]), to, tolen);
        if (q.result < 0) fail_last(10038);
        return;
    }
    case Host::SocketCall::Kind::RecvFrom: {
        using Fn = int (WSAAPI*)(uintptr_t, char*, int, int, void*, int*);
        auto fn = reinterpret_cast<Fn>(proc("recvfrom"));
        if (!fn) return;
        q.supported = true;
        const uint32_t cap = q.args[0] > (16u << 20) ? (16u << 20) : q.args[0];
        q.data.resize(cap ? cap : 1u);
        int fromlen = int(q.args[2] > 4096u ? 4096u : q.args[2]);
        std::vector<uint8_t> buf(size_t(fromlen > 0 ? fromlen : 1), 0);
        q.result = fn(q.socket, reinterpret_cast<char*>(q.data.data()), int(cap), int(q.args[1]),
                      q.has_addr ? buf.data() : nullptr, q.has_addr ? &fromlen : nullptr);  // zero capacity stays non-null so Winsock sees the caller's own from/fromlen pair
        if (q.result < 0) {
            fail_last(10038);
            if (q.last_error == 10040) {  // WSAEMSGSIZE: keep the truncated prefix and the sender address
                q.data.resize(cap);
                if (q.has_addr) {
                    q.args[2] = uint32_t(fromlen < 0 ? 0 : fromlen);
                    buf.resize(fromlen < 0 ? 0u : (fromlen > 4096 ? 4096u : size_t(fromlen)));
                    q.addr = std::move(buf);
                }
            } else q.data.clear();
        }
        else {
            q.data.resize(size_t(q.result));
            if (q.has_addr) {
                q.args[2] = uint32_t(fromlen < 0 ? 0 : fromlen);
                const size_t n = fromlen < 0 ? 0u : (fromlen > 4096 ? 4096u : size_t(fromlen));
                buf.resize(n);
                q.addr = std::move(buf);
            }
        }
        return;
    }
    case Host::SocketCall::Kind::SetSockOpt: {
        using Fn = int (WSAAPI*)(uintptr_t, int, int, const char*, int);
        auto fn = reinterpret_cast<Fn>(proc("setsockopt"));
        if (!fn) return;
        q.supported = true;
        q.result = fn(q.socket, int(q.args[0]), int(q.args[1]),
                      q.data.empty() ? nullptr : reinterpret_cast<const char*>(q.data.data()), int(q.data.size()));
        if (q.result < 0) fail_last(10038);
        return;
    }
    case Host::SocketCall::Kind::GetSockOpt: {
        using Fn = int (WSAAPI*)(uintptr_t, int, int, char*, int*);
        auto fn = reinterpret_cast<Fn>(proc("getsockopt"));
        if (!fn) return;
        q.supported = true;
        int olen = int(q.args[2] > 4096u ? 4096u : q.args[2]);
        std::vector<uint8_t> buf(size_t(olen > 0 ? olen : 1), 0);
        q.result = fn(q.socket, int(q.args[0]), int(q.args[1]),
                      q.has_addr && olen > 0 ? reinterpret_cast<char*>(buf.data()) : nullptr, &olen);
        if (q.result < 0) { q.data.clear(); fail_last(10038); }
        else {
            q.args[2] = uint32_t(olen < 0 ? 0 : olen);
            const size_t n = olen < 0 ? 0u : (olen > 4096 ? 4096u : size_t(olen));
            buf.resize(n);
            q.data = std::move(buf);
        }
        return;
    }
    case Host::SocketCall::Kind::IoctlSocket: {
        using Fn = int (WSAAPI*)(uintptr_t, long, unsigned long*);
        auto fn = reinterpret_cast<Fn>(proc("ioctlsocket"));
        if (!fn) return;
        q.supported = true;
        unsigned long val = q.args[1];
        q.result = fn(q.socket, long(int32_t(q.args[0])), &val);
        if (q.result < 0) fail_last(10038);
        else q.args[1] = uint32_t(val);
        return;
    }
    case Host::SocketCall::Kind::GetSockName:
    case Host::SocketCall::Kind::GetPeerName: {
        using Fn = int (WSAAPI*)(uintptr_t, void*, int*);
        auto fn = reinterpret_cast<Fn>(proc(q.kind == Host::SocketCall::Kind::GetSockName ? "getsockname" : "getpeername"));
        if (!fn) return;
        q.supported = true;
        int len = int(q.args[0] > 4096u ? 4096u : q.args[0]);
        std::vector<uint8_t> buf(size_t(len > 0 ? len : 1), 0);
        q.result = fn(q.socket, len > 0 ? buf.data() : nullptr, &len);
        if (q.result < 0) fail_last(10038);
        else {
            q.args[0] = uint32_t(len < 0 ? 0 : len);
            const size_t n = len < 0 ? 0u : (len > 4096 ? 4096u : size_t(len));
            buf.resize(n);
            q.addr = std::move(buf);
        }
        return;
    }
    case Host::SocketCall::Kind::GetHostName: {
        using Fn = int (WSAAPI*)(char*, int);
        auto fn = reinterpret_cast<Fn>(proc("gethostname"));
        if (!fn) return;
        q.supported = true;
        const int cap = int(q.args[0] > 4096u ? 4096u : q.args[0]);
        std::vector<char> buf(size_t(cap > 0 ? cap : 1), 0);
        q.result = fn(cap > 0 ? buf.data() : nullptr, cap);
        if (q.result < 0) fail_last(10014);
        else if (cap > 0) {
            size_t len = 0;
            while (len < size_t(cap) && buf[len]) ++len;
            q.name.assign(buf.data(), len);
        }
        return;
    }
    case Host::SocketCall::Kind::Select: {
        using Fn = int (WSAAPI*)(int, SockFdSet*, SockFdSet*, SockFdSet*, const SockTimeval*);
        auto fn = reinterpret_cast<Fn>(proc("select"));
        if (!fn) return;
        q.supported = true;
        std::vector<SockFdSet> rbuf, wbuf, ebuf;
        auto pack = [](const std::vector<uintptr_t>& src, std::vector<SockFdSet>& dst) -> SockFdSet* {
            if (src.empty()) return nullptr;
            dst.resize(1);
            const size_t n = src.size() > 1024u ? 1024u : src.size();
            dst[0].count = uint32_t(n);
            for (size_t i = 0; i < n; ++i) dst[0].array[i] = src[i];
            return dst.data();
        };
        SockFdSet* rfds = pack(q.read_fds, rbuf);
        SockFdSet* wfds = pack(q.write_fds, wbuf);
        SockFdSet* efds = pack(q.except_fds, ebuf);
        SockTimeval tv{q.timeout_sec, q.timeout_usec};
        q.result = fn(int(q.args[0]), rfds, wfds, efds, q.has_timeout ? &tv : nullptr);
        if (q.result < 0) { fail_last(10022); }
        else {
            if (rfds) {
                const size_t n = rfds->count > 1024u ? 1024u : size_t(rfds->count);
                q.read_fds.assign(rfds->array, rfds->array + n);
            }
            if (wfds) {
                const size_t n = wfds->count > 1024u ? 1024u : size_t(wfds->count);
                q.write_fds.assign(wfds->array, wfds->array + n);
            }
            if (efds) {
                const size_t n = efds->count > 1024u ? 1024u : size_t(efds->count);
                q.except_fds.assign(efds->array, efds->array + n);
            }
        }
        return;
    }
    case Host::SocketCall::Kind::InetNtoa: {
        using Fn = char* (WSAAPI*)(SockInAddr);
        auto fn = reinterpret_cast<Fn>(proc("inet_ntoa"));
        if (!fn) return;
        q.supported = true;
        SockInAddr in{q.args[0]};
        const char* s = fn(in);
        if (!s) { q.result = -1; fail_last(10022); }
        else { q.name = s; q.result = 0; }
        return;
    }
    case Host::SocketCall::Kind::GetHostByName:
    case Host::SocketCall::Kind::GetHostByAddr: {
        const SockHostent* he = nullptr;
        if (q.kind == Host::SocketCall::Kind::GetHostByName) {
            using Fn = SockHostent* (WSAAPI*)(const char*);
            auto fn = reinterpret_cast<Fn>(proc("gethostbyname"));
            if (!fn) return;
            q.supported = true;
            he = fn(q.has_addr ? q.name.c_str() : nullptr);
        } else {
            using Fn = SockHostent* (WSAAPI*)(const char*, int, int);
            auto fn = reinterpret_cast<Fn>(proc("gethostbyaddr"));
            if (!fn) return;
            q.supported = true;
            const char* addr = (q.has_addr && !q.addr.empty()) ? reinterpret_cast<const char*>(q.addr.data()) : nullptr;
            he = fn(addr, int(q.addr.size()), int(q.args[0]));
        }
        if (!he) { q.result = -1; fail_last(11001); return; }
        q.result = 0;
        q.name = he->h_name ? he->h_name : "";
        q.host_addrtype = he->h_addrtype;
        q.host_length = he->h_length;
        q.host_aliases.clear();
        if (he->h_aliases) {
            for (size_t i = 0; i < 16 && he->h_aliases[i]; ++i)
                q.host_aliases.emplace_back(he->h_aliases[i]);
        }
        q.host_addrs.clear();
        if (he->h_addr_list && he->h_length > 0 && he->h_length <= 64) {
            for (size_t i = 0; i < 16 && he->h_addr_list[i]; ++i) {
                const auto* p = reinterpret_cast<const uint8_t*>(he->h_addr_list[i]);
                q.host_addrs.emplace_back(p, p + size_t(he->h_length));
            }
        }
        return;
    }
    }
}
inline void play_file_call(Host::FileCall& q) {
    auto failed=[&](){q.error=GetLastError();};
    auto native=[&](const char* name)->uintptr_t { static HMODULE module=LoadLibraryExW(L"kernel32.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);return module?reinterpret_cast<uintptr_t>(GetProcAddress(module,name)):0; };
    switch(q.kind) {
    case Host::FileCall::Kind::CreateA: { HANDLE h=kernel32_core::create_file_a(q.path_a.c_str(),q.args[0],q.args[1],nullptr,q.args[2],q.args[3],(HANDLE)(uintptr_t)q.template_handle);q.value=(uintptr_t)h;q.succeeded=h!=INVALID_HANDLE_VALUE;failed();break; }
    case Host::FileCall::Kind::CreateW: { std::wstring p(q.path_w.begin(),q.path_w.end());HANDLE h=kernel32_core::create_file_w(p.c_str(),q.args[0],q.args[1],nullptr,q.args[2],q.args[3],(HANDLE)(uintptr_t)q.template_handle);q.value=(uintptr_t)h;q.succeeded=h!=INVALID_HANDLE_VALUE;failed();break; }
    case Host::FileCall::Kind::Close:q.succeeded=kernel32_core::close_handle((HANDLE)(uintptr_t)q.handle)!=FALSE;if(!q.succeeded)failed();break;
    case Host::FileCall::Kind::Read:{q.data.resize(q.args[0]);DWORD n=0;q.succeeded=kernel32_core::read_file((HANDLE)(uintptr_t)q.handle,q.data.data(),q.args[0],&n,nullptr)!=FALSE;q.args[1]=n;q.data.resize(n);if(!q.succeeded)failed();break;}
    case Host::FileCall::Kind::Write:{using Fn=BOOL(WINAPI*)(HANDLE,LPCVOID,DWORD,LPDWORD,LPOVERLAPPED);auto fn=(Fn)kernel32_core::resolve_file("kernel32.dll","WriteFile");DWORD n=0;q.succeeded=fn&&fn((HANDLE)(uintptr_t)q.handle,q.data.data(),DWORD(q.data.size()),&n,nullptr)!=FALSE;q.args[0]=n;if(!q.succeeded)failed();break;}
    case Host::FileCall::Kind::Size:{DWORD high=0,low=kernel32_core::file_size((HANDLE)(uintptr_t)q.handle,q.args[0]?&high:nullptr);q.value=low;q.args[1]=high;q.error=GetLastError();q.succeeded=low!=INVALID_FILE_SIZE||q.error==ERROR_SUCCESS;break;}
    case Host::FileCall::Kind::Time:{FILETIME t[3]{};using Fn=BOOL(WINAPI*)(HANDLE,LPFILETIME,LPFILETIME,LPFILETIME);auto fn=(Fn)kernel32_core::resolve_file("kernel32.dll","GetFileTime");q.succeeded=fn&&(fn((HANDLE)(uintptr_t)q.handle,q.args[0]?&t[0]:nullptr,q.args[1]?&t[1]:nullptr,q.args[2]?&t[2]:nullptr)!=FALSE);q.data.resize(sizeof(t));memcpy(q.data.data(),t,sizeof(t));if(!q.succeeded)failed();break;}
    case Host::FileCall::Kind::AttributesA:{
        if(q.operation==Host::FileCall::Operation::CreateDirectoryA){SetLastError(ERROR_SUCCESS);q.succeeded=CreateDirectoryA(q.path_a.c_str(),nullptr)!=FALSE;if(!q.succeeded)failed();}
        else if(q.operation==Host::FileCall::Operation::DeleteA){SetLastError(ERROR_SUCCESS);q.succeeded=DeleteFileA(q.path_a.c_str())!=FALSE;if(!q.succeeded)failed();}
        else if(q.operation==Host::FileCall::Operation::DeleteW){std::wstring p(q.path_w.begin(),q.path_w.end());SetLastError(ERROR_SUCCESS);q.succeeded=DeleteFileW(p.c_str())!=FALSE;if(!q.succeeded)failed();}
        else if(q.args[1]){using Fn=BOOL(WINAPI*)(LPCWSTR,GET_FILEEX_INFO_LEVELS,LPVOID);auto fn=(Fn)kernel32_core::resolve_file("kernel32.dll","GetFileAttributesExW");  // the file route has no GetFileAttributesExA, so widen the ACP path
        SetLastError(ERROR_SUCCESS);
        int need=MultiByteToWideChar(CP_ACP,0,q.path_a.c_str(),-1,nullptr,0);
        std::wstring wide(need>0?size_t(need):0,L'\0');
        int conv=need>0?MultiByteToWideChar(CP_ACP,0,q.path_a.c_str(),-1,wide.data(),need):0;
        if(conv<=0){q.data.clear();q.succeeded=false;failed();break;}
        WIN32_FILE_ATTRIBUTE_DATA d{};SetLastError(ERROR_SUCCESS);q.succeeded=fn&&fn(wide.c_str(),GET_FILEEX_INFO_LEVELS(q.args[0]),&d);q.data.resize(sizeof(d));memcpy(q.data.data(),&d,sizeof(d));if(!q.succeeded)failed();}
        else {using Fn=DWORD(WINAPI*)(LPCSTR);auto fn=(Fn)kernel32_core::resolve_file("kernel32.dll","GetFileAttributesA");SetLastError(ERROR_SUCCESS);q.value=fn?fn(q.path_a.c_str()):INVALID_FILE_ATTRIBUTES;q.succeeded=q.value!=INVALID_FILE_ATTRIBUTES;if(!q.succeeded)failed();}break;}
    case Host::FileCall::Kind::Seek:{using Fn=DWORD(WINAPI*)(HANDLE,LONG,PLONG,DWORD);auto fn=(Fn)kernel32_core::resolve_file("kernel32.dll","SetFilePointer");LONG high=LONG(q.args[1]);SetLastError(ERROR_SUCCESS);DWORD low=fn?fn((HANDLE)(uintptr_t)q.handle,LONG(q.args[0]),q.args[3]?&high:nullptr,q.args[2]):INVALID_SET_FILE_POINTER;q.value=low;q.args[1]=DWORD(high);q.error=GetLastError();q.succeeded=low!=INVALID_SET_FILE_POINTER||q.error==ERROR_SUCCESS;break;}
    case Host::FileCall::Kind::SeekEx:{using Fn=BOOL(WINAPI*)(HANDLE,LARGE_INTEGER,PLARGE_INTEGER,DWORD);auto fn=(Fn)kernel32_core::resolve_file("kernel32.dll","SetFilePointerEx");LARGE_INTEGER distance{},position{};distance.QuadPart=q.distance;SetLastError(ERROR_SUCCESS);q.succeeded=fn&&fn((HANDLE)(uintptr_t)q.handle,distance,q.args[0]?&position:nullptr,q.method)!=FALSE;q.error=fn?GetLastError():ERROR_PROC_NOT_FOUND;if(q.succeeded)q.position=position.QuadPart;break;}
    case Host::FileCall::Kind::End:q.succeeded=SetEndOfFile((HANDLE)(uintptr_t)q.handle)!=FALSE;if(!q.succeeded)failed();break;
    case Host::FileCall::Kind::TimeConvert:{
        if(q.operation==Host::FileCall::Operation::SystemToFileTime){SYSTEMTIME in{};FILETIME out{};memcpy(&in,q.data.data(),sizeof(in));SetLastError(ERROR_SUCCESS);q.succeeded=SystemTimeToFileTime(&in,&out)!=FALSE;if(q.succeeded){q.data.resize(sizeof(out));memcpy(q.data.data(),&out,sizeof(out));}}
        else {FILETIME in{};SYSTEMTIME out{};memcpy(&in,q.data.data(),8);q.succeeded=FileTimeToSystemTime(&in,&out)!=FALSE;q.data.resize(sizeof(out));memcpy(q.data.data(),&out,sizeof(out));}
        if(!q.succeeded)failed();break;}
    case Host::FileCall::Kind::TimeLocal:{
        if(q.operation==Host::FileCall::Operation::SystemToTzLocal){SYSTEMTIME in{},out{};TIME_ZONE_INFORMATION tz{};memcpy(&in,q.data.data(),sizeof(in));if(q.args[0])memcpy(&tz,q.data.data()+sizeof(in),sizeof(tz));SetLastError(ERROR_SUCCESS);q.succeeded=SystemTimeToTzSpecificLocalTime(q.args[0]?&tz:nullptr,&in,&out)!=FALSE;if(q.succeeded){q.data.resize(sizeof(out));memcpy(q.data.data(),&out,sizeof(out));}}
        else {FILETIME in{},out{};memcpy(&in,q.data.data(),8);q.succeeded=FileTimeToLocalFileTime(&in,&out)!=FALSE;q.data.resize(sizeof(out));memcpy(q.data.data(),&out,8);}
        if(!q.succeeded)failed();break;}
    case Host::FileCall::Kind::CreateDirectoryW:{using Fn=BOOL(WINAPI*)(LPCWSTR,LPSECURITY_ATTRIBUTES);auto fn=(Fn)kernel32_core::resolve_file("kernel32.dll","CreateDirectoryW");std::wstring p(q.path_w.begin(),q.path_w.end());SetLastError(ERROR_SUCCESS);q.succeeded=fn&&fn(p.c_str(),nullptr);if(!q.succeeded)failed();break;}
    case Host::FileCall::Kind::RemoveDirectoryW:{using Fn=BOOL(WINAPI*)(LPCWSTR);auto fn=(Fn)kernel32_core::resolve_file("kernel32.dll","RemoveDirectoryW");std::wstring p(q.path_w.begin(),q.path_w.end());SetLastError(ERROR_SUCCESS);q.succeeded=fn&&fn(p.c_str());if(!q.succeeded)failed();break;}
    case Host::FileCall::Kind::RemoveDirectoryA:{using Fn=BOOL(WINAPI*)(LPCSTR);auto fn=(Fn)native("RemoveDirectoryA");SetLastError(ERROR_SUCCESS);q.succeeded=fn&&fn(q.path_a.c_str());if(!q.succeeded)failed();break;}
    case Host::FileCall::Kind::GetCurrentDirectoryA:{using Fn=DWORD(WINAPI*)(DWORD,LPSTR);auto fn=(Fn)native("GetCurrentDirectoryA");q.data.resize(size_t(q.args[0]));q.value=fn?fn(q.args[0],q.data.empty()?nullptr:(LPSTR)q.data.data()):0;q.succeeded=q.value!=0;if(!q.succeeded)failed();break;}
    case Host::FileCall::Kind::GetCurrentDirectoryW:{using Fn=DWORD(WINAPI*)(DWORD,LPWSTR);auto fn=(Fn)native("GetCurrentDirectoryW");q.data.resize(size_t(q.args[0])*2);q.value=fn?fn(q.args[0],q.data.empty()?nullptr:(LPWSTR)q.data.data()):0;q.succeeded=q.value!=0;if(!q.succeeded)failed();break;}
    case Host::FileCall::Kind::SetCurrentDirectoryA:{using Fn=BOOL(WINAPI*)(LPCSTR);auto fn=(Fn)native("SetCurrentDirectoryA");SetLastError(ERROR_SUCCESS);q.succeeded=fn&&fn(q.path_a.c_str());if(!q.succeeded)failed();break;}
    case Host::FileCall::Kind::SetCurrentDirectoryW:{using Fn=BOOL(WINAPI*)(LPCWSTR);auto fn=(Fn)native("SetCurrentDirectoryW");std::wstring p(q.path_w.begin(),q.path_w.end());SetLastError(ERROR_SUCCESS);q.succeeded=fn&&fn(p.c_str());if(!q.succeeded)failed();break;}
    case Host::FileCall::Kind::FindFirstA:{using Fn=HANDLE(WINAPI*)(LPCSTR,LPWIN32_FIND_DATAA);SetLastError(ERROR_SUCCESS);auto fn=(Fn)native("FindFirstFileA");WIN32_FIND_DATAA d{};HANDLE h=fn?fn(q.path_a.c_str(),&d):INVALID_HANDLE_VALUE;q.value=(uintptr_t)h;q.succeeded=h!=INVALID_HANDLE_VALUE;q.data.resize(sizeof(d));memcpy(q.data.data(),&d,sizeof(d));if(!q.succeeded)failed();break;}
    case Host::FileCall::Kind::FindFirstW:{using Fn=HANDLE(WINAPI*)(LPCWSTR,LPWIN32_FIND_DATAW);SetLastError(ERROR_SUCCESS);auto fn=(Fn)kernel32_core::resolve_file("kernel32.dll","FindFirstFileW");WIN32_FIND_DATAW d{};std::wstring p(q.path_w.begin(),q.path_w.end());HANDLE h=fn?fn(p.c_str(),&d):INVALID_HANDLE_VALUE;q.value=(uintptr_t)h;q.succeeded=h!=INVALID_HANDLE_VALUE;q.data.resize(sizeof(d));memcpy(q.data.data(),&d,sizeof(d));if(!q.succeeded)failed();break;}
    case Host::FileCall::Kind::FindFirstExA:{using Fn=HANDLE(WINAPI*)(LPCSTR,FINDEX_INFO_LEVELS,LPVOID,FINDEX_SEARCH_OPS,LPVOID,DWORD);SetLastError(ERROR_SUCCESS);auto fn=(Fn)native("FindFirstFileExA");WIN32_FIND_DATAA d{};HANDLE h=fn?fn(q.path_a.c_str(),FINDEX_INFO_LEVELS(q.args[0]),&d,FINDEX_SEARCH_OPS(q.args[1]),nullptr,q.args[2]):INVALID_HANDLE_VALUE;q.value=(uintptr_t)h;q.succeeded=h!=INVALID_HANDLE_VALUE;q.data.resize(sizeof(d));memcpy(q.data.data(),&d,sizeof(d));if(!q.succeeded)failed();break;}
    case Host::FileCall::Kind::FindFirstExW:{using Fn=HANDLE(WINAPI*)(LPCWSTR,FINDEX_INFO_LEVELS,LPVOID,FINDEX_SEARCH_OPS,LPVOID,DWORD);SetLastError(ERROR_SUCCESS);auto fn=(Fn)kernel32_core::resolve_file("kernel32.dll","FindFirstFileExW");WIN32_FIND_DATAW d{};std::wstring p(q.path_w.begin(),q.path_w.end());HANDLE h=fn?fn(p.c_str(),FINDEX_INFO_LEVELS(q.args[0]),&d,FINDEX_SEARCH_OPS(q.args[1]),nullptr,q.args[2]):INVALID_HANDLE_VALUE;q.value=(uintptr_t)h;q.succeeded=h!=INVALID_HANDLE_VALUE;q.data.resize(sizeof(d));memcpy(q.data.data(),&d,sizeof(d));if(!q.succeeded)failed();break;}
    case Host::FileCall::Kind::FindNextA:{using Fn=BOOL(WINAPI*)(HANDLE,LPWIN32_FIND_DATAA);SetLastError(ERROR_SUCCESS);auto fn=(Fn)native("FindNextFileA");WIN32_FIND_DATAA d{};q.succeeded=fn&&fn((HANDLE)(uintptr_t)q.handle,&d);q.data.resize(sizeof(d));memcpy(q.data.data(),&d,sizeof(d));if(!q.succeeded)failed();break;}
    case Host::FileCall::Kind::FindNextW:{using Fn=BOOL(WINAPI*)(HANDLE,LPWIN32_FIND_DATAW);SetLastError(ERROR_SUCCESS);auto fn=(Fn)kernel32_core::resolve_file("kernel32.dll","FindNextFileW");WIN32_FIND_DATAW d{};q.succeeded=fn&&fn((HANDLE)(uintptr_t)q.handle,&d);q.data.resize(sizeof(d));memcpy(q.data.data(),&d,sizeof(d));if(!q.succeeded)failed();break;}
    case Host::FileCall::Kind::FindClose:{using Fn=BOOL(WINAPI*)(HANDLE);auto fn=(Fn)kernel32_core::resolve_file("kernel32.dll","FindClose");q.succeeded=fn&&fn((HANDLE)(uintptr_t)q.handle);if(!q.succeeded)failed();break;}
    case Host::FileCall::Kind::SetTime:{using Fn=BOOL(WINAPI*)(HANDLE,const FILETIME*,const FILETIME*,const FILETIME*);auto fn=(Fn)kernel32_core::resolve_file("kernel32.dll","SetFileTime");FILETIME t[3]{};if(q.data.size()<sizeof(t)){q.error=87;break;}memcpy(t,q.data.data(),sizeof(t));SetLastError(ERROR_SUCCESS);q.succeeded=fn&&fn((HANDLE)(uintptr_t)q.handle,q.args[0]?&t[0]:nullptr,q.args[1]?&t[1]:nullptr,q.args[2]?&t[2]:nullptr)!=FALSE;if(!q.succeeded)failed();break;}
    case Host::FileCall::Kind::SetAttributesW:{using Fn=BOOL(WINAPI*)(LPCWSTR,DWORD);auto fn=(Fn)native("SetFileAttributesW");std::wstring p(q.path_w.begin(),q.path_w.end());SetLastError(ERROR_SUCCESS);q.succeeded=fn&&fn(p.c_str(),DWORD(q.args[0]))!=FALSE;if(!q.succeeded)failed();break;}
    case Host::FileCall::Kind::Copy:{
        if(q.operation==Host::FileCall::Operation::CopyFileA){using Fn=BOOL(WINAPI*)(LPCSTR,LPCSTR,BOOL);auto fn=(Fn)native("CopyFileA");SetLastError(ERROR_SUCCESS);q.succeeded=fn&&fn(q.path_a.c_str(),q.path2_a.c_str(),BOOL(q.args[0]))!=FALSE;}
        else{using Fn=BOOL(WINAPI*)(LPCWSTR,LPCWSTR,BOOL);auto fn=(Fn)native("CopyFileW");std::wstring a(q.path_w.begin(),q.path_w.end()),b(q.path2_w.begin(),q.path2_w.end());SetLastError(ERROR_SUCCESS);q.succeeded=fn&&fn(a.c_str(),b.c_str(),BOOL(q.args[0]))!=FALSE;}
        if(!q.succeeded)failed();break;}
    case Host::FileCall::Kind::Move:{
        if(q.operation==Host::FileCall::Operation::MoveFileExW){using Fn=BOOL(WINAPI*)(LPCWSTR,LPCWSTR,DWORD);auto fn=(Fn)native("MoveFileExW");std::wstring a(q.path_w.begin(),q.path_w.end()),b(q.path2_w.begin(),q.path2_w.end());SetLastError(ERROR_SUCCESS);q.succeeded=fn&&fn(a.c_str(),b.c_str(),DWORD(q.args[0]))!=FALSE;}
        else if(q.operation==Host::FileCall::Operation::MoveFileA){using Fn=BOOL(WINAPI*)(LPCSTR,LPCSTR);auto fn=(Fn)native("MoveFileA");SetLastError(ERROR_SUCCESS);q.succeeded=fn&&fn(q.path_a.c_str(),q.path2_a.c_str())!=FALSE;}
        else{using Fn=BOOL(WINAPI*)(LPCSTR,LPCSTR,DWORD);auto fn=(Fn)native("MoveFileExA");SetLastError(ERROR_SUCCESS);q.succeeded=fn&&fn(q.path_a.c_str(),q.path2_a.c_str(),DWORD(q.args[0]))!=FALSE;}
        if(!q.succeeded)failed();break;}
    case Host::FileCall::Kind::Lock:case Host::FileCall::Kind::Unlock:{using Fn=BOOL(WINAPI*)(HANDLE,DWORD,DWORD,DWORD,DWORD);auto fn=(Fn)kernel32_core::resolve_file("kernel32.dll",q.kind==Host::FileCall::Kind::Lock?"LockFile":"UnlockFile");SetLastError(ERROR_SUCCESS);q.succeeded=fn&&fn((HANDLE)(uintptr_t)q.handle,q.args[0],q.args[1],q.args[2],q.args[3])!=FALSE;if(!q.succeeded)failed();break;}
    case Host::FileCall::Kind::TempPathW:{using Fn=DWORD(WINAPI*)(DWORD,LPWSTR);auto fn=(Fn)native("GetTempPathW");std::vector<wchar_t> buf(size_t(q.args[0])+1);SetLastError(ERROR_SUCCESS);q.value=fn?fn(q.args[0],buf.data()):0;q.succeeded=q.value!=0;if(q.succeeded&&q.value<q.args[0]){q.data.resize(size_t(q.value)*2);memcpy(q.data.data(),buf.data(),q.data.size());}if(!q.succeeded)failed();break;}
    case Host::FileCall::Kind::TempFileNameW:{using Fn=UINT(WINAPI*)(LPCWSTR,LPCWSTR,UINT,LPWSTR);auto fn=(Fn)native("GetTempFileNameW");std::wstring d(q.path_w.begin(),q.path_w.end()),p(q.path2_w.begin(),q.path2_w.end());std::vector<wchar_t> out(MAX_PATH);SetLastError(ERROR_SUCCESS);q.value=fn?fn(d.c_str(),p.c_str(),UINT(q.args[0]),out.data()):0;q.succeeded=q.value!=0;if(q.succeeded){std::wstring name(out.data());q.data.resize(name.size()*2);memcpy(q.data.data(),name.data(),q.data.size());}if(!q.succeeded)failed();break;}
    case Host::FileCall::Kind::DiskFreeW:{using Fn=BOOL(WINAPI*)(LPCWSTR,LPDWORD,LPDWORD,LPDWORD,LPDWORD);auto fn=(Fn)native("GetDiskFreeSpaceW");std::wstring p(q.path_w.begin(),q.path_w.end());DWORD v[4]{};SetLastError(ERROR_SUCCESS);q.succeeded=fn&&fn(p.c_str(),&v[0],&v[1],&v[2],&v[3])!=FALSE;for(unsigned i=0;i<4;++i)q.args[i]=v[i];if(!q.succeeded)failed();break;}
    case Host::FileCall::Kind::DiskFreeExA:case Host::FileCall::Kind::DiskFreeExW:{using Fn=BOOL(WINAPI*)(LPCVOID,PULARGE_INTEGER,PULARGE_INTEGER,PULARGE_INTEGER);bool wide=q.kind==Host::FileCall::Kind::DiskFreeExW;auto fn=(Fn)native(wide?"GetDiskFreeSpaceExW":"GetDiskFreeSpaceExA");std::wstring w(q.path_w.begin(),q.path_w.end());ULARGE_INTEGER v[3]{};SetLastError(ERROR_SUCCESS);q.succeeded=fn&&fn(wide?(LPCVOID)w.c_str():(LPCVOID)q.path_a.c_str(),&v[0],&v[1],&v[2])!=FALSE;q.data.resize(sizeof(v));memcpy(q.data.data(),v,sizeof(v));if(!q.succeeded)failed();break;}
    case Host::FileCall::Kind::DriveTypeW:{using Fn=UINT(WINAPI*)(LPCWSTR);auto fn=(Fn)native("GetDriveTypeW");std::wstring p(q.path_w.begin(),q.path_w.end());q.value=fn?fn(p.c_str()):0;q.succeeded=q.value!=0;break;}
    }
}
#endif
// `name` is the executable's file name as the guest sees it (GetModuleFileName,
// argv[0]); `cmdline` is the command line (quoted exe plus the option's
// arguments). `tee` receives guest stdout and stderr as it is written, so the
// launcher log shows it live. `dir` is the guest's working directory: the
// interpreter keeps no host current directory, so it is only reported.
// `on_loaded` runs once the image is mapped and its imports bound, before the
// entry point: the launcher reports progress from there, so a guest that runs
// for a long time is not mistaken for one that never started.
// `instruction_limit` is the interpreter's runaway-loop guard. Its default (the
// Cpu's 500 million) is a few seconds of interpreted work, which is right for a
// fixture and wrong for a game; the launcher passes kGuestRunCap instead.
// The cap stays finite on purpose: a guest that never returns still ends in an
// InstructionLimit fault the launcher can report, rather than spinning on the
// launch thread with no way out. A trillion instructions is hours of
// interpreted work, so no real session reaches it.
inline constexpr uint64_t kGuestRunCap = 1000ull * 1000 * 1000 * 1000;
#if defined(_WIN32)
inline FARPROC nls_kernel_proc(const char* name) {
    static HMODULE base = LoadLibraryExW(L"kernelbase.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    static HMODULE k32 = LoadLibraryExW(L"kernel32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    FARPROC proc = base ? GetProcAddress(base, name) : nullptr;
    if (!proc && k32) proc = GetProcAddress(k32, name);
    return proc;
}
inline void install_nls_host(Host& host) {
    host.nls_call = [](const Host::NlsRequest& request) -> Host::NlsResponse {
        Host::NlsResponse response{};
        if (request.output_capacity > 0x7fffffffu) { response.last_error = ERROR_INVALID_PARAMETER; return response; }
        switch (request.operation) {
        case Host::NlsOperation::IsValidCodePage:
            response.result = ::IsValidCodePage(request.code_page);
            break;
        case Host::NlsOperation::GetCPInfo: {
            CPINFO info{};
            response.result = ::GetCPInfo(request.code_page, &info);
            if (response.result) {
                const auto* bytes = reinterpret_cast<const uint8_t*>(&info);
                response.output.assign(bytes, bytes + sizeof(info));
            }
            break;
        }
        case Host::NlsOperation::MultiByteToWideChar: {
            std::vector<wchar_t> output(request.output_null ? 0 : request.output_capacity);
            const char* input = request.input_null ? nullptr : reinterpret_cast<const char*>(request.input.data());
            response.result = uint32_t(::MultiByteToWideChar(request.code_page, request.flags, input, request.input_length,
                output.empty() ? nullptr : output.data(), int(request.output_capacity)));
            if (response.result && !request.output_null && request.output_capacity) {
                const auto* bytes = reinterpret_cast<const uint8_t*>(output.data());
                response.output.assign(bytes, bytes + size_t(response.result) * sizeof(wchar_t));
            }
            break;
        }
        case Host::NlsOperation::WideCharToMultiByte: {
            static_assert(sizeof(wchar_t) == 2, "Windows wide characters are UTF-16 units");
            std::vector<char> output(request.output_null ? 0 : request.output_capacity);
            std::vector<wchar_t> input_storage(request.input.size() / 2);
            for (size_t i = 0; i < input_storage.size(); ++i)
                input_storage[i] = wchar_t(uint16_t(request.input[i * 2]) | uint16_t(request.input[i * 2 + 1]) << 8);
            const wchar_t* input = request.input_null ? nullptr : input_storage.data();
            const char* default_char = request.default_char.empty() ? nullptr : reinterpret_cast<const char*>(request.default_char.data());
            BOOL used_default = FALSE;
            response.result = uint32_t(::WideCharToMultiByte(request.code_page, request.flags, input, request.input_length,
                output.empty() ? nullptr : output.data(), int(request.output_capacity), default_char,
                request.wants_used_default ? &used_default : nullptr));
            response.used_default = used_default != FALSE;
            if (response.result && !request.output_null && request.output_capacity)
                response.output.assign(output.begin(), output.begin() + response.result);
            break;
        }
        case Host::NlsOperation::GetStringTypeA:
        case Host::NlsOperation::GetStringTypeW:
        case Host::NlsOperation::GetStringTypeExW: {
            static_assert(sizeof(wchar_t) == 2, "Windows wide characters are UTF-16 units");
            const bool ansi = request.operation == Host::NlsOperation::GetStringTypeA;
            std::vector<wchar_t> input(request.input.size() / 2);
            if (!ansi) for (size_t i = 0; i < input.size(); ++i)
                input[i] = wchar_t(uint16_t(request.input[i * 2]) | uint16_t(request.input[i * 2 + 1]) << 8);
            const int count = request.input_length == -1 ? int(ansi ? request.input.size() : input.size()) : request.input_length;
            if (count <= 0) { response.last_error = ERROR_INVALID_PARAMETER; return response; }
            std::vector<WORD> output(static_cast<size_t>(count));
            const char* input_a = request.input_null ? nullptr : reinterpret_cast<const char*>(request.input.data());
            const wchar_t* input_w = request.input_null ? nullptr : input.data();
            if (request.operation == Host::NlsOperation::GetStringTypeA)
                response.result = ::GetStringTypeA(request.locale, request.type, input_a, request.input_length, output.data());
            else if (request.operation == Host::NlsOperation::GetStringTypeW)
                response.result = ::GetStringTypeW(request.type, input_w, request.input_length, output.data());
            else response.result = ::GetStringTypeExW(request.locale, request.type, input_w, request.input_length, output.data());
            if (response.result) {
                const auto* bytes = reinterpret_cast<const uint8_t*>(output.data());
                response.output.assign(bytes, bytes + output.size() * sizeof(WORD));
            }
            break;
        }
        case Host::NlsOperation::GetUserDefaultLocaleName: {
            using LocaleNameFn=int(WINAPI*)(LPWSTR,int);
            static HMODULE base=LoadLibraryExW(L"kernelbase.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
            static HMODULE k32=LoadLibraryExW(L"kernel32.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
            FARPROC proc=base?GetProcAddress(base,"GetUserDefaultLocaleName"):nullptr;
            if(!proc&&k32)proc=GetProcAddress(k32,"GetUserDefaultLocaleName");
            if(!proc){response.last_error=ERROR_CALL_NOT_IMPLEMENTED;return response;}
            const uint32_t capacity=std::min(request.output_capacity,85u);
            std::vector<wchar_t> output(request.output_null?0:capacity);
            SetLastError(ERROR_SUCCESS);
            response.result=reinterpret_cast<LocaleNameFn>(proc)(output.empty()?nullptr:output.data(),int(capacity));
            if(response.result&&!output.empty()) {
                size_t length=0;while(length<output.size()&&output[length])++length;
                if(length<output.size()) {
                    const auto* bytes=reinterpret_cast<const uint8_t*>(output.data());
                    response.output.assign(bytes,bytes+(length+1)*sizeof(wchar_t));
                    response.result=uint32_t(length+1);
                } else response.result=0;
            }
            break;
        }
        case Host::NlsOperation::GetUserGeoID: {
            // GEOCLASS is forwarded in request.type; the host's own answer is returned, so a
            // missing export surfaces as ERROR_CALL_NOT_IMPLEMENTED and the guest gets GEOID_NOT_AVAILABLE.
            using GeoIdFn=int(WINAPI*)(int);
            static HMODULE base=LoadLibraryExW(L"kernelbase.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
            static HMODULE k32=LoadLibraryExW(L"kernel32.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
            FARPROC proc=base?GetProcAddress(base,"GetUserGeoID"):nullptr;
            if(!proc&&k32)proc=GetProcAddress(k32,"GetUserGeoID");
            if(!proc){response.last_error=ERROR_CALL_NOT_IMPLEMENTED;return response;}
            response.result=uint32_t(reinterpret_cast<GeoIdFn>(proc)(int(request.type)));
            break;
        }
        case Host::NlsOperation::LocaleNameToLCID: {
            using LcidFn = uint32_t(WINAPI*)(LPCWSTR, DWORD);
            FARPROC proc = nls_kernel_proc("LocaleNameToLCID");
            if (!proc) { response.last_error = ERROR_CALL_NOT_IMPLEMENTED; return response; }
            std::vector<wchar_t> locale(request.locale_name.begin(), request.locale_name.end()); locale.push_back(0);
            response.result = reinterpret_cast<LcidFn>(proc)(request.locale_name_null ? nullptr : locale.data(), request.flags);
            break;
        }
        case Host::NlsOperation::LCIDToLocaleName: {
            using NameFn = int(WINAPI*)(LCID, LPWSTR, int, DWORD);
            FARPROC proc = nls_kernel_proc("LCIDToLocaleName");
            if (!proc) { response.last_error = ERROR_CALL_NOT_IMPLEMENTED; return response; }
            std::vector<wchar_t> output(request.output_null ? 0 : std::min<uint32_t>(request.output_capacity, 256u));
            const int capacity = int(request.output_null ? request.output_capacity : uint32_t(output.size()));
            response.result = uint32_t(reinterpret_cast<NameFn>(proc)(request.locale,
                output.empty() ? nullptr : output.data(), capacity, request.flags));
            if (response.result && !output.empty()) {
                if (response.result > output.size()) { response.result = 0; response.last_error = ERROR_INSUFFICIENT_BUFFER; return response; }
                const auto* bytes = reinterpret_cast<const uint8_t*>(output.data());
                response.output.assign(bytes, bytes + size_t(response.result) * sizeof(wchar_t));
            }
            break;
        }
        case Host::NlsOperation::IsValidLocaleName: {
            using ValidFn = int(WINAPI*)(LPCWSTR);
            FARPROC proc = nls_kernel_proc("IsValidLocaleName");
            if (!proc) { response.last_error = ERROR_CALL_NOT_IMPLEMENTED; return response; }
            std::vector<wchar_t> locale(request.locale_name.begin(), request.locale_name.end()); locale.push_back(0);
            response.result = uint32_t(reinterpret_cast<ValidFn>(proc)(request.locale_name_null ? nullptr : locale.data()));
            break;
        }
        case Host::NlsOperation::LCMapStringA: {
            using MapA = int(WINAPI*)(LCID, DWORD, LPCSTR, int, LPSTR, int);
            FARPROC proc = nls_kernel_proc("LCMapStringA");
            if (!proc) { response.last_error = ERROR_CALL_NOT_IMPLEMENTED; return response; }
            std::vector<char> output(request.output_null ? 0 : request.output_capacity);
            const char* input = request.input_null ? nullptr : reinterpret_cast<const char*>(request.input.data());
            response.result = uint32_t(reinterpret_cast<MapA>(proc)(request.locale, request.flags, input, request.input_length,
                output.empty() ? nullptr : output.data(), int(request.output_capacity)));
            if (response.result && !request.output_null && response.result <= output.size())
                response.output.assign(output.data(), output.data() + response.result);
            break;
        }
        case Host::NlsOperation::CompareStringA: {
            using CmpA = int(WINAPI*)(LCID, DWORD, LPCSTR, int, LPCSTR, int);
            FARPROC proc = nls_kernel_proc("CompareStringA");
            if (!proc) { response.last_error = ERROR_CALL_NOT_IMPLEMENTED; return response; }
            const char* a = request.input_null ? nullptr : reinterpret_cast<const char*>(request.input.data());
            const char* b = request.input2_null ? nullptr : reinterpret_cast<const char*>(request.input2.data());
            response.result = uint32_t(reinterpret_cast<CmpA>(proc)(request.locale, request.flags, a, request.input_length, b, request.input2_length));
            break;
        }
        case Host::NlsOperation::GetLocaleInfoA:
        case Host::NlsOperation::GetLocaleInfoW:
        case Host::NlsOperation::GetLocaleInfoEx: {
            static_assert(sizeof(wchar_t) == 2, "Windows wide characters are UTF-16 units");
            const bool ansi = request.operation == Host::NlsOperation::GetLocaleInfoA;
            std::vector<char> output_a(request.output_null ? 0 : request.output_capacity);
            std::vector<wchar_t> output_w(request.output_null ? 0 : request.output_capacity);
            std::vector<wchar_t> locale(request.locale_name.begin(), request.locale_name.end()); locale.push_back(0);
            if (request.operation == Host::NlsOperation::GetLocaleInfoEx) {
                using InfoExW=int(WINAPI*)(LPCWSTR,LCTYPE,LPWSTR,int);
                static HMODULE base=LoadLibraryExW(L"kernelbase.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
                static HMODULE k32=LoadLibraryExW(L"kernel32.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
                FARPROC proc=base?GetProcAddress(base,"GetLocaleInfoEx"):nullptr;
                if(!proc&&k32)proc=GetProcAddress(k32,"GetLocaleInfoEx");
                if(!proc){response.last_error=ERROR_CALL_NOT_IMPLEMENTED;return response;}
                response.result=uint32_t(reinterpret_cast<InfoExW>(proc)(request.locale_name_null?nullptr:locale.data(),request.type,
                    output_w.empty()?nullptr:output_w.data(),int(request.output_capacity)));
            } else {
                using InfoA=int(WINAPI*)(LCID,LCTYPE,LPSTR,int);
                using InfoW=int(WINAPI*)(LCID,LCTYPE,LPWSTR,int);
                static HMODULE base=LoadLibraryExW(L"kernelbase.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
                static HMODULE k32=LoadLibraryExW(L"kernel32.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
                FARPROC proc=base?GetProcAddress(base,ansi?"GetLocaleInfoA":"GetLocaleInfoW"):nullptr;
                if(!proc&&k32)proc=GetProcAddress(k32,ansi?"GetLocaleInfoA":"GetLocaleInfoW");
                if(!proc){response.last_error=ERROR_CALL_NOT_IMPLEMENTED;return response;}
                response.result=uint32_t(ansi?reinterpret_cast<InfoA>(proc)(request.locale,request.type,output_a.empty()?nullptr:output_a.data(),int(request.output_capacity)):
                    reinterpret_cast<InfoW>(proc)(request.locale,request.type,output_w.empty()?nullptr:output_w.data(),int(request.output_capacity)));
            }
            if(response.result&&!request.output_null) {
                const size_t unit=ansi?sizeof(char):sizeof(wchar_t);
                const size_t available=ansi?output_a.size():output_w.size()*sizeof(wchar_t);
                const void* output=ansi?static_cast<const void*>(output_a.data()):static_cast<const void*>(output_w.data());
                if(!play_capture_nls_output(response,output,available,size_t(response.result)*unit,false,request.output_capacity)) {
                    response.result=0;response.last_error=ERROR_INSUFFICIENT_BUFFER;
                }
            }
            break;
        }
        case Host::NlsOperation::LCMapStringW:
        case Host::NlsOperation::LCMapStringEx:
        case Host::NlsOperation::FoldStringW: {
            static_assert(sizeof(wchar_t) == 2, "Windows wide characters are UTF-16 units");
            std::vector<wchar_t> input(request.input.size() / 2), output(request.output_null ? 0 : request.output_capacity);
            for (size_t i = 0; i < input.size(); ++i)
                input[i] = wchar_t(uint16_t(request.input[i * 2]) | uint16_t(request.input[i * 2 + 1]) << 8);
            std::vector<wchar_t> locale(request.locale_name.begin(), request.locale_name.end()); locale.push_back(0);
            const wchar_t* input_ptr = request.input_null ? nullptr : input.data();
            const wchar_t* locale_ptr = request.locale_name_null ? nullptr : locale.data();
            if (request.operation == Host::NlsOperation::LCMapStringW) {
                // LCMapStringW sits outside the UWP SDK header partition (the console
                // build fails on ::LCMapStringW); resolve it from the system DLL at run
                // time and report ERROR_CALL_NOT_IMPLEMENTED if the export is absent.
                using MapW=int(WINAPI*)(LCID,DWORD,LPCWSTR,int,LPWSTR,int);
                static HMODULE base = LoadLibraryExW(L"kernelbase.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
                static HMODULE k32 = LoadLibraryExW(L"kernel32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
                FARPROC proc = base ? GetProcAddress(base, "LCMapStringW") : nullptr;
                if (!proc && k32) proc = GetProcAddress(k32, "LCMapStringW");
                if (!proc) { response.last_error = ERROR_CALL_NOT_IMPLEMENTED; return response; }
                response.result = uint32_t(reinterpret_cast<MapW>(proc)(request.locale, request.flags, input_ptr, request.input_length,
                    output.empty() ? nullptr : output.data(), int(request.output_capacity)));
            }
            else if (request.operation == Host::NlsOperation::LCMapStringEx)
                response.result = uint32_t(::LCMapStringEx(locale_ptr, request.flags, input_ptr, request.input_length,
                    output.empty() ? nullptr : output.data(), int(request.output_capacity), nullptr, nullptr, 0));
            else response.result = uint32_t(::FoldStringW(request.flags, input_ptr, request.input_length,
                    output.empty() ? nullptr : output.data(), int(request.output_capacity)));
            if (response.result && !request.output_null && request.output_capacity) {
                const auto* bytes = reinterpret_cast<const uint8_t*>(output.data());
                response.output.assign(bytes, bytes + size_t(response.result) * sizeof(wchar_t));
            }
            break;
        }
        case Host::NlsOperation::CompareStringW:
        case Host::NlsOperation::CompareStringEx: {
            static_assert(sizeof(wchar_t) == 2, "Windows wide characters are UTF-16 units");
            std::vector<wchar_t> input(request.input.size() / 2), input2(request.input2.size() / 2);
            for (size_t i = 0; i < input.size(); ++i) input[i] = wchar_t(uint16_t(request.input[i * 2]) | uint16_t(request.input[i * 2 + 1]) << 8);
            for (size_t i = 0; i < input2.size(); ++i) input2[i] = wchar_t(uint16_t(request.input2[i * 2]) | uint16_t(request.input2[i * 2 + 1]) << 8);
            std::vector<wchar_t> locale(request.locale_name.begin(), request.locale_name.end()); locale.push_back(0);
            const wchar_t* input_ptr = request.input_null ? nullptr : input.data();
            const wchar_t* input2_ptr = request.input2_null ? nullptr : input2.data();
            const wchar_t* locale_ptr = request.locale_name_null ? nullptr : locale.data();
            int result = request.operation == Host::NlsOperation::CompareStringW
                ? ::CompareStringW(request.locale, request.flags, input_ptr, request.input_length, input2_ptr, request.input2_length)
                : ::CompareStringEx(locale_ptr, request.flags, input_ptr, request.input_length, input2_ptr, request.input2_length, nullptr, nullptr, 0);
            response.result = uint32_t(result);
            break;
        }
        }
        response.last_error = ::GetLastError();
        return response;
    };
}
#endif
// GetModuleFileName(NULL) names the full path: a bare file name would leave the guest's application
// directory (Qt's plugin and qt.conf lookups) to resolve against whatever the working directory is.
inline std::string guest_exe_path(const std::string& app_root, const std::string& name) {
    return app_root.empty() || name.find_first_of("\\/") != std::string::npos ? name : app_root + "\\" + name;
}
// PEB.ProcessParameters (+0x10): a minimal, normalized 32-bit RTL_USER_PROCESS_PARAMETERS in the guest heap, so a static
// CRT that reads the standard handles, the image path, the command line or the environment from the PEB while it attaches
// finds them. Offsets follow Wine's winternl.h: AllocationSize 0x00, Size 0x04, Flags 0x08, hStdInput/Output/Error 0x18/0x1C/0x20,
// CurrentDirectory.DosPath 0x24, ImagePathName 0x38, CommandLine 0x40, Environment 0x48. Strings are UNICODE_STRING {Length, MaximumLength, Buffer}.
inline uint32_t init_process_parameters(Guest& guest) {
    constexpr uint32_t kSize = 0x2A4;
    Memory& mem = guest.mem;
    const uint32_t params = guest.heap.alloc(kSize);
    mem.write_bytes(params, std::vector<uint8_t>(kSize, 0).data(), kSize);
    auto widen = [](const std::string& s) { std::u16string w; for (unsigned char ch : s) w.push_back(ch); return w; };
    auto set_string = [&](uint32_t at, const std::u16string& text) {
        mem.w(at, uint32_t(text.size() * 2), 2); mem.w(at + 2, uint32_t(text.size() * 2 + 2), 2);
        mem.w32(at + 4, guest.put_wstr(text));
    };
    const std::string& exe = guest.exe_path;
    const size_t slash = exe.find_last_of("\\/");
    mem.w32(params + 0x00, kSize); mem.w32(params + 0x04, kSize);
    mem.w32(params + 0x08, 1);  // normalized: the string buffers are pointers, not offsets
    mem.w32(params + 0x18, Host::H_STDIN); mem.w32(params + 0x1C, Host::H_STDOUT); mem.w32(params + 0x20, Host::H_STDERR);
    set_string(params + 0x24, widen(slash == std::string::npos ? std::string() : exe.substr(0, slash + 1)));
    set_string(params + 0x38, widen(exe));
    set_string(params + 0x40, widen(guest.cmdline.empty() ? exe : guest.cmdline));
    mem.w32(params + 0x48, guest.env_w_ptr);
    mem.w32(PEB_ADDR + 0x10, params);
    return params;
}
// PE32 watchdog for traced runs: a background thread that reports a host call with no
// heartbeat for `stall` (5 s by default). It reads only the atomic Cpu::WatchSnapshot,
// never the live Cpu. The destructor joins the thread, so run_image joins it on every
// exit path, including exceptions.
class Pe32Watchdog {
public:
    using Sink = std::function<void(const std::string&)>;
    using Cancelled = std::function<bool()>;
    // The worker thread holds its own share of the snapshot and control state, so the caller's frame can go away first.
    Pe32Watchdog(std::shared_ptr<Cpu::WatchSnapshot> snapshot, Sink sink,
                 std::chrono::milliseconds stall = std::chrono::seconds(5),
                 std::chrono::milliseconds poll = std::chrono::milliseconds(250),
                 Cancelled cancelled = {})
        : state_(std::make_shared<State>()),
          thread_([state = state_, snapshot = std::move(snapshot), sink = std::move(sink), stall, poll,
                   cancelled = std::move(cancelled)] { run(*state, *snapshot, sink, stall, poll, cancelled); }) {}
    // A view of a snapshot that outlives the watchdog, such as a local or a Cpu member.
    Pe32Watchdog(Cpu::WatchSnapshot& snapshot, Sink sink,
                 std::chrono::milliseconds stall = std::chrono::seconds(5),
                 std::chrono::milliseconds poll = std::chrono::milliseconds(250),
                 Cancelled cancelled = {})
        : Pe32Watchdog(std::shared_ptr<Cpu::WatchSnapshot>(&snapshot, [](Cpu::WatchSnapshot*) {}),
                       std::move(sink), stall, poll, std::move(cancelled)) {}
    ~Pe32Watchdog() {
        {
            std::lock_guard<std::mutex> lock(state_->mutex);
            state_->done = true;
        }
        state_->cv.notify_all();
        if (thread_.joinable()) thread_.join();
    }
    Pe32Watchdog(const Pe32Watchdog&) = delete;
    Pe32Watchdog& operator=(const Pe32Watchdog&) = delete;

private:
    struct State {
        std::mutex mutex;
        std::condition_variable cv;
        bool done = false;
    };
    static void run(State& state, const Cpu::WatchSnapshot& snapshot, const Sink& sink, std::chrono::milliseconds stall,
                    std::chrono::milliseconds poll, const Cancelled& cancelled) {
        std::unique_lock<std::mutex> lock(state.mutex);
        int64_t last_report = 0;
        while (!state.done) {
            state.cv.wait_for(lock, poll, [&state] { return state.done; });
            if (state.done) break;
            lock.unlock();
            if (cancelled && cancelled()) return;  // the caller is done with this run: no stall report
            check(snapshot, sink, stall, last_report);
            lock.lock();
        }
    }
    static void check(const Cpu::WatchSnapshot& snapshot, const Sink& sink, std::chrono::milliseconds stall, int64_t& last_report) {
        const int64_t call = snapshot.host_call_ns.load();
        if (!call) return;
        const int64_t now = Cpu::steady_ns(std::chrono::steady_clock::now());
        const int64_t quiet_since = std::max(call, snapshot.heartbeat_ns.load());
        const int64_t stall_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(stall).count();
        if (now - quiet_since < stall_ns || now - last_report < stall_ns) return;
        last_report = now;
        const char* phase = snapshot.phase.load();
        char b[320];
        snprintf(b, sizeof b, "PE32 watchdog: no heartbeat for %.1f s inside a host call (phase=%s insns=%llu eip=0x%08x last_import=0x%08x)",
                 double(now - quiet_since) / 1e9, phase ? phase : "?",
                 (unsigned long long)snapshot.executed.load(), snapshot.eip.load(), snapshot.import_eip.load());
        sink(b);
    }
    std::shared_ptr<State> state_;
    std::thread thread_;  // last: starts only after state_ is set
};

inline PlayResult run_image(const std::vector<uint8_t>& file, const std::string& name, const std::string& cmdline,
                            const std::function<void(const std::string&)>& tee = nullptr,
                            const std::function<void(const PlayResult&)>& on_loaded = nullptr,
                            uint64_t instruction_limit = 500ull * 1000 * 1000,
                            const DllSource& dll_source = nullptr,
                            bool trace_fault_context = false,
                            const std::function<void(const PlayResult&)>& on_imports = nullptr,
                            const DllLoadObserver& observe_dll = nullptr,
                            const std::function<void(Host&)>& configure_host = nullptr,
                            const std::function<bool(const char*, const std::u16string&)>& destructive_file_guard = nullptr,
                            bool dbt_requested = false) {
    PlayResult r;
    try {
        Memory mem; ThunkTable table; Host host; Registry reg;
        struct SocketGuard {
            Host& h;
            ~SocketGuard() {
                h.close_open_sockets();
                while (h.wsa_startup_count > 0 && h.socket_call) {
                    Host::SocketCall q{};
                    q.kind = Host::SocketCall::Kind::Cleanup;
                    h.socket_call(q);
                    --h.wsa_startup_count;
                }
            }
        } socket_guard{host};
        host.destructive_file_guard = destructive_file_guard;
#if defined(_WIN32)
        host.file_call = play_file_call;
        host.socket_call = play_socket_call;
        host.tick_count = []() { return uint64_t(::GetTickCount64()); };
        host.locale_call = play_locale_call;
#endif
        host.tee = tee;
        if (configure_host) configure_host(host);
#if defined(_WIN32)
        install_nls_host(host);
#endif
        Guest guest(mem, host, reg);
        guest.exe_path = guest_exe_path(host.app_root, name);
        guest.cmdline = cmdline.empty() ? name : cmdline;
        guest.dll_source = dll_source;
        guest.register_all();
        guest.preseed_os_modules(table);  // ntdll.dll and kernel32.dll hold their bases before any DLL maps
        // The top image loads ONCE, through load_dll: it maps at the preferred
        // ImageBase when free (an exe's normal case) and only relocates when
        // something already holds that range. Loading it here as well would
        // take the preferred base with a throwaway copy and force the real
        // load to relocate — wrong for mingw CRTs that hard-code the preferred
        // base (e.g. __mingw_GetSectionForAddress reads headers at 0x400000).
        // Dependencies the registry cannot serve load as guest DLLs, tracked
        // in the process module table; their DllMain runs after init_process.
        std::map<std::string, Dll> dlls; std::vector<std::string> dll_order;
        Dll top = load_dll(mem, table, reg, file, dll_source, dlls, 0, &dll_order,
                           [&reg, &table](const std::string& dll, const std::string& sym) {
                               // Forwarded exports that name an OS-served module
                               // ("ntdll.memcpy"): the same thunk/data answer
                               // GetProcAddress gives on that pseudo-handle. The
                               // module part has no ".dll" — lowercase and suffix
                               // it for the registry; an ordinal forward ("dll.#n")
                               // answers 0 (no ordinal surface to guess against).
                               std::string l = dll, s = sym;
                               for (auto& ch : l) ch = char(std::tolower((unsigned char)ch));
                               for (auto& ch : s) ch = char(std::tolower((unsigned char)ch));
                               if (l.rfind(".dll") != l.size() - 4) l += ".dll";
                               if (s.rfind("#", 0) == 0) return 0u;
                               auto it = reg.map.find({l, s});
                               if (it != reg.map.end()) return table.add(it->second);
                               auto dt = reg.data.find({l, s});
                               if (dt != reg.data.end()) return dt->second;
                               return 0u;
                           },
                           {}, observe_dll);  // top image: unnamed (never re-entered by a cycle)
        // 32-bit Windows OptIn DEP: the exe's NX_COMPAT bit decides it for the process.
        mem.dep_optin_off = (top.image.dll_characteristics & 0x0100u) == 0;
        dlls.emplace("__top__", std::move(top));  // not a named module; keeps the top image's exports reachable
        Image img = dlls["__top__"].image;
        guest.dlls = std::move(dlls);
        guest.dll_order = std::move(dll_order);
        for (const auto& kv : guest.dlls) {
            // entry_rva == 0 is "no entry point" (Bugbot 4559749424): `entry`
            // is base + RVA and never zero for a mapped image.
            if (kv.second.image.entry_rva && kv.second.image.is_dll) guest.dll_entries[kv.first] = kv.second.image.entry;
            guest.add_module(kv.first, kv.second.image.base);
        }
        r.loaded = true; r.base = img.base; r.entry = img.entry;
        r.imports = img.imports; r.bound = img.bound; r.relocations = img.relocations; r.unresolved = img.unresolved;
        for(const auto& module:guest.dlls) for(const auto& item:module.second.image.gap_imports) r.gap_imports.push_back(item);
        if(on_imports) on_imports(r);
        guest.image_base = img.base; guest.image_size = img.size;
        guest.exe_tls = img.tls;  // each thread's TLS block comes from the exe's directory
        guest.add_module(name, img.base);
        map_thunk_page(mem, table);
        Cpu cpu(mem, table, dbt_requested);
        guest.invalidate_dbt = [&cpu](uint32_t base, uint32_t size) { cpu.invalidate_dbt_range(base, size); };
        const char* dbt_env = std::getenv("X86_DBT");
        const bool dbt_env_requested = dbt_env && dbt_env[0] == '1' && dbt_env[1] == '\0';
        r.dbt_enabled = cpu.dbt_enabled;
        r.dbt_reason = !mem.base() ? "Memory::base()==nullptr" : dbt_requested ? "LocalState\\x86dbt.txt" : dbt_env_requested ? "X86_DBT=1" : "not-requested";
        cpu.limit = instruction_limit;
        cpu.trace_fault_context = trace_fault_context;
        cpu.diag = host.diag;
        // Traced runs with a diag sink get the watchdog. Its sink, the heartbeat and the
        // milestone lines share one lock. Declared after cpu, so it joins before cpu goes.
        std::optional<Pe32Watchdog> watchdog;
        if (trace_fault_context && host.diag) {
            auto lock = std::make_shared<std::mutex>();
            auto sink = host.diag;
            cpu.diag = [lock, sink](const std::string& s) { std::lock_guard<std::mutex> g(*lock); sink(s); };
            watchdog.emplace(cpu.watch_box, cpu.diag, std::chrono::seconds(5), std::chrono::milliseconds(250), host.host_exiting);
        }
        cpu.on_df_at_host_call = [&cpu](uint32_t stub_eip, uint32_t ret_eip, const std::string& label) {
            if (!cpu.diag) return;
            char hex[40]; std::snprintf(hex, sizeof hex, "stub=0x%08x ret=0x%08x", stub_eip, ret_eip);
            cpu.diag("PE32 warning: direction flag set at host call " + label + " (" + hex + "); cleared per the x86 ABI");
        };
        if (img.zero_exec_pages > 0 && cpu.diag) cpu.diag("PE32 warning: " + std::to_string(img.zero_exec_pages) + " all-zero 4 KiB pages in executable sections");
        cpu.format_eip = [&guest, &img](uint32_t eip) {
            for (const auto& module : guest.modules) {
                if (module.first == "__top__") continue;  // loader sentinel; the exe is also registered under its own name
                uint32_t size = module.second == img.base ? img.size : 0;
                auto dll = guest.dlls.find(module.first);
                if (dll != guest.dlls.end()) size = dll->second.image.size;
                if (size && eip >= module.second && eip - module.second < size) {
                    char label[128];
                    snprintf(label, sizeof label, "%s+0x%08x", module.first.c_str(), eip - module.second);
                    return std::string(label);
                }
            }
            return std::string();
        };
        auto record_fault = [&](const Fault& fault) {
            r.fault = cpu.fault_text(fault); r.fault_eip = fault.eip;
            if (trace_fault_context && (fault.kind == FaultKind::AccessViolation || fault.kind == FaultKind::ExecuteViolation)) {
                std::string stack = cpu.stack_context();
                if (!stack.empty() && r.fault.find("; stack: ") == std::string::npos) r.fault += "; stack: " + stack;
            }
            switch (fault.kind) {
            case FaultKind::AccessViolation: r.fault_kind = "AccessViolation"; break;
            case FaultKind::ExecuteViolation: r.fault_kind = "ExecuteViolation"; break;
            case FaultKind::DivideError: r.fault_kind = "DivideError"; break;
            case FaultKind::InvalidOpcode: r.fault_kind = "InvalidOpcode"; break;
            case FaultKind::Unsupported: r.fault_kind = "Unsupported"; break;
            case FaultKind::Breakpoint: r.fault_kind = "Breakpoint"; break;
            case FaultKind::InstructionLimit: r.fault_kind = "InstructionLimit"; break;
            case FaultKind::BadThunk: r.fault_kind = "BadThunk"; break;
            case FaultKind::UnresolvedImport: r.fault_kind = "UnresolvedImport"; break;
            }
        };
        init_process(mem, cpu, img);
        guest.image_entry = img.entry;
        guest.sync_ldr();  // PEB.Ldr lists the executable and the preloaded DLLs before any DllMain runs
        init_process_parameters(guest);  // PEB.ProcessParameters is set before any DllMain runs
        guest.tls_images.clear();
        // Slot 0 is the executable's, as on Windows (MSVC thread-safe statics read slot 0); DLLs follow in load order.
        if (img.tls.present) guest.tls_images.push_back(&img);
        for (const auto& module : guest.dll_order) {
            auto it = guest.dlls.find(module);
            if (it != guest.dlls.end() && it->second.image.tls.present)
                guest.tls_images.push_back(&it->second.image);
        }
        if (!guest.tls_images.empty()) {
            uint32_t slots = guest.heap.alloc(uint32_t(guest.tls_images.size() * sizeof(uint32_t)));
            for (size_t i = 0; i < guest.tls_images.size(); ++i) {
                Image& tls_image = *guest.tls_images[i];
                uint32_t raw = tls_image.tls.end - tls_image.tls.start;
                uint64_t total = uint64_t(raw) + tls_image.tls.zero_fill;
                if (total > 16u * 1024u * 1024u) throw std::runtime_error("PE32 TLS template exceeds 16 MiB");
                uint32_t block = guest.heap.alloc(uint32_t(total ? total : 1));
                for (uint32_t n = 0; n < raw; ++n) mem.w8(block + n, mem.r8(tls_image.tls.start + n));
                for (uint32_t n = raw; n < total; ++n) mem.w8(block + n, 0);
                mem.w32(slots + uint32_t(i * sizeof(uint32_t)), block);
                mem.w32(tls_image.tls.index_ptr, uint32_t(i));
            }
            mem.w32(TEB_ADDR + 0x2C, slots);
        }
        // DllMain(DLL_PROCESS_ATTACH) for every loaded guest DLL, in load
        // order — after the thunk page and TEB/PEB exist, before the entry.
        cpu.phase = "dllmains";
        if (cpu.diag) {
            char m[96];
            snprintf(m, sizeof m, "PE32 phase=dllmains count=%zu", guest.dll_order.size());
            cpu.diag(m);
        }
        try { guest.run_dll_mains(cpu, 1); } catch (const Fault& f) {
            if (!cpu.exited) { record_fault(f); r.instructions = cpu.executed;
                r.translated_blocks = cpu.translated_blocks; r.interpreted_blocks = cpu.interpreted_blocks;
                r.peb_being_debugged=mem.r8(PEB_ADDR+2);r.peb_nt_global_flag=mem.r32(PEB_ADDR+0x68);return r; }
        }
        // DLL TLS callbacks and DllMain have run above; run the executable's
        // process-attach callback, then its entry point.
        guest.sync_ldr();  // the attached DLLs now carry LDRP_PROCESS_ATTACH_CALLED
        if (on_loaded) on_loaded(r);
        cpu.phase = "entry";
        if (cpu.diag) {
            char m[160];
            snprintf(m, sizeof m, "PE32 phase=entry base=0x%08x entry=0x%08x imports=%u bound=%u relocs=%u",
                     r.base, r.entry, r.imports, r.bound, r.relocations);
            cpu.diag(m);
        }
        try {
            if (guest.tls_images.empty()) run_entry(cpu, img);
            else {
                if (img.tls.present) guest.tls_callbacks_call_image(cpu, img, 1 /*DLL_PROCESS_ATTACH*/);
                uint32_t result = call_entry_point(cpu, img);
                if (!cpu.exited) { cpu.exited = true; cpu.exit_code = result; }
            }
            r.finished = cpu.exited;
            r.exit_code = cpu.exit_code;
        } catch (const Fault& fault) {
            record_fault(fault);
        }
        r.instructions = cpu.executed;
        r.translated_blocks = cpu.translated_blocks; r.interpreted_blocks = cpu.interpreted_blocks;
        if (trace_fault_context && !cpu.dbt_fallbacks.empty() && host.tee) {
            std::vector<std::pair<uint64_t, std::string>> ranked;
            ranked.reserve(cpu.dbt_fallbacks.size());
            for (const auto& entry : cpu.dbt_fallbacks) ranked.emplace_back(entry.second, entry.first);
            std::sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
            const size_t limit = std::min<size_t>(8, ranked.size());
            for (size_t i = 0; i < limit; ++i) {
                char fb[256];
                snprintf(fb, sizeof fb, "x86 dbt fallback: %llux %s\n",
                         (unsigned long long)ranked[i].first, ranked[i].second.c_str());
                host.tee(fb);
            }
        }
        r.peb_being_debugged=mem.r8(PEB_ADDR+2);r.peb_nt_global_flag=mem.r32(PEB_ADDR+0x68);
    } catch (const std::exception& e) {
        r.fault = std::string("loader: ") + e.what();
        r.fault_kind = "Loader";
    }
    return r;
}
#if defined(_WIN32)
// Reads the executable and runs it. `exe` is the full path, `dir` the guest's
// working directory (the launch option's, else the executable's own).
// `instruction_limit` is forwarded to run_image: a game run passes
// kGuestRunCap, a bounded one keeps the interpreter's default.
inline PlayResult run(const std::wstring& exe, const std::wstring& dir, const std::string& cmdline,
                      const std::function<void(const std::string&)>& tee = nullptr,
                      const std::function<void(const PlayResult&)>& on_loaded = nullptr,
                      uint64_t instruction_limit = 500ull * 1000 * 1000,
                      const DllSource& dll_source = nullptr,
                      bool trace_fault_context = false,
                      const std::function<void(const PlayResult&)>& on_imports = nullptr,
                      const DllLoadObserver& observe_dll = nullptr,
                      const std::function<void(Host&)>& configure_host = nullptr,
                      const std::function<bool(const char*, const std::u16string&)>& destructive_file_guard = nullptr,
                      bool dbt_requested = false) {
    PlayResult r;
    FILE* f = _wfopen(exe.c_str(), L"rb");
    if (!f) { r.fault = "cannot open the executable"; r.fault_kind = "Loader"; return r; }
    _fseeki64(f, 0, SEEK_END);
    long long length = _ftelli64(f);
    rewind(f);
    if (length < 0 || length > 256ll * 1024 * 1024) { fclose(f); r.fault = "executable size"; r.fault_kind = "Loader"; return r; }
    std::vector<uint8_t> file(static_cast<size_t>(length));
    size_t got = fread(file.data(), 1, file.size(), f);
    fclose(f);
    if (got != file.size()) { r.fault = "short read of the executable"; r.fault_kind = "Loader"; return r; }
    std::string name;
    for (size_t i = exe.find_last_of(L"\\/") + 1; i < exe.size(); ++i) name += char(exe[i]);
    std::wstring workingDirectory=dir;
    if(workingDirectory.empty()) { const auto slash=exe.find_last_of(L"\\/"); if(slash!=std::wstring::npos)workingDirectory=exe.substr(0,slash); }
    std::wstring previousDirectory;
    bool restoreDirectory = false;
    if (!workingDirectory.empty()) {
        DWORD needed = GetCurrentDirectoryW(0, nullptr);
        if (needed) { std::vector<wchar_t> previous(needed); DWORD n = GetCurrentDirectoryW(needed, previous.data());
            if (n && n < needed) { previousDirectory.assign(previous.data(), n); restoreDirectory = SetCurrentDirectoryW(workingDirectory.c_str()) != FALSE; } }
    }
    auto result = run_image(file, name, cmdline, tee, on_loaded, instruction_limit, dll_source, trace_fault_context, on_imports, observe_dll, configure_host, destructive_file_guard, dbt_requested);
    if (restoreDirectory) SetCurrentDirectoryW(previousDirectory.c_str());
    return result;
}
#endif
}
