// Discover running Ollama servers using Windows' listening socket tables.
#include <iphlpapi.h>
#pragma comment(lib, "iphlpapi.lib")

static std::mutex g_ollamaStartMutex;
static std::string g_ollamaLastUrl;
static std::mutex g_localModelScanMutex;

static unsigned int LocalModelListeningPorts(int family,std::vector<std::string>& urls) {
    constexpr unsigned int lastPort=65535;
    constexpr unsigned int batchSize=512;
    const auto host=family==AF_INET ? "http://127.0.0.1:" : "http://[::1]:";
    SOCKET check=socket(family,SOCK_STREAM,IPPROTO_TCP);
    if(check==INVALID_SOCKET)return 0;
    closesocket(check);
    unsigned int attempted=0;
    for(unsigned int first=1;first<=lastPort;first+=batchSize) {
        WSAPOLLFD sockets[batchSize]{};
        unsigned int ports[batchSize]{};
        ULONG count=0;
        for(unsigned int port=first;port<=lastPort && port<first+batchSize;++port) {
            SOCKET fd=socket(family,SOCK_STREAM,IPPROTO_TCP);
            if(fd==INVALID_SOCKET)continue;
            u_long nonblocking=1;
            if(ioctlsocket(fd,FIONBIO,&nonblocking)!=0){closesocket(fd);continue;}
            ++attempted;
            sockaddr_in v4{};
            v4.sin_family=AF_INET;
            v4.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
            v4.sin_port=htons(static_cast<u_short>(port));
            sockaddr_in6 v6{};
            v6.sin6_family=AF_INET6;
            v6.sin6_addr=in6addr_loopback;
            v6.sin6_port=v4.sin_port;
            const int connected=family==AF_INET
                ? connect(fd,reinterpret_cast<sockaddr*>(&v4),sizeof(v4))
                : connect(fd,reinterpret_cast<sockaddr*>(&v6),sizeof(v6));
            if(connected==0)urls.push_back(host+std::to_string(port));
            else if(WSAGetLastError()==WSAEWOULDBLOCK){
                ports[count]=port;
                sockets[count++]={fd,POLLWRNORM,0};
                continue;
            }
            closesocket(fd);
        }
        // A ready socket must have a successful TCP handshake before any HTTP probe.
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::milliseconds(80);
        while(count){
            const auto timeLeft=std::chrono::duration_cast<std::chrono::milliseconds>(
                deadline-std::chrono::steady_clock::now()).count();
            if(timeLeft<=0||WSAPoll(sockets,count,static_cast<int>(timeLeft))<=0)break;
            for(ULONG i=0;i<count;){
                if(!sockets[i].revents){++i;continue;}
                sockaddr_storage peer{};
                int length=sizeof(peer);
                if((sockets[i].revents&POLLWRNORM) &&
                   getpeername(sockets[i].fd,reinterpret_cast<sockaddr*>(&peer),&length)==0)
                    urls.push_back(host+std::to_string(ports[i]));
                closesocket(sockets[i].fd);
                sockets[i]=sockets[--count];
                ports[i]=ports[count];
            }
        }
        for(ULONG i=0;i<count;++i)closesocket(sockets[i].fd);
    }
    return attempted;
}
static const std::string kOllamaDefaultUrl = "http://127.0.0.1:11434";

static fs::path OllamaLocalAppData() {
    wchar_t path[MAX_PATH]{};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, path)))
        return fs::path(path);
    wchar_t local[32768]{};
    const DWORD size=GetEnvironmentVariableW(L"LOCALAPPDATA",local,32768);
    return size && size<32768 ? fs::path(local) : fs::path{};
}

