// SPDX-License-Identifier: GPL-3.0-or-later
// Guest IPC gate (issue #178, Xbox compatibility gate 2), off-device. A parent
// and real child processes share one namespace and talk over the routed kernel32
// surface: a named pipe (bare \\.\pipe\<name>, mapped to LOCAL\), a named file
// mapping used as a ring, and named events. It covers discovery, request/reply,
// overlapped completion, cancellation, reconnect on a reused and on a fresh pipe
// instance, abrupt peer death and full teardown without leaked handles.
//
// Honest scope: this is Wine, not the console. The children are started with the
// host's CreateProcessW, not the guest process route (that route is still the
// separate guest-process gate). ConnectNamedPipe, DisconnectNamedPipe and
// GetProcessHandleCount are called natively because route.h does not bind them.
// A pass here does not close the console gate.
#include "route.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

static unsigned checks;
#define CHECK(x) do { ++checks; if (!(x)) { std::fprintf(stderr,"FAIL line %d: %s error=%lu\n",__LINE__,#x,GetLastError()); std::exit(1); } } while(0)
template<class F> F api(const char* name,F) {
    auto p=kernel32_core::resolve("kernel32.dll",name); CHECK(p);
    return reinterpret_cast<F>(p);
}
#define API(n) api(#n,&::n)

static const LONG kMagic=0x58424e49;
static const int kSlots=16;
struct Shared { volatile LONG magic; volatile LONG count; volatile LONG slots[kSlots]; volatile LONG sum; volatile LONG child_pid; };
struct Message { LONG seq, value; };

static std::wstring named(const wchar_t* format,DWORD pid) {
    wchar_t text[128]; std::swprintf(text,128,format,pid); return text;
}
static std::wstring pipe_name(DWORD pid) { return named(L"\\\\.\\pipe\\xbn-ipc-%lu",pid); }
static std::wstring map_name(DWORD pid) { return named(L"Local\\xbn-ipc-map-%lu",pid); }
static std::wstring data_name(DWORD pid) { return named(L"Local\\xbn-ipc-data-%lu",pid); }
static std::wstring done_name(DWORD pid) { return named(L"Local\\xbn-ipc-done-%lu",pid); }

// ---- child: the other side of the channel, in its own process --------------
static int child(const std::string& mode,DWORD parent,LONG seq) {
    if (mode=="exit") return 0;
    HANDLE pipe=INVALID_HANDLE_VALUE;
    for (int i=0;i<200&&pipe==INVALID_HANDLE_VALUE;++i) {
        pipe=API(CreateFileW)(pipe_name(parent).c_str(),GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_EXISTING,0,nullptr);
        if (pipe!=INVALID_HANDLE_VALUE) break;
        DWORD error=GetLastError(); CHECK(error==ERROR_PIPE_BUSY||error==ERROR_FILE_NOT_FOUND);
        API(WaitNamedPipeW)(pipe_name(parent).c_str(),100); Sleep(20);
    }
    CHECK(pipe!=INVALID_HANDLE_VALUE);
    HANDLE data=API(CreateEventW)(nullptr,FALSE,FALSE,data_name(parent).c_str());
    CHECK(data&&GetLastError()==ERROR_ALREADY_EXISTS);   // the creator's event, found by name
    HANDLE done=API(CreateEventW)(nullptr,FALSE,FALSE,done_name(parent).c_str());
    CHECK(done&&GetLastError()==ERROR_ALREADY_EXISTS);
    HANDLE map=API(OpenFileMappingW)(FILE_MAP_READ|FILE_MAP_WRITE,FALSE,map_name(parent).c_str());
    CHECK(map);
    auto shared=static_cast<Shared*>(API(MapViewOfFile)(map,FILE_MAP_WRITE,0,0,sizeof(Shared)));
    CHECK(shared&&shared->magic==kMagic);
    DWORD count=0;
    if (mode=="serve") {
        Message request{seq,100+seq},reply{};
        CHECK(API(WriteFile)(pipe,&request,sizeof request,&count,nullptr)&&count==sizeof request);
        CHECK(API(ReadFile)(pipe,&reply,sizeof reply,&count,nullptr)&&count==sizeof reply);
        CHECK(reply.seq==seq&&reply.value==request.value*2+1);
        CHECK(API(WaitForSingleObject)(data,10000)==WAIT_OBJECT_0);
        LONG sum=0; for (LONG i=0;i<shared->count;++i) sum+=shared->slots[i];
        shared->sum=sum; shared->child_pid=static_cast<LONG>(GetCurrentProcessId());
        CHECK(API(WaitForSingleObject)(data,0)==WAIT_TIMEOUT);   // auto-reset: one signal, one wake
        CHECK(API(SetEvent)(done));
    } else if (mode=="idle") {
        CHECK(API(WaitForSingleObject)(data,10000)==WAIT_OBJECT_0);
        Message late{seq,7};
        CHECK(API(WriteFile)(pipe,&late,sizeof late,&count,nullptr)&&count==sizeof late);
    } else if (mode=="hang") {
        shared->child_pid=static_cast<LONG>(GetCurrentProcessId());
        CHECK(API(SetEvent)(done));
        // Wait bounded so a failed check in the parent cannot leave an orphan child.
        API(WaitForSingleObject)(data, 30000);
    } else CHECK(false);
    CHECK(API(UnmapViewOfFile)(const_cast<Shared*>(shared)));
    CHECK(CloseHandle(map)&&CloseHandle(done)&&CloseHandle(data)&&CloseHandle(pipe));
    return 0;
}

