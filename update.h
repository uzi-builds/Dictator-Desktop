#pragma once
#include "release_public.h"
#include "release_version.h"
#include "update_prompt.h"

namespace Updates {
using Json=nlohmann::json;
static std::mutex gate;
static std::atomic<bool> handoff{false};
// WinHTTP runs on an HTTP worker. Only the UI thread touches WebView2.
// Never pass a pointer through a window message or forward native paths, URLs or secrets.
struct Progress {
    DesktopProfileScope owner;
    std::string operation;
    int build;
    const char* phase;
    size_t received, total;
};
static std::mutex progressMutex;
static std::vector<Progress> pending;
static bool ValidOwner(const DesktopProfileScope& owner) {
    return ProfileSessionValid(owner);
}
static void Enqueue(const Progress& p) {
    if(!ValidOwner(p.owner))throw std::runtime_error("profile");
    if(!g_mainHwnd)return;
    std::lock_guard<std::mutex> lock(progressMutex);
    const bool notify=pending.empty();
    if(!notify && pending.back().operation==p.operation && pending.back().owner.epoch==p.owner.epoch &&
       pending.back().phase==p.phase)pending.back()=p;
    else {
        if(pending.size()>=16)pending.erase(pending.begin());
        pending.push_back(p);
    }
    if(notify&&!PostMessageW(g_mainHwnd,WM_APP_UPDATE_PROGRESS,0,0))pending.clear();
}
static void DispatchProgress() {
    std::vector<Progress> batch;
    {std::lock_guard<std::mutex> lock(progressMutex);batch.swap(pending);}
    if(!g_webview||batch.empty())return;
    LPWSTR raw=nullptr;
    if(FAILED(g_webview->get_Source(&raw))||!raw)return;
    const std::wstring source(raw);
    CoTaskMemFree(raw);
    const auto origin=L"http://127.0.0.1:"+std::to_wstring(g_serverPort)+L"/";
    if(source.rfind(origin,0)!=0)return;
    for(const auto& p:batch) {
        if(!ValidOwner(p.owner))continue;
        const Json data={{"kind","dictator.update"},{"profileVersion",p.owner.Version()},
            {"operation",p.operation},{"build",p.build},{"phase",p.phase},{"received",p.received},{"total",p.total}};
        g_webview->PostWebMessageAsJson(Utf8ToWide(data.dump()).c_str());
    }
}
struct Internet {
    HINTERNET value;
    ~Internet(){if(value)WinHttpCloseHandle(value);}
};
static std::string Fetch(const std::wstring& path,size_t limit,const std::function<void(size_t)>& progress={}){
    Internet session{WinHttpOpen(L"Dictator Update",WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,nullptr,nullptr,0)};
    if(!session.value) throw std::runtime_error("network");
    WinHttpSetTimeouts(session.value,7000,10000,15000,60000);
    Internet host{WinHttpConnect(session.value,L"dictator-ai.pages.dev",443,0)};
    if(!host.value)throw std::runtime_error("network");
    Internet req{WinHttpOpenRequest(host.value,L"GET",path.c_str(),nullptr,nullptr,nullptr,WINHTTP_FLAG_SECURE|WINHTTP_FLAG_REFRESH)};
    DWORD deny=WINHTTP_DISABLE_REDIRECTS|WINHTTP_DISABLE_COOKIES;
    if(!req.value||!WinHttpSetOption(req.value,WINHTTP_OPTION_DISABLE_FEATURE,&deny,sizeof(deny))
       ||!WinHttpSendRequest(req.value,L"Cache-Control: no-cache\r\n",-1,nullptr,0,0,0)
       ||!WinHttpReceiveResponse(req.value,nullptr))throw std::runtime_error("network");
    DWORD status=0,len=sizeof(status);
    if(!WinHttpQueryHeaders(req.value,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,nullptr,&status,&len,nullptr)||status!=200)
        throw std::runtime_error(status==404?"unpublished":"network");
    std::string bytes;
    char block[65536]; DWORD n;
    for(;;){
        if(!WinHttpReadData(req.value,block,sizeof(block),&n))throw std::runtime_error("network");
        if(!n)return bytes;
        if(bytes.size()+n>limit)throw std::runtime_error("size");
        bytes.append(block,n);
        if(progress)progress(bytes.size());
    }
}
static Json VerifyManifest(const std::string& envelope){
    const auto doc=Json::parse(envelope);
    const auto payload=doc.at("payload").get<std::string>();
    auto signature=SiteDecodeHex(doc.at("signature").get<std::string>(),384);
    auto hash=Sha256Raw(payload);
    if(hash.size()!=32||signature.size()!=384)throw std::runtime_error("signature");
    BCRYPT_ALG_HANDLE alg=nullptr;BCRYPT_KEY_HANDLE pub=nullptr;
    auto rc=BCryptOpenAlgorithmProvider(&alg,BCRYPT_RSA_ALGORITHM,nullptr,0);
    if(rc>=0)rc=BCryptImportKeyPair(alg,nullptr,BCRYPT_RSAPUBLIC_BLOB,&pub,
        const_cast<PUCHAR>(ReleasePublicKey),sizeof(ReleasePublicKey),0);
    BCRYPT_PKCS1_PADDING_INFO padding{BCRYPT_SHA256_ALGORITHM};
    if(rc>=0)rc=BCryptVerifySignature(pub,&padding,reinterpret_cast<PUCHAR>(hash.data()),32,
        reinterpret_cast<PUCHAR>(signature.data()),384,BCRYPT_PAD_PKCS1);
    if(pub)BCryptDestroyKey(pub);
    if(alg)BCryptCloseAlgorithmProvider(alg,0);
    if(rc<0)throw std::runtime_error("signature");
    const auto m=Json::parse(payload);
    if(m.at("app")!="Dictator"||!m.at("build").is_number_unsigned()||m.at("build")>2147483647||
        !m.at("size").is_number_unsigned()||m.at("size")<1024||m.at("size")>256*1024*1024||
        !std::regex_match(m.at("version").get<std::string>(),std::regex("[0-9]{1,5}(\\.[0-9]{1,5}){1,2}"))||
        SiteDecodeHex(m.at("sha256").get<std::string>(),32).size()!=32)throw std::runtime_error("metadata");
    return m;
}
static bool Match(const Json& m,const std::string& bytes){
    return m.at("size")==bytes.size() && Sha256Raw(bytes)==SiteDecodeHex(m.at("sha256").get<std::string>(),32);
}
static Json Endpoint(bool install,const std::string& body){
    std::unique_lock<std::mutex> guard(gate,std::try_to_lock);
    if(!guard.owns_lock())return {{"ok",false},{"error","busy"}};
    try {
        const auto m=VerifyManifest(Fetch(L"/updates/stable.json",8192));
        int build=m.at("build").get<int>();
        auto ver=m.at("version").get<std::string>();
        bool newer=build>DICTATOR_BUILD;
        if(!install||!newer)return {{"ok",true},{"available",newer},{"version",ver},{"build",build}};
        const auto request=Json::parse(body);
        const auto owner=RequestDesktopProfile();
        const auto operation=request.at("operation").get<std::string>();
        if(request.at("build")!=build || operation.size()!=32 ||
           operation.find_first_not_of("0123456789abcdef")!=std::string::npos)throw std::runtime_error("changed");
        const auto total=m.at("size").get<size_t>();
        auto publish=[&](const char* phase,size_t received){
            Enqueue({owner,operation,build,phase,received,total});
        };
        publish("confirming",0);
        const auto light=request.contains("appearance")&&request["appearance"]=="light";
        const auto russian=!request.contains("language")||request["language"]!="en";
        if(!UpdatePrompt::confirm(g_mainHwnd,Utf8ToWide(ver),light,russian))return {{"ok",true},{"cancelled",true}};
        if(DesktopResponseProfileStale()||!ProfileSessionValid(owner))throw std::runtime_error("profile");
        publish("downloading",0);
        ULONGLONG last=0;
        auto bytes=Fetch(L"/updates/windows-x64/"+std::to_wstring(build)+L"/Dictator-Setup.exe",total,[&](size_t received){
            const auto now=GetTickCount64();
            if(received==total || now-last>=100){publish("downloading",received);last=now;}
        });
        if(bytes.size()!=total)throw std::runtime_error("integrity");
        publish("verifying",bytes.size());
        if(!Match(m,bytes)||DesktopResponseProfileStale())throw std::runtime_error("integrity");
        const auto nonce=DesktopCapability();
        if(nonce.empty())throw std::runtime_error("random");
        auto dir=fs::path(g_dataDir)/L"updates"/Utf8ToWide(nonce);
        fs::create_directories(dir);
        auto file=dir/L"Dictator-Setup.exe";
        if(!WriteTextFileUtf8Atomic(file.wstring(),bytes))throw std::runtime_error("write");
        bytes.clear();bytes.shrink_to_fit();
        struct Lock { HANDLE h; ~Lock(){if(h!=INVALID_HANDLE_VALUE)CloseHandle(h);} };
        Lock lock{CreateFileW(file.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr)};
        if(lock.h==INVALID_HANDLE_VALUE||!Match(m,ReadTextFileUtf8(file.wstring()))||DesktopResponseProfileStale())
            throw std::runtime_error("disk");
        publish("launching",total);
        STARTUPINFOW si{sizeof(si)};PROCESS_INFORMATION pi{};
        std::wstring command=L"\""+file.wstring()+L"\" /SILENT /NORESTART /DICTATORUPDATE=1";
        if(!CreateProcessW(file.c_str(),command.data(),nullptr,nullptr,FALSE,0,nullptr,dir.c_str(),&si,&pi))
            throw std::runtime_error("launch");
        CloseHandle(pi.hThread);CloseHandle(pi.hProcess);
        // Give the renderer time to show the successful handoff before closing.
        handoff=true;
        if(!PostMessageW(g_mainHwnd,WM_APP_UPDATE_HANDOFF,0,0))PostMessageW(g_mainHwnd,WM_CLOSE,0,0);
        return {{"ok",true},{"installing",true}};
    }catch(const std::exception& e){
        const std::string error=e.what();
        for(const auto* safe:{"network","unpublished","launch","write","changed","profile"})
            if(error==safe)return {{"ok",false},{"error",error}};
        return {{"ok",false},{"error","verification_failed"}};
    }
}
}
