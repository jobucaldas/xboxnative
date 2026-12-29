#pragma once
// uwph registry builtin: the nine advapi32 Reg* imports of UnityPlayer.dll, backed by a SQLite
// database (LocalState\registry.sqlite, WAL, one table keyed by (key path, value name)). The old
// LocalState\registry.json (format uwph-registry/1) is imported once, then renamed *.imported. The console refuses RegCreateKey*/Set* under HKCU
// (ERROR_ACCESS_DENIED, observed on the console), so guests get this instead of the real advapi32.
// Same signatures and Win32 error codes as advapi32 for the paths Unity PlayerPrefs uses.
#include <windows.h>
#include <algorithm>
#include <map>
#include <mutex>
#include <string>
#include <vector>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <cstdarg>
#include <iterator>
#include "sqlite3.h"
namespace regb {
struct Value { std::wstring name; DWORD type=REG_NONE; std::vector<BYTE> data; };
struct Key { std::wstring path; std::map<std::wstring,Value> values; };  // values keyed by lowercase name
// inline (C++17): every translation unit that includes this header shares one state, one SQLite connection and one cache.
inline std::mutex lock;
inline std::wstring file;     // legacy registry.json (one-time import source)
inline std::wstring dbfile;   // registry.sqlite
inline sqlite3* db=nullptr;
inline bool db_ok=false;      // false: persistent mutations fail with ERROR_WRITE_FAULT
inline std::map<std::wstring,Key> keys;          // lowercase full path "hkcu\software\..." -> key
inline std::map<uintptr_t,std::wstring> handles;  // fake handle -> lowercase full path
inline uintptr_t next_handle=0x5ED00004;
inline bool loaded=false;
inline int batch_depth=0;                      // begin_batch nesting; while > 0 every mutation joins one outer transaction
inline bool batch_open=false;                  // the outermost BEGIN IMMEDIATE succeeded
inline bool batch_failed=false;                // a write failed, a nested batch rolled back, or BEGIN failed: the batch cannot commit
inline std::map<std::wstring,Key> batch_keys;  // `keys` as the outermost begin_batch saw it, restored when the batch rolls back
inline void (*logger)(const char*)=nullptr;
static void note(const char* m) { if(logger) logger(m); }

static std::wstring lower(std::wstring s) { for(auto& c:s) c=(wchar_t)towlower(c); return s; }
static std::string utf8(const std::wstring& w) {
    if(w.empty()) return {};
    int n=WideCharToMultiByte(CP_UTF8,0,w.data(),(int)w.size(),nullptr,0,nullptr,nullptr);
    std::string s(n,'\0'); WideCharToMultiByte(CP_UTF8,0,w.data(),(int)w.size(),&s[0],n,nullptr,nullptr); return s;
}
static std::wstring wide(const std::string& s) {
    if(s.empty()) return {};
    int n=MultiByteToWideChar(CP_UTF8,0,s.data(),(int)s.size(),nullptr,0);
    std::wstring w(n,L'\0'); MultiByteToWideChar(CP_UTF8,0,s.data(),(int)s.size(),&w[0],n); return w;
}
static const char* root_name(uintptr_t h) {
    switch(h) { case 0x80000000u: return "HKCR"; case 0x80000001u: return "HKCU"; case 0x80000002u: return "HKLM"; case 0x80000003u: return "HKU"; }
    return nullptr;
}
// ---- persistence: {"format":"uwph-registry/1","keys":[{"path":..,"values":[{"name":..,"type":N,"hex":".."}]}]}
static void esc(std::string& o,const std::string& s) {
    o+='"';
    for(unsigned char c:s) {
        if(c=='"'||c=='\\') { o+='\\'; o+=(char)c; }
        else if(c<0x20) { char b[8]; snprintf(b,sizeof b,"\\u%04x",c); o+=b; }
        else o+=(char)c;
    }
    o+='"';
}
// ---- SQLite storage. One table, one row per key marker (is_val=0) or per value (is_val=1).
// Every public mutation is ONE transaction (WAL, synchronous=FULL), so a kill mid-write leaves
// either the whole change or none of it. Memory (`keys`) is a write-through cache of the table.
static bool sql(const char* q) {
    char* e=nullptr; int rc=sqlite3_exec(db,q,nullptr,nullptr,&e);
    if(rc!=SQLITE_OK) { char m[320]; snprintf(m,sizeof m,"REGB sql error %d: %s | %.60s",rc,e?e:"?",q); note(m); }
    sqlite3_free(e); return rc==SQLITE_OK;
}
static std::string pragma_text(const char* q) {
    std::string r; sqlite3_stmt* st=nullptr;
    if(sqlite3_prepare_v2(db,q,-1,&st,nullptr)==SQLITE_OK) { if(sqlite3_step(st)==SQLITE_ROW && sqlite3_column_text(st,0)) r=(const char*)sqlite3_column_text(st,0); }
    sqlite3_finalize(st); return r;
}
static const char* SCHEMA=
    "CREATE TABLE IF NOT EXISTS reg("
    "key_lc TEXT NOT NULL,"       // lowercase full key path, e.g. hkcu\\software\\ved\\megabonk
    "val_lc TEXT NOT NULL,"       // lowercase value name ('' = default value); '' for key marker rows
    "is_val INTEGER NOT NULL,"    // 0 = key marker row, 1 = value row
    "key_path TEXT NOT NULL,"     // original-case key path
    "val_name TEXT,"              // original-case value name
    "type INTEGER,"               // REG_* type
    "data BLOB,"                  // raw value bytes exactly as stored by the guest
    "PRIMARY KEY(key_lc,val_lc,is_val)) WITHOUT ROWID;";
// Inside begin_batch/end_batch a Txn joins the batch transaction instead of opening its own: commit() leaves the
// COMMIT to end_batch, and a Txn that goes out of scope uncommitted (a failed write) poisons the batch.
struct Txn {
    bool open=false, joined=false, done=false;
    Txn() { if(batch_depth>0) { joined=true; open=batch_open; } else if(db_ok) open=sql("BEGIN IMMEDIATE"); }
    bool commit() { if(!open) return false; if(joined) { done=true; return true; } open=false; if(sql("COMMIT")) return true; sql("ROLLBACK"); return false; }
    ~Txn() { if(joined) { if(!done) batch_failed=true; } else if(open) sql("ROLLBACK"); }
};
static bool put_key_row(const std::wstring& lk,const std::wstring& path) {
    sqlite3_stmt* st=nullptr;
    if(sqlite3_prepare_v2(db,"INSERT OR IGNORE INTO reg(key_lc,val_lc,is_val,key_path) VALUES(?1,'',0,?2)",-1,&st,nullptr)!=SQLITE_OK) return false;
    std::string a=utf8(lk), b=utf8(path);
    sqlite3_bind_text(st,1,a.data(),(int)a.size(),SQLITE_TRANSIENT); sqlite3_bind_text(st,2,b.data(),(int)b.size(),SQLITE_TRANSIENT);
    bool ok=sqlite3_step(st)==SQLITE_DONE; sqlite3_finalize(st); return ok;
}
static bool put_value_row(const std::wstring& lk,const std::wstring& path,const Value& v) {
    sqlite3_stmt* st=nullptr;
    if(sqlite3_prepare_v2(db,"INSERT OR REPLACE INTO reg(key_lc,val_lc,is_val,key_path,val_name,type,data) VALUES(?1,?2,1,?3,?4,?5,?6)",-1,&st,nullptr)!=SQLITE_OK) return false;
    std::string a=utf8(lk), b=utf8(lower(v.name)), c=utf8(path), d=utf8(v.name);
    sqlite3_bind_text(st,1,a.data(),(int)a.size(),SQLITE_TRANSIENT); sqlite3_bind_text(st,2,b.data(),(int)b.size(),SQLITE_TRANSIENT);
    sqlite3_bind_text(st,3,c.data(),(int)c.size(),SQLITE_TRANSIENT); sqlite3_bind_text(st,4,d.data(),(int)d.size(),SQLITE_TRANSIENT);
    sqlite3_bind_int64(st,5,(sqlite3_int64)v.type); sqlite3_bind_blob(st,6,v.data.empty()?"":(const void*)v.data.data(),(int)v.data.size(),SQLITE_TRANSIENT);
    bool ok=sqlite3_step(st)==SQLITE_DONE; sqlite3_finalize(st); return ok;
}
static bool db_put_keys(const std::vector<std::pair<std::wstring,std::wstring>>& ks) {   // (lowercase path, display path), one txn
    if(!db_ok) return false; Txn t; if(!t.open) return false;
    for(auto& k:ks) if(!put_key_row(k.first,k.second)) { note("REGB db: key insert failed"); return false; }
    return t.commit();
}
static bool db_put_value(const std::wstring& lk,const Key& k,const Value& v) {
    if(!db_ok) return false; Txn t; if(!t.open) return false;
    if(!put_key_row(lk,k.path) || !put_value_row(lk,k.path,v)) { note("REGB db: value write failed"); return false; }
    return t.commit();
}
static bool db_del_value(const std::wstring& lk,const std::wstring& lname) {
    if(!db_ok || (batch_depth>0 && !batch_open)) return false; sqlite3_stmt* st=nullptr;
    if(sqlite3_prepare_v2(db,"DELETE FROM reg WHERE key_lc=?1 AND val_lc=?2 AND is_val=1",-1,&st,nullptr)!=SQLITE_OK) { note("REGB db: delete prepare failed"); if(batch_depth>0) batch_failed=true; return false; }
    std::string a=utf8(lk), b=utf8(lname);
    sqlite3_bind_text(st,1,a.data(),(int)a.size(),SQLITE_TRANSIENT); sqlite3_bind_text(st,2,b.data(),(int)b.size(),SQLITE_TRANSIENT);
    bool ok=sqlite3_step(st)==SQLITE_DONE;
    if(!ok) { note("REGB db: delete failed"); if(batch_depth>0) batch_failed=true; } sqlite3_finalize(st);   // single statement = implicit transaction (or part of the batch)
    return ok;
}
static bool db_del_key(const std::wstring& lk) {
    if(!db_ok) return false; Txn t; if(!t.open) return false; sqlite3_stmt* st=nullptr;
    if(sqlite3_prepare_v2(db,"DELETE FROM reg WHERE key_lc=?1",-1,&st,nullptr)!=SQLITE_OK) return false;
    std::string a=utf8(lk); sqlite3_bind_text(st,1,a.data(),(int)a.size(),SQLITE_TRANSIENT);
    bool ok=sqlite3_step(st)==SQLITE_DONE; sqlite3_finalize(st); return ok&&t.commit();
}
struct Parser {
    const std::string& s; size_t i=0; bool bad=false;
    explicit Parser(const std::string& t):s(t) {}
    void ws() { while(i<s.size() && (s[i]==' '||s[i]=='\n'||s[i]=='\r'||s[i]=='\t')) i++; }
    bool eat(char c) { ws(); if(i<s.size()&&s[i]==c) { i++; return true; } return false; }
    std::string str() {
        std::string o; ws(); if(i>=s.size()||s[i]!='"') { bad=true; return o; } i++;
        while(i<s.size() && s[i]!='"') {
            char c=s[i++];
            if(c!='\\') { o+=c; continue; }
            if(i>=s.size()) { bad=true; break; }
            char e=s[i++];
            switch(e) {
                case 'n': o+='\n'; break; case 'r': o+='\r'; break; case 't': o+='\t'; break; case 'b': o+='\b'; break; case 'f': o+='\f'; break;
                case 'u': { if(i+4>s.size()) { bad=true; break; } unsigned v=(unsigned)strtoul(s.substr(i,4).c_str(),nullptr,16); i+=4;
                    std::wstring w(1,(wchar_t)v); o+=utf8(w); break; }
                default: o+=e;
            }
        }
        if(i>=s.size()) bad=true; else i++;
        return o;
    }
    void skip() { // any value
        ws(); if(i>=s.size()) { bad=true; return; }
        if(s[i]=='"') { str(); return; }
        if(s[i]=='{') { i++; if(eat('}')) return; do { str(); if(!eat(':')) { bad=true; return; } skip(); } while(!bad && eat(',')); if(!eat('}')) bad=true; return; }
        if(s[i]=='[') { i++; if(eat(']')) return; do skip(); while(!bad && eat(',')); if(!eat(']')) bad=true; return; }
        while(i<s.size() && !strchr(",}] \n\r\t",s[i])) i++;
    }
};
// Legacy registry.json -> `keys`. Returns true when the file existed and parsed completely.
static bool parse_json_file() {
    keys.clear();
    FILE* f=_wfopen(file.c_str(),L"rb"); if(!f) return false;
    std::string t; char b[4096]; size_t n; while((n=fread(b,1,sizeof b,f))>0) t.append(b,n); fclose(f);
    Parser p(t);
    if(!p.eat('{')) { note("REGB import: registry.json is not JSON; ignored"); return false; }
    do {
        std::string k=p.str(); if(!p.eat(':')) { p.bad=true; break; }
        if(k!="keys") { p.skip(); continue; }
        if(!p.eat('[')) { p.bad=true; break; }
        if(p.eat(']')) continue;
        do {
            Key key; if(!p.eat('{')) { p.bad=true; break; }
            do {
                std::string kk=p.str(); if(!p.eat(':')) { p.bad=true; break; }
                if(kk=="path") key.path=wide(p.str());
                else if(kk=="values") {
                    if(!p.eat('[')) { p.bad=true; break; }
                    bool empty=p.eat(']');
                    if(!empty) do {
                        Value v; if(!p.eat('{')) { p.bad=true; break; }
                        do {
                            std::string vk=p.str(); if(!p.eat(':')) { p.bad=true; break; }
                            if(vk=="name") v.name=wide(p.str());
                            else if(vk=="type") { p.ws(); v.type=(DWORD)strtoul(t.c_str()+p.i,nullptr,10); p.skip(); }
                            else if(vk=="hex") { std::string h=p.str(); for(size_t j=0;j+1<h.size();j+=2) v.data.push_back((BYTE)strtoul(h.substr(j,2).c_str(),nullptr,16)); }
                            else p.skip();
                        } while(!p.bad && p.eat(','));
                        if(!p.eat('}')) p.bad=true;
                        key.values[lower(v.name)]=v;
                    } while(!p.bad && p.eat(','));
                    if(!empty && !p.bad && !p.eat(']')) p.bad=true;
                } else p.skip();
            } while(!p.bad && p.eat(','));
            if(!p.eat('}')) p.bad=true;
            if(!p.bad && !key.path.empty()) keys[lower(key.path)]=key;
        } while(!p.bad && p.eat(','));
        if(!p.bad && !p.eat(']')) p.bad=true;
    } while(!p.bad && p.eat(','));
    if(p.bad) { note("REGB import: malformed registry.json; ignored"); keys.clear(); return false; }
    return true;
}
static void open_db() {
    if(db) { sqlite3_close_v2(db); db=nullptr; } db_ok=false;
    std::string path=utf8(dbfile);
    for(int attempt=0;attempt<2;attempt++) {   // attempt 0: normal WAL (shared wal-index); attempt 1: WAL with EXCLUSIVE locking (wal-index in heap, no shm mapping)
        if(sqlite3_open_v2(path.c_str(),&db,SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE|SQLITE_OPEN_NOMUTEX,nullptr)!=SQLITE_OK) {
            char m[300]; snprintf(m,sizeof m,"REGB sqlite open failed: %s",db?sqlite3_errmsg(db):"no handle"); note(m); sqlite3_close_v2(db); db=nullptr; return; }
        sqlite3_busy_timeout(db,2000);
        if(attempt==1) sql("PRAGMA locking_mode=EXCLUSIVE");
        std::string jm=pragma_text("PRAGMA journal_mode=WAL");
        bool ok=jm=="wal" && sql("PRAGMA synchronous=FULL") && sql(SCHEMA);
        if(ok) {
            db_ok=true;
            char m[200]; snprintf(m,sizeof m,"REGB sqlite %s journal_mode=%s synchronous=FULL locking=%s db=registry.sqlite",sqlite3_libversion(),jm.c_str(),attempt?"exclusive":"normal"); note(m);
            return;
        }
        char m[200]; snprintf(m,sizeof m,"REGB sqlite WAL setup failed (journal_mode=%s, attempt %d)%s",jm.c_str(),attempt,attempt?"":"; retrying with exclusive locking"); note(m);
        sqlite3_close_v2(db); db=nullptr;
    }
    note("REGB sqlite UNAVAILABLE: persistent registry writes will fail");
}
// One-time import of the old registry.json into an empty database (PRAGMA user_version 0 -> 1, same transaction).
static void import_legacy_json() {
    int uv=atoi(pragma_text("PRAGMA user_version").c_str());
    if(uv>=1) return;
    bool had=parse_json_file();
    Txn t; if(!t.open) { keys.clear(); return; }
    size_t nk=0,nv=0;
    if(had) for(auto& kv:keys) {
        if(!put_key_row(kv.first,kv.second.path)) { note("REGB import failed; will retry next run"); keys.clear(); return; } nk++;
        for(auto& vv:kv.second.values) { if(!put_value_row(kv.first,kv.second.path,vv.second)) { note("REGB import failed; will retry next run"); keys.clear(); return; } nv++; }
    }
    sql("PRAGMA user_version=1");
    bool done=t.commit(); keys.clear();
    if(!done) { note("REGB import commit failed; will retry next run"); return; }
    if(had) {
        char m[200]; snprintf(m,sizeof m,"REGB imported registry.json: %u keys, %u values -> registry.sqlite",(unsigned)nk,(unsigned)nv); note(m);
        std::wstring dst=file+L".imported"; if(!MoveFileExW(file.c_str(),dst.c_str(),MOVEFILE_REPLACE_EXISTING)) note("REGB import: could not rename registry.json (harmless: user_version already 1)");
    }
}
static void load_db() {
    keys.clear(); if(!db_ok) return;
    sqlite3_stmt* st=nullptr;
    if(sqlite3_prepare_v2(db,"SELECT key_lc,key_path,is_val,val_name,type,data FROM reg ORDER BY is_val",-1,&st,nullptr)!=SQLITE_OK) { note("REGB load: select failed"); return; }
    while(sqlite3_step(st)==SQLITE_ROW) {
        std::wstring lk=wide((const char*)sqlite3_column_text(st,0)); std::wstring path=wide((const char*)sqlite3_column_text(st,1));
        Key& k=keys[lk]; if(k.path.empty()) k.path=path;
        if(sqlite3_column_int(st,2)) {
            Value v; const unsigned char* n=sqlite3_column_text(st,3); v.name=n?wide((const char*)n):L"";
            v.type=(DWORD)sqlite3_column_int64(st,4); const BYTE* b=(const BYTE*)sqlite3_column_blob(st,5); int nb=sqlite3_column_bytes(st,5);
            if(b&&nb>0) v.data.assign(b,b+nb);
            k.values[lower(v.name)]=v;
        }
    }
    sqlite3_finalize(st);
}
static void load_file() { loaded=true; keys.clear(); open_db(); if(db_ok) { import_legacy_json(); load_db(); } }
// Call before any guest runs. dir = LocalState folder.
static void init(const std::wstring& dir, void (*log)(const char*)) {
    std::lock_guard<std::mutex> g(lock); file=dir+L"\\registry.json"; dbfile=dir+L"\\registry.sqlite"; logger=log; loaded=false; handles.clear();
    batch_depth=0; batch_open=false; batch_failed=false; batch_keys.clear();   // closing the connection below drops any open batch transaction
    if(db) { sqlite3_close_v2(db); db=nullptr; } db_ok=false;   // a re-init (tests) reopens and reloads from disk
}
static void ensure() { if(!loaded) load_file(); }

// ---- Win32 semantics
static bool resolve_parent(HKEY h,std::wstring& base) {  // base = lowercase full path of an open key or root
    uintptr_t v=(uintptr_t)h;
    if(auto r=root_name(v&0xFFFFFFFFu)) { if((v>>32)==0||(v>>32)==0xFFFFFFFFu) { base=lower(wide(r)); return true; } }
    auto it=handles.find(v); if(it==handles.end()) return false;
    base=it->second; return true;
}
static std::wstring display_base(const std::wstring& lowerbase) { // original-case path for an existing key or root
    auto it=keys.find(lowerbase); if(it!=keys.end()) return it->second.path;
    std::wstring r=lowerbase; for(auto& c:r) c=(wchar_t)towupper(c); return r;
}
static bool is_root(const std::wstring& l) { return l==L"hkcr"||l==L"hkcu"||l==L"hklm"||l==L"hku"; }
static bool exists(const std::wstring& l) { return is_root(l) || keys.count(l); }
// Batch: every Reg* mutation between begin_batch and the matching end_batch is ONE transaction, so a registration that
// writes thousands of keys costs one fsync and is all-or-nothing. Batches nest by depth: only the outermost begin opens
// the transaction and only the outermost end commits. A nested end_batch(false) cannot undo part of the outer batch, so it
// poisons it and the outermost end rolls everything back. Rolling back restores `keys` to its state at the outermost begin
// and drops handles that point at keys the batch created. Returns false when the batch could not open (begin_batch) or
// did not commit (end_batch); an unbalanced end_batch also returns false and changes nothing.
[[maybe_unused]] static bool begin_batch() {
    std::lock_guard<std::mutex> g(lock); ensure();
    if(batch_depth==0) {
        batch_keys=keys; batch_failed=false;
        batch_open=db_ok && sql("BEGIN IMMEDIATE");
        if(!batch_open) batch_failed=true;
    }
    ++batch_depth;
    return !batch_failed;
}
[[maybe_unused]] static bool end_batch(bool commit=true) {
    std::lock_guard<std::mutex> g(lock);
    if(batch_depth<=0) return false;
    if(!commit) batch_failed=true;
    if(--batch_depth>0) return !batch_failed;
    bool ok=batch_open && !batch_failed;
    if(batch_open) { if(ok) ok=sql("COMMIT"); if(!ok) sql("ROLLBACK"); }
    if(!ok) {
        keys=std::move(batch_keys);
        for(auto it=handles.begin();it!=handles.end();) it=exists(it->second)?std::next(it):handles.erase(it);
    }
    batch_keys.clear(); batch_open=false; batch_failed=false;
    return ok;
}
static LONG split(LPCWSTR sub,std::wstring& out) { // validates and normalizes a subkey ("" ok)
    out.clear(); if(!sub) return 0;
    std::wstring s=sub; if(!s.empty() && s[0]==L'\\') return ERROR_BAD_PATHNAME;
    if(s.size()>255*16) return ERROR_INVALID_PARAMETER;
    std::wstring part;
    for(size_t i=0;i<=s.size();i++) {
        if(i==s.size()||s[i]==L'\\') { if(!part.empty()) { if(!out.empty()) out+=L'\\'; out+=part; part.clear(); } }
        else part+=s[i];
    }
    return 0;
}
static HKEY new_handle(const std::wstring& l) { uintptr_t h=next_handle; next_handle+=4; handles[h]=l; return (HKEY)h; }
static LONG create(HKEY parent,LPCWSTR sub,PHKEY out,DWORD* disp) {
    std::lock_guard<std::mutex> g(lock); ensure();
    if(!out) return ERROR_INVALID_PARAMETER;
    std::wstring base; if(!resolve_parent(parent,base)) return ERROR_INVALID_HANDLE;
    std::wstring rel; if(LONG e=split(sub,rel)) return e;
    std::wstring full=display_base(base), lfull=base; bool created=false;
    std::vector<std::pair<std::wstring,std::wstring>> newkeys;
    size_t pos=0;
    while(pos<rel.size()) {
        size_t e=rel.find(L'\\',pos); std::wstring comp=rel.substr(pos,e==std::wstring::npos?std::wstring::npos:e-pos);
        pos=e==std::wstring::npos?rel.size():e+1;
        full+=L"\\"+comp; lfull+=L"\\"+lower(comp);
        if(!keys.count(lfull)) { Key k; k.path=full; keys[lfull]=k; created=true; newkeys.push_back({lfull,full}); }
    }
    if(created && !db_put_keys(newkeys)) {   // all new path components in ONE transaction
        for(auto& k:newkeys) keys.erase(k.first);
        return ERROR_WRITE_FAULT;
    }
    if(disp) *disp=created?REG_CREATED_NEW_KEY:REG_OPENED_EXISTING_KEY;
    *out=new_handle(lfull); return ERROR_SUCCESS;
}
static LONG WINAPI RegCreateKeyW(HKEY h,LPCWSTR sub,PHKEY out) { return create(h,sub,out,nullptr); }
static LONG WINAPI RegCreateKeyExW(HKEY h,LPCWSTR sub,DWORD,LPWSTR,DWORD,REGSAM,const SECURITY_ATTRIBUTES*,PHKEY out,LPDWORD disp) { return create(h,sub,out,disp); }
static LONG WINAPI RegOpenKeyExW(HKEY h,LPCWSTR sub,DWORD,REGSAM,PHKEY out) {
    std::lock_guard<std::mutex> g(lock); ensure();
    if(!out) return ERROR_INVALID_PARAMETER;
    std::wstring base; if(!resolve_parent(h,base)) return ERROR_INVALID_HANDLE;
    std::wstring rel; if(LONG e=split(sub,rel)) return e;
    std::wstring l=base; if(!rel.empty()) l+=L"\\"+lower(rel);
    if(!exists(l)) return ERROR_FILE_NOT_FOUND;
    *out=new_handle(l); return ERROR_SUCCESS;
}
static LONG WINAPI RegCloseKey(HKEY h) {
    std::lock_guard<std::mutex> g(lock);
    uintptr_t v=(uintptr_t)h;
    if(root_name(v&0xFFFFFFFFu) && ((v>>32)==0||(v>>32)==0xFFFFFFFFu)) return ERROR_SUCCESS;
    return handles.erase(v) ? ERROR_SUCCESS : ERROR_INVALID_HANDLE;
}
static Key* open_key(HKEY h) {
    std::wstring base; if(!resolve_parent(h,base)) return nullptr;
    auto it=keys.find(base); if(it!=keys.end()) return &it->second;
    if(is_root(base)) { Key k; k.path=display_base(base); return &(keys[base]=k); }  // roots hold values lazily
    return nullptr;
}
static bool is_string(DWORD t) { return t==REG_SZ||t==REG_EXPAND_SZ||t==REG_MULTI_SZ; }
static LONG set_value(HKEY h,const std::wstring& name,DWORD type,const BYTE* data,DWORD cb) {
    if(!data && cb) return ERROR_NOACCESS;
    Key* k=open_key(h); if(!k) return ERROR_INVALID_HANDLE;
    Value v; v.name=name; v.type=type; if(cb) v.data.assign(data,data+cb);
    if(!db_put_value(lower(k->path),*k,v)) return ERROR_WRITE_FAULT;
    k->values[lower(name)]=v; return ERROR_SUCCESS;
}
static LONG WINAPI RegSetValueExW(HKEY h,LPCWSTR name,DWORD,DWORD type,const BYTE* data,DWORD cb) {
    std::lock_guard<std::mutex> g(lock); ensure();
    return set_value(h,name?name:L"",type,data,cb);
}
static LONG WINAPI RegSetValueExA(HKEY h,LPCSTR name,DWORD,DWORD type,const BYTE* data,DWORD cb) {
    std::lock_guard<std::mutex> g(lock); ensure();
    std::wstring n; if(name&&*name) { int c=MultiByteToWideChar(CP_ACP,0,name,-1,nullptr,0); if(c>0) { n.resize(c); MultiByteToWideChar(CP_ACP,0,name,-1,&n[0],c); n.resize(c-1); } }
    if(is_string(type) && data && cb) {  // registry stores UTF-16; ANSI strings are converted
        int c=MultiByteToWideChar(CP_ACP,0,(LPCSTR)data,(int)cb,nullptr,0);
        std::vector<WCHAR> w(c>0?c:0); if(c>0) MultiByteToWideChar(CP_ACP,0,(LPCSTR)data,(int)cb,w.data(),c);
        return set_value(h,n,type,(const BYTE*)w.data(),(DWORD)w.size()*2);
    }
    return set_value(h,n,type,data,cb);
}
static LONG query(HKEY h,const std::wstring& name,LPDWORD type,BYTE* data,LPDWORD cb,bool ansi) {
    Key* k=open_key(h); if(!k) return ERROR_INVALID_HANDLE;
    if(data && !cb) return ERROR_INVALID_PARAMETER;
    auto it=k->values.find(lower(name)); if(it==k->values.end()) return ERROR_FILE_NOT_FOUND;
    const Value& v=it->second;
    std::vector<BYTE> out=v.data;
    if(ansi && is_string(v.type) && !v.data.empty()) {
        int c=WideCharToMultiByte(CP_ACP,0,(LPCWSTR)v.data.data(),(int)(v.data.size()/2),nullptr,0,nullptr,nullptr);
        out.assign(c>0?c:0,0); if(c>0) WideCharToMultiByte(CP_ACP,0,(LPCWSTR)v.data.data(),(int)(v.data.size()/2),(LPSTR)out.data(),c,nullptr,nullptr);
    }
    if(type) *type=v.type;
    if(!data) { if(cb) *cb=(DWORD)out.size(); return ERROR_SUCCESS; }
    if(*cb<out.size()) { *cb=(DWORD)out.size(); return ERROR_MORE_DATA; }
    if(!out.empty()) memcpy(data,out.data(),out.size());
    *cb=(DWORD)out.size(); return ERROR_SUCCESS;
}
static LONG WINAPI RegQueryValueExW(HKEY h,LPCWSTR name,LPDWORD,LPDWORD type,LPBYTE data,LPDWORD cb) {
    std::lock_guard<std::mutex> g(lock); ensure(); return query(h,name?name:L"",type,data,cb,false);
}
static LONG WINAPI RegQueryValueExA(HKEY h,LPCSTR name,LPDWORD,LPDWORD type,LPBYTE data,LPDWORD cb) {
    std::lock_guard<std::mutex> g(lock); ensure();
    std::wstring n; if(name&&*name) { int c=MultiByteToWideChar(CP_ACP,0,name,-1,nullptr,0); if(c>0) { n.resize(c); MultiByteToWideChar(CP_ACP,0,name,-1,&n[0],c); n.resize(c-1); } }
    return query(h,n,type,data,cb,true);
}
// Enumeration: the Khronos Vulkan loader reads HKLM\SOFTWARE\Khronos\Vulkan\Drivers with RegEnumValueA and stops at
// ERROR_NO_MORE_ITEMS. Values are ordered by lowercase name (std::map), which is a valid order: Windows promises none.
// A buffer that is too small reports the required size and ERROR_MORE_DATA, as advapi32 does.
static LONG enumerate(HKEY h,DWORD index,std::wstring& name,DWORD* type,BYTE* data,LPDWORD cb,bool ansi) {
    Key* k=open_key(h); if(!k) return ERROR_INVALID_HANDLE;
    if(index>=k->values.size()) return ERROR_NO_MORE_ITEMS;
    auto it=k->values.begin(); std::advance(it,(ptrdiff_t)index);
    const Value& v=it->second;
    name=v.name;
    std::vector<BYTE> out=v.data;
    if(ansi && is_string(v.type) && !v.data.empty()) {
        int c=WideCharToMultiByte(CP_ACP,0,(LPCWSTR)v.data.data(),(int)(v.data.size()/2),nullptr,0,nullptr,nullptr);
        out.assign(c>0?c:0,0); if(c>0) WideCharToMultiByte(CP_ACP,0,(LPCWSTR)v.data.data(),(int)(v.data.size()/2),(LPSTR)out.data(),c,nullptr,nullptr);
    }
    if(type) *type=v.type;
    if(!cb) return ERROR_INVALID_PARAMETER;
    if(!data) { *cb=(DWORD)out.size(); return ERROR_SUCCESS; }
    if(*cb<out.size()) { *cb=(DWORD)out.size(); return ERROR_MORE_DATA; }
    if(!out.empty()) memcpy(data,out.data(),out.size());
    *cb=(DWORD)out.size(); return ERROR_SUCCESS;
}
// Both forms report the value name before the data: a short name buffer fails the call even when the data fits.
static LONG enumerate_named(HKEY h,DWORD index,LPWSTR name,LPDWORD nameLen,DWORD* type,BYTE* data,LPDWORD cb,bool ansi) {
    std::lock_guard<std::mutex> g(lock); ensure();
    if(!nameLen) return ERROR_INVALID_PARAMETER;
    Key* k=open_key(h); if(!k) return ERROR_INVALID_HANDLE;
    if(index>=k->values.size()) return ERROR_NO_MORE_ITEMS;
    std::wstring found; DWORD valueType=REG_NONE, valueSize=0;
    if(LONG e=enumerate(h,index,found,&valueType,nullptr,&valueSize,ansi)) return e;
    size_t need=found.size()+1;
    if(!name||*nameLen<need) { *nameLen=(DWORD)need; return ERROR_MORE_DATA; }
    memcpy(name,found.c_str(),need*sizeof(wchar_t));
    *nameLen=(DWORD)found.size();
    if(type) *type=valueType;
    if(!cb) return ERROR_SUCCESS;
    if(!data) { *cb=valueSize; return ERROR_SUCCESS; }
    if(*cb<valueSize) { *cb=valueSize; return ERROR_MORE_DATA; }
    if(!valueSize) { *cb=0; return ERROR_SUCCESS; }
    return enumerate(h,index,found,type,data,cb,ansi);
}
static LONG WINAPI RegEnumValueW(HKEY h,DWORD index,LPWSTR name,LPDWORD nameLen,LPDWORD,DWORD* type,LPBYTE data,LPDWORD cb) {
    return enumerate_named(h,index,name,nameLen,type,data,cb,false);
}
static LONG WINAPI RegEnumValueA(HKEY h,DWORD index,LPSTR name,LPDWORD nameLen,LPDWORD,DWORD* type,LPBYTE data,LPDWORD cb) {
    std::lock_guard<std::mutex> g(lock); ensure();
    if(!nameLen) return ERROR_INVALID_PARAMETER;
    Key* k=open_key(h); if(!k) return ERROR_INVALID_HANDLE;
    if(index>=k->values.size()) return ERROR_NO_MORE_ITEMS;
    std::wstring found; DWORD valueType=REG_NONE, valueSize=0;
    if(LONG e=enumerate(h,index,found,&valueType,nullptr,&valueSize,true)) return e;
    int chars=WideCharToMultiByte(CP_ACP,0,found.c_str(),(int)found.size()+1,nullptr,0,nullptr,nullptr);
    size_t need=chars>0?(size_t)chars:0;
    if(!name||*nameLen<need) { *nameLen=(DWORD)need; return ERROR_MORE_DATA; }
    WideCharToMultiByte(CP_ACP,0,found.c_str(),(int)found.size()+1,name,(int)need,nullptr,nullptr);
    *nameLen=(DWORD)(need?need-1:0);
    if(type) *type=valueType;
    if(!cb) return ERROR_SUCCESS;
    if(!data) { *cb=valueSize; return ERROR_SUCCESS; }
    if(*cb<valueSize) { *cb=valueSize; return ERROR_MORE_DATA; }
    if(!valueSize) { *cb=0; return ERROR_SUCCESS; }
    return enumerate(h,index,found,type,data,cb,true);
}
static LONG delete_value(HKEY h,const std::wstring& n) {
    Key* k=open_key(h); if(!k) return ERROR_INVALID_HANDLE;
    auto it=k->values.find(lower(n)); if(it==k->values.end()) return ERROR_FILE_NOT_FOUND;
    if(!db_del_value(lower(k->path),lower(n))) return ERROR_WRITE_FAULT;
    k->values.erase(it); return ERROR_SUCCESS;
}
static LONG WINAPI RegDeleteValueA(HKEY h,LPCSTR name) {
    std::lock_guard<std::mutex> g(lock); ensure();
    std::wstring n; if(name&&*name) { int c=MultiByteToWideChar(CP_ACP,0,name,-1,nullptr,0); if(c>0) { n.resize(c); MultiByteToWideChar(CP_ACP,0,name,-1,&n[0],c); n.resize(c-1); } }
    return delete_value(h,n);
}
static LONG WINAPI RegDeleteValueW(HKEY h,LPCWSTR name) {
    std::lock_guard<std::mutex> g(lock); ensure();
    return delete_value(h,name?name:L"");
}
static std::wstring wide_key(LPCSTR s);
static LONG delete_key(HKEY h,LPCWSTR sub) {
    std::lock_guard<std::mutex> g(lock); ensure();
    std::wstring base; if(!resolve_parent(h,base)) return ERROR_INVALID_HANDLE;
    std::wstring rel; if(LONG e=split(sub,rel)) return e;
    if(rel.empty()) return ERROR_ACCESS_DENIED;
    const std::wstring full=base+L"\\"+lower(rel);
    if(!keys.count(full)) return ERROR_FILE_NOT_FOUND;
    const std::wstring prefix=full+L"\\";
    for(const auto& key:keys) if(key.first.compare(0,prefix.size(),prefix)==0) return ERROR_ACCESS_DENIED;
    for(const auto& handle:handles) if(handle.second==full) return ERROR_ACCESS_DENIED;
    if(!db_del_key(full)) return ERROR_WRITE_FAULT;
    keys.erase(full); return ERROR_SUCCESS;
}
static LONG WINAPI RegDeleteKeyW(HKEY h,LPCWSTR sub) { return delete_key(h,sub); }
static LONG WINAPI RegDeleteKeyA(HKEY h,LPCSTR sub) { std::wstring w=wide_key(sub); return delete_key(h,sub?w.c_str():nullptr); }
static LONG WINAPI RegEnumKeyExW(HKEY h,DWORD index,LPWSTR name,LPDWORD nameLen,LPDWORD reserved,LPWSTR cls,LPDWORD clsLen,PFILETIME lastWrite) {
    std::lock_guard<std::mutex> g(lock); ensure();
    if(reserved||!nameLen||(cls&&!clsLen)) return ERROR_INVALID_PARAMETER;
    std::wstring base; if(!resolve_parent(h,base)) return ERROR_INVALID_HANDLE;
    const std::wstring prefix=base+L"\\"; std::vector<std::wstring> children;
    for(const auto& key:keys) if(key.first.compare(0,prefix.size(),prefix)==0) {
        std::wstring tail=key.second.path.substr(key.second.path.find_last_of(L"\\")+1);
        if(key.first.substr(prefix.size()).find(L"\\")==std::wstring::npos) children.push_back(tail);
    }
    std::sort(children.begin(),children.end(),[](const auto& a,const auto& b){return lower(a)<lower(b);});
    if(index>=children.size()) return ERROR_NO_MORE_ITEMS;
    const auto& child=children[index]; DWORD cap=*nameLen;
    if(!name||cap<child.size()+1){*nameLen=(DWORD)child.size()+1;return ERROR_MORE_DATA;}
    memcpy(name,child.c_str(),(child.size()+1)*sizeof(wchar_t));*nameLen=(DWORD)child.size();
    if(cls){if(*clsLen<1){*clsLen=1;return ERROR_MORE_DATA;}cls[0]=L'\0';*clsLen=0;}
    if(lastWrite) *lastWrite={}; return ERROR_SUCCESS;
}
static LONG WINAPI RegEnumKeyExA(HKEY h,DWORD index,LPSTR name,LPDWORD nameLen,LPDWORD reserved,LPSTR cls,LPDWORD clsLen,PFILETIME lastWrite) {
    std::lock_guard<std::mutex> g(lock); ensure();
    if(reserved||!nameLen||(cls&&!clsLen)) return ERROR_INVALID_PARAMETER;
    std::wstring base; if(!resolve_parent(h,base)) return ERROR_INVALID_HANDLE;
    const std::wstring prefix=base+L"\\"; std::vector<std::wstring> children;
    for(const auto& key:keys) if(key.first.compare(0,prefix.size(),prefix)==0&&key.first.substr(prefix.size()).find(L"\\")==std::wstring::npos)
        children.push_back(key.second.path.substr(key.second.path.find_last_of(L"\\")+1));
    std::sort(children.begin(),children.end(),[](const auto& a,const auto& b){return lower(a)<lower(b);});
    if(index>=children.size()) return ERROR_NO_MORE_ITEMS;
    const int chars=WideCharToMultiByte(CP_ACP,0,children[index].c_str(),-1,nullptr,0,nullptr,nullptr);
    std::vector<char> ansi(chars>0?chars:1,'\0');
    if(chars>0) WideCharToMultiByte(CP_ACP,0,children[index].c_str(),-1,ansi.data(),chars,nullptr,nullptr);
    std::string child(ansi.data());DWORD cap=*nameLen;
    if(!name||cap<child.size()+1){*nameLen=(DWORD)child.size()+1;return ERROR_MORE_DATA;}
    memcpy(name,child.c_str(),child.size()+1);*nameLen=(DWORD)child.size();
    if(cls){if(*clsLen<1){*clsLen=1;return ERROR_MORE_DATA;}cls[0]='\0';*clsLen=0;}
    if(lastWrite) *lastWrite={}; return ERROR_SUCCESS;
}
// No transaction can be created here (ktmw32: desktop_policy.h), so any
// transaction handle a caller passes is not one this process issued.
static LONG WINAPI RegCreateKeyTransactedW(HKEY,LPCWSTR,DWORD,LPWSTR,DWORD,REGSAM,const SECURITY_ATTRIBUTES*,PHKEY,LPDWORD,HANDLE,PVOID) {
    return ERROR_INVALID_HANDLE;
}
// ANSI and legacy opens over the same keys (Steam's client locator reads
// HKCU\Software\Valve\Steam\ActiveProcess through the ANSI API).
static std::wstring wide_key(LPCSTR s) {
    std::wstring w; if(!s) return w;
    int c=MultiByteToWideChar(CP_ACP,0,s,-1,nullptr,0); if(c>0) { w.resize(c); MultiByteToWideChar(CP_ACP,0,s,-1,&w[0],c); w.resize(c-1); }
    return w;
}
static LONG WINAPI RegOpenKeyExA(HKEY h,LPCSTR sub,DWORD options,REGSAM sam,PHKEY out) {
    auto w=wide_key(sub); return regb::RegOpenKeyExW(h,sub?w.c_str():nullptr,options,sam,out);
}
static LONG WINAPI RegCreateKeyExA(HKEY h,LPCSTR sub,DWORD reserved,LPSTR,DWORD options,REGSAM sam,const SECURITY_ATTRIBUTES* sa,PHKEY out,LPDWORD disp) {
    auto w=wide_key(sub); return regb::RegCreateKeyExW(h,sub?w.c_str():nullptr,reserved,nullptr,options,sam,sa,out,disp);
}
static LONG WINAPI RegOpenKeyW(HKEY h,LPCWSTR sub,PHKEY out) { return regb::RegOpenKeyExW(h,sub,0,KEY_ALL_ACCESS,out); }
static LONG WINAPI RegOpenKeyA(HKEY h,LPCSTR sub,PHKEY out) { return regb::RegOpenKeyExA(h,sub,0,KEY_ALL_ACCESS,out); }
static LONG WINAPI RegCreateKeyA(HKEY h,LPCSTR sub,PHKEY out) { auto w=wide_key(sub); return regb::RegCreateKeyW(h,sub?w.c_str():nullptr,out); }
struct Export { const char* name; uintptr_t address; };
static const Export exports[]={
    {"RegCreateKeyW",(uintptr_t)&RegCreateKeyW},{"RegCreateKeyExW",(uintptr_t)&RegCreateKeyExW},
    {"RegSetValueExA",(uintptr_t)&RegSetValueExA},{"RegSetValueExW",(uintptr_t)&RegSetValueExW},
    {"RegQueryValueExA",(uintptr_t)&RegQueryValueExA},{"RegQueryValueExW",(uintptr_t)&RegQueryValueExW},
    {"RegDeleteValueA",(uintptr_t)&RegDeleteValueA},{"RegDeleteValueW",(uintptr_t)&RegDeleteValueW},{"RegOpenKeyExW",(uintptr_t)&RegOpenKeyExW},{"RegCloseKey",(uintptr_t)&RegCloseKey},
    {"RegCreateKeyTransactedW",(uintptr_t)&RegCreateKeyTransactedW},
    {"RegOpenKeyExA",(uintptr_t)&RegOpenKeyExA},{"RegCreateKeyExA",(uintptr_t)&RegCreateKeyExA},
    {"RegOpenKeyW",(uintptr_t)&RegOpenKeyW},{"RegOpenKeyA",(uintptr_t)&RegOpenKeyA},{"RegCreateKeyA",(uintptr_t)&RegCreateKeyA},
    {"RegEnumValueA",(uintptr_t)&RegEnumValueA},{"RegEnumValueW",(uintptr_t)&RegEnumValueW},
    {"RegEnumKeyExA",(uintptr_t)&RegEnumKeyExA},{"RegEnumKeyExW",(uintptr_t)&RegEnumKeyExW},
    {"RegDeleteKeyA",(uintptr_t)&RegDeleteKeyA},{"RegDeleteKeyW",(uintptr_t)&RegDeleteKeyW},
};
static uintptr_t lookup(const char* name) { for(auto& e:exports) if(!strcmp(e.name,name)) return e.address; return 0; }
}