static fs::path OllamaExecutable() {
    const auto local=OllamaLocalAppData();
    const auto installed=local/L"Programs"/L"Ollama"/L"ollama.exe";
    if (!local.empty() && FileExistsW(installed.wstring())) return installed;
    wchar_t path[32768]{};
    for (const HKEY hive : {HKEY_CURRENT_USER,HKEY_LOCAL_MACHINE}) {
        DWORD bytes=sizeof(path);
        if (RegGetValueW(hive,L"Software\\Microsoft\\Windows\\CurrentVersion\\App Paths\\ollama.exe",
                         nullptr,RRF_RT_REG_SZ|RRF_RT_REG_EXPAND_SZ,nullptr,path,&bytes)==ERROR_SUCCESS &&
            FileExistsW(path)) return fs::path(path);
    }
    const DWORD size=SearchPathW(nullptr,L"ollama.exe",nullptr,32768,path,nullptr);
    return size && size<32768 ? fs::path(path) : fs::path{};
}

static std::vector<wchar_t> OllamaServeEnvironment(const std::string& root) {
    auto block=GetEnvironmentStringsW();
    if (!block) throw std::runtime_error("Unable to read the environment");
    std::vector<std::wstring> values;
    for (const wchar_t* entry=block;*entry;entry+=wcslen(entry)+1) {
        if (_wcsnicmp(entry,L"OLLAMA_HOST=",12)!=0) values.emplace_back(entry);
    }
    FreeEnvironmentStringsW(block);
    values.push_back(L"OLLAMA_HOST="+Utf8ToWide(root.substr(7)));
    std::sort(values.begin(),values.end(),[](const auto& a,const auto& b){return _wcsicmp(a.c_str(),b.c_str())<0;});
    std::vector<wchar_t> result;
    for (const auto& value:values) result.insert(result.end(),value.c_str(),value.c_str()+value.size()+1);
    result.push_back(L'\0');
    return result;
}

static std::string OllamaFreeLoopbackUrl() {
    SOCKET listener=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
    if (listener==INVALID_SOCKET) return {};
    sockaddr_in address{};
    address.sin_family=AF_INET;
    address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    int size=sizeof(address);
    const bool ready=bind(listener,reinterpret_cast<sockaddr*>(&address),size)==0 &&
                     getsockname(listener,reinterpret_cast<sockaddr*>(&address),&size)==0;
    closesocket(listener);
    return ready ? "http://127.0.0.1:"+std::to_string(ntohs(address.sin_port)) : "";
}

static std::string OllamaLocalUrl(std::string value) {
    if (value.empty()) return {};
    if (value.find("://") == std::string::npos) value = "http://" + value;
    static const std::regex local(R"(^http://(localhost|127(?:\.[0-9]{1,3}){3}|0\.0\.0\.0|\[::1?\])(?::([0-9]{1,5}))?(?:/v1)?/?$)", std::regex::icase);
    std::smatch match;
    if (!std::regex_match(value, match, local)) return {};
    const int port = match[2].matched ? std::stoi(match[2]) : 11434;
    if (port < 1 || port > 65535) return {};
    std::string host = match[1];
    if (host == "0.0.0.0") host = "127.0.0.1";
    if (host == "[::]") host = "[::1]";
    return "http://" + host + ":" + std::to_string(port);
}