// ---- parent -----------------------------------------------------------------
struct Overlapped {
    OVERLAPPED o{};
    Overlapped() { o.hEvent=API(CreateEventW)(nullptr,TRUE,FALSE,nullptr); CHECK(o.hEvent); }
    ~Overlapped() { CloseHandle(o.hEvent); }
};
// One overlapped transfer to completion; returns 0 or the error that ended it.
static DWORD transfer(HANDLE pipe,bool write,void* buffer,DWORD size,DWORD& bytes) {
    Overlapped ov; bytes=0;
    BOOL ok=write?API(WriteFile)(pipe,buffer,size,nullptr,&ov.o):API(ReadFile)(pipe,buffer,size,nullptr,&ov.o);
    if (!ok) {
        DWORD error=GetLastError();
        if (error!=ERROR_IO_PENDING) return error;
        CHECK(API(WaitForSingleObject)(ov.o.hEvent,10000)==WAIT_OBJECT_0);
    }
    return API(GetOverlappedResult)(pipe,&ov.o,&bytes,FALSE)?0:GetLastError();
}
static HANDLE spawn(const char* mode,LONG seq) {
    wchar_t exe[MAX_PATH]; CHECK(GetModuleFileNameW(nullptr,exe,MAX_PATH));
    wchar_t line[MAX_PATH+96];
    std::swprintf(line,sizeof line/sizeof line[0],L"\"%ls\" child %hs %lu %ld",exe,mode,GetCurrentProcessId(),seq);
    STARTUPINFOW si{}; si.cb=sizeof si; PROCESS_INFORMATION pi{};
    CHECK(CreateProcessW(nullptr,line,nullptr,nullptr,FALSE,0,nullptr,nullptr,&si,&pi));
    CloseHandle(pi.hThread);
    return pi.hProcess;
}
static HANDLE new_instance(const std::wstring& name) {
    HANDLE pipe=API(CreateNamedPipeW)(name.c_str(),PIPE_ACCESS_DUPLEX|FILE_FLAG_OVERLAPPED,
        PIPE_TYPE_BYTE|PIPE_READMODE_BYTE|PIPE_WAIT,PIPE_UNLIMITED_INSTANCES,512,512,0,nullptr);
    CHECK(pipe!=INVALID_HANDLE_VALUE);
    return pipe;
}
static void accept_peer(HANDLE pipe) {
    Overlapped ov;
    if (ConnectNamedPipe(pipe,&ov.o)) return;
    DWORD error=GetLastError();
    if (error==ERROR_PIPE_CONNECTED) return;   // the child connected before the call
    CHECK(error==ERROR_IO_PENDING);
    DWORD ignored=0;
    CHECK(API(WaitForSingleObject)(ov.o.hEvent,10000)==WAIT_OBJECT_0);
    CHECK(API(GetOverlappedResult)(pipe,&ov.o,&ignored,FALSE));
}
static void finish(HANDLE process,DWORD want) {
    CHECK(API(WaitForSingleObject)(process,10000)==WAIT_OBJECT_0);
    DWORD code=99; CHECK(GetExitCodeProcess(process,&code)&&code==want);
    CHECK(CloseHandle(process));
}
static void peer_is_gone(HANDLE pipe) {
    Message ignored{}; DWORD bytes=0;
    CHECK(transfer(pipe,false,&ignored,sizeof ignored,bytes)==ERROR_BROKEN_PIPE);
}
static DWORD handles() { DWORD n=0; CHECK(GetProcessHandleCount(GetCurrentProcess(),&n)); return n; }
// Wine's GetProcessHandleCount is a stub that always answers 0, so the numeric
// leak checks only run where the counter really counts (Windows, the console).
// Everywhere else the name checks below carry the leak evidence, and the PASS
// line says which one ran.
static bool counting() {
    DWORD base=handles(); HANDLE probe[3];
    for (HANDLE& h:probe) { h=API(CreateEventW)(nullptr,FALSE,FALSE,nullptr); CHECK(h); }
    bool grew=handles()>=base+3;
    for (HANDLE h:probe) CHECK(CloseHandle(h));
    return grew;
}
static void expect_handles(bool counted,DWORD want) { if (counted) CHECK(handles()==want); }
// No instance of the pipe name is left: a leaked server handle would keep one.
static void pipe_name_free(const std::wstring& name) {
    SetLastError(0);
    CHECK(!API(WaitNamedPipeW)(name.c_str(),0)&&GetLastError()==ERROR_FILE_NOT_FOUND);
}

