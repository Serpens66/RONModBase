#pragma once
#include <windows.h>
#include <string>
#include <string_view>
#include <cstring>
#include <memory>

namespace rf::sharing {
struct Offers { std::string required, full; };
struct View {
    bool host{}, enabled{};
    std::string scope, required, full;
    bool operator==(const View&) const = default;
};

// Only the owning launcher creates the per-process mailbox. No pointers or
// network-supplied paths cross this boundary. Never wait on the game thread.
class Channel {
    struct Data {
        bool host, enabled;
        unsigned starts;
        ULONGLONG updated;
        char scope[257], required[3001], full[3001], incoming[3001], extra[3001];
    };
    HANDLE mapping_{}, mutex_{};
    Data* data_{};
    ULONGLONG retry_{};
    bool connect(DWORD pid=0) {
        if (data_) return true;
        if (!pid && GetTickCount64()<retry_) return false;
        retry_=GetTickCount64()+2000;
        const auto key=L"Local\\RONModBase.Share.1."+std::to_wstring(pid?pid:GetCurrentProcessId());
        const auto lock=key+L".lock";
        if (!mutex_) mutex_=pid?CreateMutexW(nullptr,FALSE,lock.c_str()):
            OpenMutexW(SYNCHRONIZE|MUTEX_MODIFY_STATE,FALSE,lock.c_str());
        if (!mutex_) return false;
        if (pid) {
            mapping_=CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,sizeof(Data),key.c_str());
            if (GetLastError()==ERROR_ALREADY_EXISTS) return false;
        } else mapping_=OpenFileMappingW(FILE_MAP_WRITE,FALSE,key.c_str());
        if (mapping_) data_=static_cast<Data*>(MapViewOfFile(mapping_,FILE_MAP_WRITE,0,0,sizeof(Data)));
        if (!data_ && mapping_) { CloseHandle(mapping_); mapping_=nullptr; }
        return data_!=nullptr;
    }
    template<class F> void use(F fn,DWORD pid=0) noexcept {
        try {
            if (!connect(pid)) return;
            const auto code=WaitForSingleObject(mutex_,0);
            if (code!=WAIT_OBJECT_0 && code!=WAIT_ABANDONED) return;
            if (code==WAIT_ABANDONED) *data_={};
            try { fn(*data_); } catch (...) {}
            ReleaseMutex(mutex_);
        } catch (...) {}
    }
    template<size_t N> static void put(char (&out)[N],std::string_view s) {
        if (s.size()>=N) s={};
        if (!s.empty()) std::memcpy(out,s.data(),s.size());
        out[s.size()]=0;
    }
    template<size_t N> static std::string get(const char (&in)[N]) {
        return {in,strnlen_s(in,N)};
    }
public:
    Channel()=default;
    Channel(const Channel&)=delete;
    ~Channel() {
        if (data_) UnmapViewOfFile(data_);
        if (mapping_) CloseHandle(mapping_);
        if (mutex_) CloseHandle(mutex_);
    }
    void start(DWORD pid,const Offers& o) noexcept {
        use([&](Data& d){ put(d.required,o.required); put(d.full,o.full); },pid);
    }
    Offers offers(std::string_view expected_scope) noexcept {
        Offers o;
        use([&](Data& d){
            if (d.host && get(d.scope)==expected_scope && GetTickCount64()-d.updated<8000) o={get(d.required),d.enabled?get(d.full):""};
        });
        return o;
    }
    void update(bool host,std::string_view scope,std::string_view required,std::string_view full) noexcept {
        use([&](Data& d){
            if (!host || !d.host || get(d.scope)!=scope || GetTickCount64()-d.updated>=8000) d.enabled=false;
            d.host=host;
            put(d.scope,scope); put(d.incoming,required); put(d.extra,full);
            d.updated=GetTickCount64();
        });
    }
    void clear() noexcept { update(false,{},{},{}); }
    void match_started() noexcept {
        use([](Data& d){ ++d.starts; d.enabled=false; d.scope[0]=0; });
    }
    unsigned starts() noexcept {
        unsigned count=0;
        use([&](Data& d){ count=d.starts; });
        return count;
    }
    View view() noexcept {
        View v;
        use([&](Data& d){
            if (GetTickCount64()-d.updated<8000)
                v={d.host,d.enabled,get(d.scope),get(d.incoming),get(d.extra)};
        });
        return v;
    }
    void allow(const std::string& scope,bool enabled) noexcept {
        use([&](Data& d){ if (d.host && !scope.empty() && get(d.scope)==scope) d.enabled=enabled; });
    }
};
}