static std::string OllamaConfiguredHost() {
    wchar_t buffer[1024]{};
    const DWORD len = GetEnvironmentVariableW(L"OLLAMA_HOST", buffer, 1024);
    if (len && len < 1024) return WideToUtf8(buffer);
    for (const auto& source : {
        std::make_pair(HKEY_CURRENT_USER, L"Environment"),
        std::make_pair(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Environment")}) {
        DWORD bytes = sizeof(buffer);
        if (RegGetValueW(source.first, source.second, L"OLLAMA_HOST", RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, nullptr, buffer, &bytes) == ERROR_SUCCESS)
            return WideToUtf8(buffer);
    }
    return {};
}

static nlohmann::json OllamaProbe(const std::string& root, const wchar_t* route) {
    const auto address = Utf8ToWide(root);
    wchar_t host[256]{};
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.lpszHostName = host;
    parts.dwHostNameLength = 256;
    if (!WinHttpCrackUrl(address.c_str(), 0, 0, &parts)) return {};
    std::wstring hostname(host, parts.dwHostNameLength);
    if (hostname.empty()) return {};
    struct InternetHandle {
        HINTERNET value;
        ~InternetHandle(){ if(value) WinHttpCloseHandle(value); }
    };
    InternetHandle session{WinHttpOpen(L"Dictator Ollama discovery", WINHTTP_ACCESS_TYPE_NO_PROXY, nullptr, nullptr, 0)};
    if (!session.value) return {};
    WinHttpSetTimeouts(session.value, 450, 450, 450, 450);
    InternetHandle connection{WinHttpConnect(session.value, hostname.c_str(), parts.nPort, 0)};
    if (!connection.value) return {};
    InternetHandle request{WinHttpOpenRequest(connection.value, L"GET", route, nullptr, nullptr, nullptr, 0)};
    if (!request.value) return {};
    DWORD disable = WINHTTP_DISABLE_REDIRECTS;
    WinHttpSetOption(request.value, WINHTTP_OPTION_DISABLE_FEATURE, &disable, sizeof(disable));
    if (!WinHttpSendRequest(request.value,nullptr,0,nullptr,0,0,0) || !WinHttpReceiveResponse(request.value,nullptr)) return {};
    DWORD status=0, size=sizeof(status);
    if (!WinHttpQueryHeaders(request.value,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,nullptr,&status,&size,nullptr) || status!=200) return {};
    std::string body;
    char chunk[4096];
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(2);
    for (;;) {
        DWORD read=0;
        if (!WinHttpReadData(request.value,chunk,sizeof(chunk),&read)) return {};
        if (!read) break;
        body.append(chunk,read);
        if (body.size()>1024*1024 || std::chrono::steady_clock::now()>deadline) return {};
    }
    return nlohmann::json::parse(body,nullptr,false);
}

static void OllamaListeningUrls(std::vector<std::string>& urls) {
    ULONG bytes=0;
    GetTcpTable(nullptr,&bytes,FALSE);
    std::vector<unsigned char> data(bytes);
    if (bytes && GetTcpTable(reinterpret_cast<PMIB_TCPTABLE>(data.data()),&bytes,FALSE)==NO_ERROR) {
        const auto* table=reinterpret_cast<PMIB_TCPTABLE>(data.data());
        for (DWORD i=0;i<table->dwNumEntries;++i) {
            const auto& row=table->table[i];
            const auto host=ntohl(row.dwLocalAddr);
            if (row.dwState!=MIB_TCP_STATE_LISTEN || (host && (host>>24)!=127)) continue;
            IN_ADDR addr{};addr.S_un.S_addr=host?row.dwLocalAddr:htonl(0x7f000001);
            char name[INET_ADDRSTRLEN]{};
            if (inet_ntop(AF_INET,&addr,name,sizeof(name))) urls.push_back("http://"+std::string(name)+":"+std::to_string(ntohs(static_cast<u_short>(row.dwLocalPort))));
        }
    }
    bytes=0;
    GetTcp6Table(nullptr,&bytes,FALSE);
    data.resize(bytes);
    if (bytes && GetTcp6Table(reinterpret_cast<PMIB_TCP6TABLE>(data.data()),&bytes,FALSE)==NO_ERROR) {
        const auto* table=reinterpret_cast<PMIB_TCP6TABLE>(data.data());
        for (DWORD i=0;i<table->dwNumEntries;++i) {
            const auto& row=table->table[i];
            if (row.State==MIB_TCP_STATE_LISTEN && (IN6_IS_ADDR_LOOPBACK(&row.LocalAddr)||IN6_IS_ADDR_UNSPECIFIED(&row.LocalAddr)))
                urls.push_back("http://[::1]:"+std::to_string(ntohs(static_cast<u_short>(row.dwLocalPort))));
        }
    }
}

static std::string OllamaRecentListener() {
    const auto local=OllamaLocalAppData();
    if(local.empty())return {};
    std::ifstream log(local/L"Ollama"/L"server.log",std::ios::binary|std::ios::ate);
    if(!log)return {};
    const auto size=static_cast<std::streamoff>(log.tellg());
    if(size<=0)return {};
    const auto tail=std::min<std::streamoff>(size,128*1024);
    log.seekg(size-tail);
    std::string text(static_cast<size_t>(tail),'\0');
    log.read(text.data(),tail);
    static const std::regex listener(R"(Listening on ((?:localhost|127(?:\.[0-9]{1,3}){3}|0\.0\.0\.0|\[::1?\]):[0-9]{1,5})\b)",std::regex::icase);
    std::string recent;
    for(std::sregex_iterator it(text.begin(),text.end(),listener),end;it!=end;++it)
        recent=OllamaLocalUrl((*it)[1]);
    return recent;
}



static nlohmann::json LocalModelProbe(const std::string& root) {
    const auto version=OllamaProbe(root,L"/api/version");
    if(version.is_object() && version.contains("version") && version["version"].is_string()){
        const auto tags=OllamaProbe(root,L"/api/tags");
        if(tags.is_object() && tags.contains("models") && tags["models"].is_array())
            return {{"url",root},{"protocol","ollama"},{"models",tags["models"]},{"version",version["version"]}};
    }

    const auto catalog=OllamaProbe(root,L"/v1/models");
    if(!catalog.is_object()||!catalog.contains("data")||!catalog["data"].is_array())return {};
    auto models=nlohmann::json::array();
    for(const auto& item:catalog["data"]){
        if(!item.is_object()||!item.contains("id")||!item["id"].is_string())continue;
        const auto vendor=item.find("owned_by");
        if(vendor==item.end()||(*vendor!="llamacpp"&&*vendor!="llama.cpp"))continue;
        models.push_back({{"name",item["id"]}});
    }
    if(models.empty())return {};
    return {{"url",root},{"protocol","llamacpp"},{"models",models}};
}

static nlohmann::json OllamaFind(const nlohmann::json& args) {
    const std::string configured=OllamaLocalUrl(OllamaConfiguredHost());
    const std::string requested=OllamaLocalUrl(args.value("root",""));
    const bool strict=args.value("strict",false);
    const bool scanAll=!strict&&args.value("scanAll",false);
    unsigned int checkedIPv4=0,checkedIPv6=0;
    std::vector<std::string> candidates;
    if (strict) {
        candidates.push_back(requested);
    } else {
        if(!requested.empty() && requested!=kOllamaDefaultUrl && requested!="http://localhost:11434") candidates.push_back(requested);
        candidates.insert(candidates.end(),{configured,scanAll?"":g_ollamaLastUrl,OllamaLocalUrl(args.value("lastUrl","")),
            requested,OllamaRecentListener(),kOllamaDefaultUrl,"http://[::1]:11434",
            "http://127.0.0.1:8080","http://[::1]:8080"});
        const auto known=args.find("knownUrls");
        if(known!=args.end()&&known->is_array()){
            size_t count=0;
            for(const auto& item:*known){
                if(count++>=128)break;
                if(item.is_string())candidates.push_back(OllamaLocalUrl(item.get<std::string>()));
            }
        }
        OllamaListeningUrls(candidates);
        if(scanAll){
            std::vector<std::string> ipv6;
            std::thread second([&]{checkedIPv6=LocalModelListeningPorts(AF_INET6,ipv6);});
            checkedIPv4=LocalModelListeningPorts(AF_INET,candidates);
            second.join();
            candidates.insert(candidates.end(),ipv6.begin(),ipv6.end());
        }
    }
    std::vector<std::string> unique;
    for (const auto& url:candidates)
        if (!url.empty() && std::find(unique.begin(),unique.end(),url)==unique.end()) unique.push_back(url);
    std::vector<nlohmann::json> results(unique.size());
    std::atomic<size_t> next{0};
    std::vector<std::thread> workers;
    for(size_t i=0;i<std::min<size_t>(8,unique.size());++i) workers.emplace_back([&]{
        for(size_t j=next++;j<unique.size();j=next++) {
            results[j]=LocalModelProbe(unique[j]);
        }
    });
    for(auto& worker:workers) worker.join();
    auto servers=nlohmann::json::array();
    for(const auto& item:results) if(item.is_object())servers.push_back(item);
    auto result=nlohmann::json{{"ok",!servers.empty()},{"servers",servers},{"checked",unique.size()}};
    if(scanAll)result["portScan"]={{"ipv4",checkedIPv4},{"ipv6",checkedIPv6}};
    return result;
}

static nlohmann::json OllamaStart(const std::string& body) {
    const auto args=nlohmann::json::parse(body.empty()?"{}":body,nullptr,false);
    if(!args.is_object())return {{"ok",false},{"error","Invalid Ollama settings"}};
    if(args.value("scanAll",false)&&!args.value("strict",false)){
        // Keep ordinary model requests independent of a user-initiated full pass.
        std::unique_lock<std::mutex> scan(g_localModelScanMutex,std::try_to_lock);
        if(!scan.owns_lock())return {{"ok",false},{"reason","scan_running"}};
        return OllamaFind(args);
    }
    std::lock_guard<std::mutex> guard(g_ollamaStartMutex);
    auto result=OllamaFind(args);
    const auto required=args.value("requiredProtocol","");
    const auto matchesRequired=[&](const nlohmann::json& reply){
        if(!reply.value("ok",false))return false;
        return required.empty()||std::any_of(reply["servers"].begin(),reply["servers"].end(),
            [&](const auto& server){return server.value("protocol","")==required;});
    };
    if(matchesRequired(result)){
        g_ollamaLastUrl=result["servers"].front().value("url","");
        return result;
    }
    result["ok"]=false;
    const auto exe=OllamaExecutable();
    if(exe.empty()){
        result["reason"]="not_installed";
        return result;
    }
    if(!args.value("start",false)){
        result["reason"]="not_running";
        return result;
    }

    const auto requested=OllamaLocalUrl(args.value("root",""));
    const auto configured=OllamaLocalUrl(OllamaConfiguredHost());
    const bool automatic=!args.value("strict",false)&&configured.empty();
    std::string root=args.value("strict",false) ? requested : (configured.empty()?kOllamaDefaultUrl:configured);
    if(root.empty()){
        result["reason"]="invalid_address";
        return result;
    }
    if(automatic){
        std::vector<std::string> listening;
        OllamaListeningUrls(listening);
        if(std::find(listening.begin(),listening.end(),root)!=listening.end() ||
           std::find(listening.begin(),listening.end(),"http://[::1]:11434")!=listening.end()) {
            const auto free=OllamaFreeLoopbackUrl();
            if(!free.empty()) root=free;
        }
    }

    auto environment=OllamaServeEnvironment(root);
    std::wstring command=SubQuote(exe.wstring())+L" serve";
    std::vector<wchar_t> line(command.begin(),command.end());
    line.push_back(0);
    STARTUPINFOW si{};
    si.cb=sizeof(si);
    PROCESS_INFORMATION pi{};
    if(!CreateProcessW(exe.c_str(),line.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW|CREATE_UNICODE_ENVIRONMENT,
                       environment.data(),exe.parent_path().c_str(),&si,&pi)) {
        result["reason"]="launch_failed";
        result["win32Error"]=GetLastError();
        result["address"]=root;
        return result;
    }
    CloseHandle(pi.hThread);
    const nlohmann::json probe = {{"root",root},{"strict",true}};
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(15);
    do {
        result=OllamaFind(probe);
        if(result["ok"]==true)break;
        if(WaitForSingleObject(pi.hProcess,250)==WAIT_OBJECT_0){
            DWORD code=0;
            GetExitCodeProcess(pi.hProcess,&code);
            result["exitCode"]=code;
            break;
        }
    } while(std::chrono::steady_clock::now()<deadline);
    CloseHandle(pi.hProcess);
    if(result["ok"]!=true){
        // Another launcher can start Ollama while its first process is exiting.
        auto concurrent=OllamaFind(args);
        if(matchesRequired(concurrent)){
            g_ollamaLastUrl=concurrent["servers"].front().value("url","");
            return concurrent;
        }
        result["reason"]="startup_not_ready";
        result["address"]=root;
    } else {
        g_ollamaLastUrl=root;
    }
    return result;
}