struct Channel { HANDLE data, done; Shared* shared; };

// Discovery, request/reply, ring exchange and a clean peer exit on `pipe`.
static void exchange(HANDLE pipe,LONG seq,Channel& c) {
    c.shared->child_pid=0;
    HANDLE peer=spawn("serve",seq);
    accept_peer(pipe);
    Message request{},reply{}; DWORD bytes=0;
    CHECK(transfer(pipe,false,&request,sizeof request,bytes)==0&&bytes==sizeof request);
    CHECK(request.seq==seq&&request.value==100+seq);
    reply.seq=request.seq; reply.value=request.value*2+1;
    CHECK(transfer(pipe,true,&reply,sizeof reply,bytes)==0&&bytes==sizeof reply);
    LONG expect=0; c.shared->count=kSlots; c.shared->sum=-1;
    for (LONG i=0;i<kSlots;++i) { c.shared->slots[i]=seq*1000+i; expect+=seq*1000+i; }
    CHECK(API(SetEvent)(c.data));
    CHECK(API(WaitForSingleObject)(c.done,10000)==WAIT_OBJECT_0);
    CHECK(c.shared->sum==expect);
    CHECK(static_cast<DWORD>(c.shared->child_pid)==GetProcessId(peer)&&GetProcessId(peer)!=GetCurrentProcessId());
    finish(peer,0);
    peer_is_gone(pipe);
}

int main(int argc,char** argv) {
    if (argc==5&&!std::strcmp(argv[1],"child")) return child(argv[2],std::strtoul(argv[3],nullptr,10),std::atol(argv[4]));
    const DWORD pid=GetCurrentProcessId();
    const std::wstring pn=pipe_name(pid),mn=map_name(pid),dn=data_name(pid),on=done_name(pid);
    CHECK(kernel32_core::resolve("kernel32.dll","CreateNamedPipeW")&&kernel32_core::resolve("kernel32.dll","OpenFileMappingW"));

    finish(spawn("exit",0),0);   // warm the process machinery so the handle baseline is stable
    const bool counted=counting();
    const DWORD before=counted?handles():0;

    Channel c{};
    c.data=API(CreateEventW)(nullptr,FALSE,FALSE,dn.c_str()); CHECK(c.data&&GetLastError()!=ERROR_ALREADY_EXISTS);
    c.done=API(CreateEventW)(nullptr,FALSE,FALSE,on.c_str()); CHECK(c.done&&GetLastError()!=ERROR_ALREADY_EXISTS);
    HANDLE map=API(CreateFileMappingW)(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,sizeof(Shared),mn.c_str()); CHECK(map);
    c.shared=static_cast<Shared*>(API(MapViewOfFile)(map,FILE_MAP_WRITE,0,0,sizeof(Shared))); CHECK(c.shared);
    c.shared->magic=kMagic;
    const DWORD steady=counted?handles():0;

    // Reconnect on one pipe instance: each session disconnects the previous peer.
    HANDLE pipe=new_instance(pn);
    for (LONG seq=1;seq<=3;++seq) {
        exchange(pipe,seq,c);
        CHECK(DisconnectNamedPipe(pipe));
    }
    CHECK(CloseHandle(pipe));
    pipe_name_free(pn); expect_handles(counted,steady);

    // Reconnect on a fresh instance of the same name.
    pipe=new_instance(pn); exchange(pipe,4,c); CHECK(CloseHandle(pipe));
    pipe_name_free(pn); expect_handles(counted,steady);

    // Cancellation: a pending read is aborted without poisoning the channel.
    {
        pipe=new_instance(pn);
        HANDLE peer=spawn("idle",5);
        accept_peer(pipe);
        Message late{}; DWORD bytes=0;
        {
            Overlapped ov;
            CHECK(!API(ReadFile)(pipe,&late,sizeof late,nullptr,&ov.o)&&GetLastError()==ERROR_IO_PENDING);
            CHECK(API(WaitForSingleObject)(ov.o.hEvent,150)==WAIT_TIMEOUT);   // idle peer: nothing completes it
            CHECK(API(CancelIoEx)(pipe,&ov.o));
            CHECK(!API(GetOverlappedResult)(pipe,&ov.o,&bytes,TRUE)&&GetLastError()==ERROR_OPERATION_ABORTED);
            SetLastError(0);
            CHECK(!API(CancelIoEx)(pipe,nullptr)&&GetLastError()==ERROR_NOT_FOUND);   // nothing left to cancel
        }
        CHECK(API(SetEvent)(c.data));
        CHECK(transfer(pipe,false,&late,sizeof late,bytes)==0&&bytes==sizeof late&&late.seq==5&&late.value==7);
        finish(peer,0);
        peer_is_gone(pipe);
        CHECK(CloseHandle(pipe));
        pipe_name_free(pn); expect_handles(counted,steady);
    }

    // Peer teardown: the child dies holding the pipe, mapping and both events.
    {
        c.shared->child_pid=0;
        pipe=new_instance(pn);
        HANDLE peer=spawn("hang",6);
        accept_peer(pipe);
        CHECK(API(WaitForSingleObject)(c.done,10000)==WAIT_OBJECT_0);
        CHECK(static_cast<DWORD>(c.shared->child_pid)==GetProcessId(peer));
        CHECK(API(WaitForSingleObject)(peer,200)==WAIT_TIMEOUT);
        CHECK(TerminateProcess(peer,77));
        finish(peer,77);
        peer_is_gone(pipe);
        CHECK(c.shared->magic==kMagic);   // the mapping outlives the dead peer
        CHECK(API(SetEvent)(c.data)&&API(WaitForSingleObject)(c.data,0)==WAIT_OBJECT_0&&API(WaitForSingleObject)(c.data,0)==WAIT_TIMEOUT);
        CHECK(CloseHandle(pipe));
        pipe_name_free(pn); expect_handles(counted,steady);
    }

    // Full teardown: with every owner closed, no name resolves any more. A name
    // that outlived the dead child's handles would still be found here.
    CHECK(API(UnmapViewOfFile)(const_cast<Shared*>(c.shared)));
    CHECK(CloseHandle(map)&&CloseHandle(c.data)&&CloseHandle(c.done));
    SetLastError(0);
    CHECK(!API(OpenFileMappingW)(FILE_MAP_READ,FALSE,mn.c_str())&&GetLastError()==ERROR_FILE_NOT_FOUND);
    pipe_name_free(pn);
    SetLastError(0);
    CHECK(API(CreateFileW)(pn.c_str(),GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_EXISTING,0,nullptr)==INVALID_HANDLE_VALUE&&GetLastError()==ERROR_FILE_NOT_FOUND);
    for (const std::wstring* event:{&dn,&on}) {
        HANDLE fresh=API(CreateEventW)(nullptr,FALSE,FALSE,event->c_str());
        CHECK(fresh&&GetLastError()!=ERROR_ALREADY_EXISTS);   // a brand new object, not the old one
        CHECK(CloseHandle(fresh));
    }
    expect_handles(counted,before);
    std::printf("kernel32 ipc gate: PASS (%u checks; off-device, pipe+mapping+events across processes, handle-count %s, console gate still open)\n",
                checks,counted?"checked":"unavailable here (Wine stub), name teardown checked instead");
}
