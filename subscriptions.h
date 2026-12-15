// Native subscription login. Secrets never cross the WebView boundary.
#include <wincrypt.h>
#include <sddl.h>
#include <functional>
#include <set>
using SubJson = nlohmann::json;
static std::mutex g_subscriptionMutex;
static std::mutex g_loginMutex;
// Test seams are native-only; no HTTP request can change endpoints or credential paths.
static int g_subscriptionCallbackPort=1455;
static std::wstring g_claudeExeTestOverride,g_claudeCredentialsTestOverride;
static std::string SubRedirectUri(){return "http://localhost:"+std::to_string(g_subscriptionCallbackPort)+"/auth/callback";}
static std::function<int(const std::string&,const std::string&,const std::string&,const std::string&,std::string&)> g_subscriptionTransport;
static long long SubNow() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count(); }
static int SubHttp(const std::string& url,const std::string& method,const std::string& headers,const std::string& body,std::string& result,int timeoutMs=120000,SubJson* responseHeaders=nullptr) {
    if(g_subscriptionTransport)return g_subscriptionTransport(url,method,headers,body,result);
    return HttpText(url,method,headers,body,result,timeoutMs,responseHeaders);
}
static void SubPrivatePath(const std::wstring& path) {
    HANDLE token=nullptr; if(!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&token))throw std::runtime_error("Cannot protect credential directory");
    DWORD size=0;GetTokenInformation(token,TokenUser,nullptr,0,&size);std::vector<BYTE> buffer(size);
    if(!GetTokenInformation(token,TokenUser,buffer.data(),size,&size)){CloseHandle(token);throw std::runtime_error("Cannot read current user SID");}CloseHandle(token);
    LPWSTR sid=nullptr;ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(buffer.data())->User.Sid,&sid);
    if(!sid)throw std::runtime_error("Cannot protect credentials");
    std::wstring dacl=L"D:P(A;;FA;;;SY)(A;;FA;;;"+std::wstring(sid)+L")";LocalFree(sid);
    PSECURITY_DESCRIPTOR descriptor=nullptr;
    bool ok=ConvertStringSecurityDescriptorToSecurityDescriptorW(dacl.c_str(),SDDL_REVISION_1,&descriptor,nullptr) && SetFileSecurityW(path.c_str(),DACL_SECURITY_INFORMATION|PROTECTED_DACL_SECURITY_INFORMATION,descriptor);
    if(descriptor)LocalFree(descriptor);if(!ok)throw std::runtime_error("Cannot apply private credential permissions");
}
static bool SubSameProfile(const DesktopProfileScope& a,const DesktopProfileScope& b) {
    return a.name==b.name && a.epoch==b.epoch;
}
static bool SubOwnerActive(const DesktopProfileScope& owner) {
    return SubSameProfile(owner,RequestDesktopProfile()) && SubSameProfile(owner,CurrentDesktopProfile());
}
static bool SubWindowsSessionAllowed() {
    const auto scope=RequestDesktopProfile();
    return scope.name==L"guest" && SubOwnerActive(scope);
}
static std::wstring SubVaultPath() {
    auto directory=DesktopProfileDirectory()+L"\\secure";fs::create_directories(directory);SubPrivatePath(directory);return directory+L"\\subscriptions.dpapi";
}
static SubJson SubReadVault() {
    auto path=SubVaultPath();if(!FileExistsW(path))return SubJson::object();auto encrypted=ReadTextFileUtf8(path);
    DATA_BLOB input{static_cast<DWORD>(encrypted.size()),reinterpret_cast<BYTE*>(encrypted.data())},output{};
    const auto owner=RequestDesktopProfile();
    auto entropy=DesktopProfileEntropy(owner);
    if(!SubOwnerActive(owner))throw std::runtime_error("Profile changed");
    if(!CryptUnprotectData(&input,nullptr,&entropy,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&output))throw std::runtime_error("Windows could not decrypt Dictator credentials for this user");
    std::string plain(reinterpret_cast<char*>(output.pbData),output.cbData);SecureZeroMemory(output.pbData,output.cbData);LocalFree(output.pbData);
    auto vault=SubJson::parse(plain);SecureZeroMemory(plain.data(),plain.size());if(!vault.is_object())throw std::runtime_error("Invalid credential store");return vault;
}
static void SubWriteVault(const SubJson& vault) {
    auto path=SubVaultPath();std::string plain=vault.dump();DATA_BLOB input{static_cast<DWORD>(plain.size()),reinterpret_cast<BYTE*>(plain.data())},output{};
    const auto owner=RequestDesktopProfile();
    auto entropy=DesktopProfileEntropy(owner);
    std::lock_guard<std::mutex> profileLock(g_stateMutex);
    if(!SubSameProfile(owner,g_desktopProfile)){SecureZeroMemory(plain.data(),plain.size());throw std::runtime_error("Profile changed");}
    if(!CryptProtectData(&input,L"Dictator subscriptions",&entropy,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&output)){SecureZeroMemory(plain.data(),plain.size());throw std::runtime_error("Windows credential encryption failed");}
    SecureZeroMemory(plain.data(),plain.size());std::string encrypted(reinterpret_cast<char*>(output.pbData),output.cbData);LocalFree(output.pbData);
    if(!WriteTextFileUtf8Atomic(path,encrypted))throw std::runtime_error("Cannot save protected credentials");SubPrivatePath(path);
}
static SubJson SubJwtClaims(const std::string& token) {
    try {auto a=token.find('.'),b=token.find('.',a+1);if(a==std::string::npos||b==std::string::npos)return SubJson::object();auto part=token.substr(a+1,b-a-1);for(char& c:part){if(c=='-')c='+';if(c=='_')c='/';}while(part.size()%4)part+='=';
        DWORD length=0;CryptStringToBinaryA(part.c_str(),static_cast<DWORD>(part.size()),CRYPT_STRING_BASE64,nullptr,&length,nullptr,nullptr);std::string decoded(length,'\0');if(!CryptStringToBinaryA(part.c_str(),static_cast<DWORD>(part.size()),CRYPT_STRING_BASE64,reinterpret_cast<BYTE*>(decoded.data()),&length,nullptr,nullptr))return SubJson::object();decoded.resize(length);return SubJson::parse(decoded);
    }catch(...){return SubJson::object();}
}
static const std::string SUB_OPENAI_CLIENT="app_EMoamEEZ73f0CkXaXp7hrann"; // OpenAI's public native-client profile; configurable in an authorized build.
static std::string SubSafeError(int status) { return status==401||status==403?"Авторизация истекла или отозвана. Войдите снова.":status==429?"Провайдер ограничил частоту запросов. Повторите позже.":"Провайдер не ответил успешно (HTTP "+std::to_string(status)+")."; }
static SubJson SubOpenAIGrant(const SubJson& payload,const SubJson& previous=SubJson::object()) {
    if(!payload.contains("access_token")||!payload["access_token"].is_string()||payload["access_token"].get<std::string>().empty())throw std::runtime_error("OpenAI did not return an access token");
    SubJson grant=previous;grant["access"]=payload["access_token"];grant["refresh"]=payload.value("refresh_token",previous.value("refresh",""));grant["expires"]=SubNow()+payload.value("expires_in",3600LL)*1000;
    grant["clientId"]=previous.value("clientId",SUB_OPENAI_CLIENT);grant["type"]="oauth";grant["source"]="Dictator PKCE";
    auto claims=SubJwtClaims(payload.value("id_token",payload.value("access_token","")));auto auth=claims.value("https://api.openai.com/auth",SubJson::object());
    grant["accountId"]=auth.value("chatgpt_account_id",previous.value("accountId",""));grant["label"]=claims.value("email",previous.value("label","ChatGPT"));return grant;
}
static std::wstring SubLocalHome(const wchar_t* name,const wchar_t* defaultFolder) {
    wchar_t value[32768]{};
    const DWORD size=GetEnvironmentVariableW(name,value,32768);
    if(size>0&&size<32768)return value;
    const DWORD profile=GetEnvironmentVariableW(L"USERPROFILE",value,32768);
    return profile>0&&profile<32768?(fs::path(value)/defaultFolder).wstring():L"";
}

static SubJson SubLocalGrant(const std::string& provider) {
    if(g_subscriptionTransport||!SubWindowsSessionAllowed())return SubJson::object();
    try {
        const bool openai=provider=="openai";
        const auto home=openai?SubLocalHome(L"CODEX_HOME",L".codex"):SubLocalHome(L"CLAUDE_CONFIG_DIR",L".claude");
        if(home.empty())return SubJson::object();
        const auto file=fs::path(home)/(openai?L"auth.json":L".credentials.json");
        std::error_code ec;
        const auto size=fs::file_size(file,ec);
        if(ec||size>1024*1024)return SubJson::object();
        const auto data=SubJson::parse(ReadTextFileUtf8(file.wstring()),nullptr,false);
        if(!data.is_object())return SubJson::object();
        if(openai) {
            const auto mode=data.value("auth_mode","chatgpt");
            if(mode!="chatgpt"&&mode!="chatgptAuthTokens")return SubJson::object();
            const auto tokens=data.value("tokens",SubJson::object());
            const auto access=tokens.value("access_token","");
            const auto claims=SubJwtClaims(access);
            auto account=tokens.value("account_id","");
            if(account.empty())account=claims.value("https://api.openai.com/auth",SubJson::object()).value("chatgpt_account_id","");
            const auto expiry=claims.value("exp",0LL);
            if(access.empty()||account.empty()||expiry<=0||expiry>SubNow()/1000+366LL*24*60*60)return SubJson::object();
            const auto identity=SubJwtClaims(tokens.value("id_token",""));
            return {{"access",access},{"accountId",account},{"expires",expiry*1000},{"label",identity.value("email","ChatGPT")},{"source","Codex CLI"},{"type","oauth"}};
        }
        const auto oauth=data.value("claudeAiOauth",SubJson::object());
        const auto access=oauth.value("accessToken","");
        if(access.empty())return SubJson::object();
        return {{"access",access},{"expires",oauth.value("expiresAt",0LL)},{"label",oauth.value("subscriptionType","Claude Code")},{"source","Claude Code (local)"},{"type","oauth"}};
    }catch(...){return SubJson::object();}
}

static bool SubLocalAllowed(const SubJson& vault,const std::string& provider) {
    return !vault.value("disabledLocal",SubJson::object()).value(provider,false);
}

static SubJson SubRefresh(SubJson& vault,const std::string& provider) {
    const auto local=SubLocalAllowed(vault,provider)?SubLocalGrant(provider):SubJson::object();
    if(!vault.contains(provider)) {
        if(local.value("expires",0LL)>SubNow())return local;
        throw std::runtime_error("Подписка не подключена или локальная сессия истекла. Откройте официальный CLI, чтобы обновить её.");
    }
    auto grant=vault[provider];
    if(grant.value("expires",0LL)>SubNow()+90000)return grant;
    if(local.value("expires",0LL)>SubNow()+90000)return local;
    auto refresh=grant.value("refresh","");if(refresh.empty())throw std::runtime_error("Нет refresh token. Войдите заново.");
    std::string response;bool claude=provider=="anthropic";
    int status=claude?SubHttp("https://platform.claude.com/v1/oauth/token","POST","Content-Type: application/json\r\n",SubJson({{"grant_type","refresh_token"},{"refresh_token",refresh},{"client_id","9d1c250a-e61b-44d9-88ed-5944d1962f5e"}}).dump(),response,8000):SubHttp("https://auth.openai.com/oauth/token","POST","Content-Type: application/x-www-form-urlencoded\r\n","grant_type=refresh_token&client_id="+UrlEncode(grant.value("clientId",SUB_OPENAI_CLIENT))+"&refresh_token="+UrlEncode(refresh),response,8000);
    if(status<200||status>=300)throw std::runtime_error(SubSafeError(status));auto payload=SubJson::parse(response,nullptr,false);if(!payload.is_object())throw std::runtime_error("Провайдер вернул некорректный ответ обновления входа.");
    if(claude){if(payload.value("access_token","").empty())throw std::runtime_error("Claude не вернул access token.");grant["access"]=payload["access_token"];grant["refresh"]=payload.value("refresh_token",refresh);grant["expires"]=SubNow()+payload.value("expires_in",3600LL)*1000;vault[provider]=grant;}else vault[provider]=SubOpenAIGrant(payload,grant);
    SubWriteVault(vault);return vault[provider];
}
static std::string SubSyncOpenCode(const std::string& provider,const SubJson& grant,bool remove=false) {
    // Never mirror a profile's tokens into the shared OpenCode process.
    // The test transport is in-memory and performs no bridge I/O.
    if(!g_subscriptionTransport||!SubWindowsSessionAllowed())return "";
    if(g_openCodeDir.empty())return "";
    std::string response;SubJson body={{"type","oauth"},{"access",grant.value("access","")},{"refresh",grant.value("refresh","")},{"expires",grant.value("expires",0LL)}};
    if(!grant.value("accountId","").empty())body["accountId"]=grant["accountId"];
    int status=g_subscriptionTransport("fixture://bridge/auth/"+provider,remove?"DELETE":"PUT","Content-Type: application/json\r\n",remove?"":body.dump(),response);
    return status>=200&&status<300?"":"OpenCode: не удалось синхронизировать сохранённый вход (HTTP "+std::to_string(status)+")";
}
static bool g_claudeForceMissingTest=false;
static std::wstring SubClaudeExe() {
    if(g_claudeForceMissingTest)return L"";
    if(!g_claudeExeTestOverride.empty())return g_claudeExeTestOverride;
    wchar_t found[32768]{};if(SearchPathW(nullptr,L"claude.exe",nullptr,32768,found,nullptr))return found;
    wchar_t profile[32768]{};GetEnvironmentVariableW(L"USERPROFILE",profile,32768);std::wstring base=profile;
    for(auto candidate:{base+L"\\.local\\bin\\claude.exe",base+L"\\AppData\\Roaming\\npm\\node_modules\\@anthropic-ai\\claude-code\\bin\\claude.exe"})if(FileExistsW(candidate))return candidate;
    return L"";
}
static SubJson SubImportClaude() {
    auto credentials=!g_claudeCredentialsTestOverride.empty()?g_claudeCredentialsTestOverride:
        DesktopProfileDirectory()+L"\\claude-runtime\\.credentials.json";
    auto raw=ReadTextFileUtf8(credentials);if(raw.empty())throw std::runtime_error("Сначала выполните вход в Claude Code или нажмите «Войти через Claude Code».");
    auto parsed=SubJson::parse(raw);auto oauth=parsed.value("claudeAiOauth",SubJson::object());std::string access=oauth.value("accessToken","");if(access.empty())throw std::runtime_error("В Claude Code не найден вход по подписке.");
    SubJson grant={{"access",access},{"refresh",oauth.value("refreshToken","")},{"expires",oauth.value("expiresAt",0LL)},{"label",oauth.value("subscriptionType","Claude Pro/Max")},{"source","Claude Code"},{"type","oauth"}};
    if(grant.value("expires",0LL)<=SubNow())throw std::runtime_error("Вход Claude Code истёк. Войдите в Claude Code повторно.");
    std::lock_guard<std::mutex> guard(g_subscriptionMutex);auto vault=SubReadVault();vault["anthropic"]=grant;vault["disabledLocal"]["anthropic"]=false;SubWriteVault(vault);auto sync=SubSyncOpenCode("anthropic",grant);
    return {{"ok",true},{"connected",true},{"provider","anthropic"},{"label",grant["label"]},{"syncError",sync}};
}
struct SubLoginAttempt {std::string state,verifier,status="off",error;long long expires=0;unsigned long long serial=0;};
static SubLoginAttempt g_subLogin;
static DesktopProfileScope g_openLoginOwner,g_claudeLoginOwner;
static bool g_claudeLoginBusy=false;
static SubJson SubLoginStatus() {std::lock_guard<std::mutex> guard(g_loginMutex);if(!SubOwnerActive(g_openLoginOwner))return {{"ok",true},{"status","off"},{"error",""},{"expires",0}};return {{"ok",true},{"status",g_subLogin.status},{"error",g_subLogin.error},{"expires",g_subLogin.expires}};}
static SubJson SubFinishCode(const std::string& query,unsigned long long serial) {
    std::string verifier;
    {std::lock_guard<std::mutex> guard(g_loginMutex);if(!SubOwnerActive(g_openLoginOwner)||g_subLogin.serial!=serial||g_subLogin.status!="waiting"||g_subLogin.expires<SubNow())throw std::runtime_error("Вход истёк или уже завершён.");
        if(QueryParam(query,"state")!=g_subLogin.state)throw std::runtime_error("Некорректный state. Откройте вход из Dictator заново.");
        if(!QueryParam(query,"error").empty()) {g_subLogin.status="error";g_subLogin.error="Вход отклонён в браузере.";throw std::runtime_error(g_subLogin.error);}
        if(QueryParam(query,"code").empty())throw std::runtime_error("Не получен код авторизации.");verifier=g_subLogin.verifier;g_subLogin.status="exchanging";}
    try {std::string response;int status=SubHttp("https://auth.openai.com/oauth/token","POST","Content-Type: application/x-www-form-urlencoded\r\n","grant_type=authorization_code&client_id="+UrlEncode(SUB_OPENAI_CLIENT)+"&code="+UrlEncode(QueryParam(query,"code"))+"&redirect_uri="+UrlEncode(SubRedirectUri())+"&code_verifier="+UrlEncode(verifier),response);
        if(status<200||status>=300)throw std::runtime_error(SubSafeError(status));auto payload=SubJson::parse(response,nullptr,false);if(!payload.is_object())throw std::runtime_error("OpenAI вернул некорректный ответ авторизации.");auto grant=SubOpenAIGrant(payload);
        {std::lock_guard<std::mutex> login(g_loginMutex);if(!SubOwnerActive(g_openLoginOwner)||g_subLogin.serial!=serial||g_subLogin.status!="exchanging")throw std::runtime_error("Вход отменён.");
            std::lock_guard<std::mutex> guard(g_subscriptionMutex);auto vault=SubReadVault();vault["openai"]=grant;vault["disabledLocal"]["openai"]=false;SubWriteVault(vault);g_subLogin.status="connected";g_subLogin.verifier.clear();}
        auto sync=SubSyncOpenCode("openai",grant);return {{"ok",true},{"connected",true},{"syncError",sync}};
    }catch(const std::exception& e){std::lock_guard<std::mutex> guard(g_loginMutex);if(g_subLogin.serial==serial){g_subLogin.status="error";g_subLogin.error=e.what();g_subLogin.verifier.clear();}throw;}
}
static SubJson SubStartOpenAI() {
    std::lock_guard<std::mutex> guard(g_loginMutex);
    if((g_subLogin.status=="waiting"||g_subLogin.status=="exchanging")&&g_subLogin.expires>SubNow())throw std::runtime_error("Вход уже открыт. Завершите или отмените его.");
    SOCKET socket4=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);BOOL exclusive=TRUE;setsockopt(socket4,SOL_SOCKET,SO_EXCLUSIVEADDRUSE,reinterpret_cast<const char*>(&exclusive),sizeof(exclusive));
    sockaddr_in address{};address.sin_family=AF_INET;address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);address.sin_port=htons(static_cast<u_short>(g_subscriptionCallbackPort));
    if(socket4==INVALID_SOCKET||bind(socket4,reinterpret_cast<sockaddr*>(&address),sizeof(address))==SOCKET_ERROR||listen(socket4,4)==SOCKET_ERROR){if(socket4!=INVALID_SOCKET)closesocket(socket4);throw std::runtime_error("Порт 1455 занят. Завершите другой вход в ChatGPT и повторите попытку.");}
    SOCKET socket6=socket(AF_INET6,SOCK_STREAM,IPPROTO_TCP);
    if(socket6!=INVALID_SOCKET){DWORD onlyV6=1;setsockopt(socket6,IPPROTO_IPV6,IPV6_V6ONLY,reinterpret_cast<const char*>(&onlyV6),sizeof(onlyV6));setsockopt(socket6,SOL_SOCKET,SO_EXCLUSIVEADDRUSE,reinterpret_cast<const char*>(&exclusive),sizeof(exclusive));sockaddr_in6 address6{};address6.sin6_family=AF_INET6;address6.sin6_addr=in6addr_loopback;address6.sin6_port=htons(static_cast<u_short>(g_subscriptionCallbackPort));
        if(bind(socket6,reinterpret_cast<sockaddr*>(&address6),sizeof(address6))==SOCKET_ERROR){auto error=WSAGetLastError();closesocket(socket6);socket6=INVALID_SOCKET;if(error==WSAEADDRINUSE){closesocket(socket4);throw std::runtime_error("Порт 1455 занят другим входом на IPv6 localhost.");}}
        else if(listen(socket6,4)==SOCKET_ERROR){closesocket(socket6);socket6=INVALID_SOCKET;}
    }
    g_openLoginOwner=RequestDesktopProfile();
    auto serial=++g_subLogin.serial;g_subLogin.state=RandomHex(32);g_subLogin.verifier=RandomHex(32);g_subLogin.expires=SubNow()+600000;g_subLogin.status="waiting";g_subLogin.error.clear();
    std::string url="https://auth.openai.com/oauth/authorize?response_type=code&client_id="+UrlEncode(SUB_OPENAI_CLIENT)+"&redirect_uri="+UrlEncode(SubRedirectUri())+"&scope="+UrlEncode("openid profile email offline_access api.connectors.read api.connectors.invoke")+"&code_challenge="+UrlEncode(Base64UrlEncode(Sha256Raw(g_subLogin.verifier)))+"&code_challenge_method=S256&state="+UrlEncode(g_subLogin.state)+"&id_token_add_organizations=true&codex_cli_simplified_flow=true&originator=dictator";
    std::thread([socket4,socket6,serial,owner=g_openLoginOwner](){
        DesktopProfileBinding binding(owner);
        for(;;) {
            {std::lock_guard<std::mutex> guard(g_loginMutex);if(!SubOwnerActive(g_openLoginOwner)||g_subLogin.serial!=serial||g_subLogin.status!="waiting"||g_subLogin.expires<SubNow()){if(g_subLogin.serial==serial&&g_subLogin.status=="waiting"){g_subLogin.status="error";g_subLogin.error="Время ожидания входа истекло.";}break;}}
            fd_set set;FD_ZERO(&set);FD_SET(socket4,&set);if(socket6!=INVALID_SOCKET)FD_SET(socket6,&set);timeval time{0,200000};if(select(0,&set,nullptr,nullptr,&time)<=0)continue;SOCKET client=accept(FD_ISSET(socket4,&set)?socket4:socket6,nullptr,nullptr);if(client==INVALID_SOCKET)continue;
            DWORD timeout=3000;setsockopt(client,SOL_SOCKET,SO_RCVTIMEO,reinterpret_cast<const char*>(&timeout),sizeof(timeout));std::string raw;char bytes[4096];while(raw.find("\r\n\r\n")==std::string::npos&&raw.size()<16384){int n=recv(client,bytes,sizeof(bytes),0);if(n<=0)break;raw.append(bytes,n);}
            std::istringstream first(raw.substr(0,raw.find("\r\n")));std::string method,path;first>>method>>path;bool success=false;std::string error;int status=400;
            if(method=="GET"&&path.rfind("/auth/callback?",0)==0){try{SubFinishCode(path.substr(path.find('?')+1),serial);success=true;status=200;}catch(const std::exception& e){error=e.what();}}
            else {error="Неизвестный callback";status=404;}
            auto message=success?"Вход выполнен, вкладку можно закрыть":error;
            std::string page="<!doctype html><meta charset=utf-8><title>Dictator</title><body style='background:#111;color:#eee;font:18px system-ui;padding:64px'><h1>Dictator</h1><p>"+HtmlEscape(message)+"</p></body>";
            SendHttpResponse(client,status==200?"200 OK":status==404?"404 Not Found":"400 Bad Request","text/html; charset=utf-8",page);closesocket(client);
        }closesocket(socket4);if(socket6!=INVALID_SOCKET)closesocket(socket6);
    }).detach();return {{"ok",true},{"url",url},{"provider","openai"},{"callbackPort",g_subscriptionCallbackPort},{"status","waiting"}};
}
static SubJson SubStatus() {
    auto login=SubLoginStatus();std::lock_guard<std::mutex> guard(g_subscriptionMutex);SubJson result={{"ok",true},{"providers",SubJson::object()}};auto vault=SubReadVault();
    for(auto provider:{"openai","anthropic"}) {
        SubJson status={{"connected",false},{"status","off"}};
        if(vault.contains(provider)){auto g=vault[provider];std::string error;if(g.value("expires",0LL)<=SubNow()+90000){try{g=SubRefresh(vault,provider);}catch(const std::exception& e){error=e.what();}}bool fresh=error.empty()&&g.value("expires",0LL)>SubNow();status={{"connected",fresh},{"status",fresh?"connected":"expired"},{"label",g.value("label",provider)},{"expires",g.value("expires",0LL)},{"source",g.value("source","")},{"error",error}};}
        if(!status.value("connected",false)&&SubLocalAllowed(vault,provider)) {
            const auto local=SubLocalGrant(provider);
            if(local.value("expires",0LL)>SubNow())status={{"connected",true},{"status","connected"},{"label",local["label"]},{"expires",local["expires"]},{"source",local["source"]}};
        }
        if(std::string(provider)=="anthropic")status["cliInstalled"]=!SubClaudeExe().empty();result["providers"][provider]=status;
    }result["login"]=login;return result;
}
static std::wstring SubQuote(const std::wstring& value) {
    std::wstring out=L"\"";size_t slashes=0;for(auto c:value){if(c==L'\\'){++slashes;continue;}if(c==L'"'){out.append(slashes*2+1,L'\\');out+=c;}else{out.append(slashes,L'\\');out+=c;}slashes=0;}out.append(slashes*2,L'\\');return out+L"\"";
}
static HANDLE g_claudeLoginInput=nullptr;
static SubJson g_claudeLoginState={{"status","off"}};
static SubJson SubRunClaude(const std::vector<std::wstring>& args,const std::string& input,const std::map<std::wstring,std::wstring>& overrides,bool login=false,const std::wstring& executable=L"",bool install=false,std::atomic<bool>* cancellation=nullptr,bool catalog=false,DWORD timeoutMs=0) {
    auto exe=executable.empty()?SubClaudeExe():executable;if(exe.empty())throw std::runtime_error("Claude Code не установлен. Установите официальный Claude Code и повторите вход.");
    SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES),nullptr,TRUE};HANDLE outRead=nullptr,outWrite=nullptr,inRead=nullptr,inWrite=nullptr;
    if(!CreatePipe(&outRead,&outWrite,&security,0)||!CreatePipe(&inRead,&inWrite,&security,0))throw std::runtime_error("Cannot create Claude process pipes");
    SetHandleInformation(outRead,HANDLE_FLAG_INHERIT,0);SetHandleInformation(inWrite,HANDLE_FLAG_INHERIT,0);
    std::map<std::wstring,std::wstring> environment;auto block=GetEnvironmentStringsW();
    for(auto line=block;line&&*line;line+=wcslen(line)+1){std::wstring entry=line;auto equal=entry.find('=',entry[0]==L'='?1:0);if(equal!=std::wstring::npos)environment[entry.substr(0,equal)]=entry.substr(equal+1);}if(block)FreeEnvironmentStringsW(block);
    for(const auto* name:{L"ANTHROPIC_PROFILE",L"ANTHROPIC_FEDERATION_RULE_ID",L"ANTHROPIC_ORGANIZATION_ID",L"CLAUDE_CODE_USE_BEDROCK",L"CLAUDE_CODE_USE_VERTEX",L"CLAUDE_CODE_USE_FOUNDRY",L"ANTHROPIC_BASE_URL"})for(auto it=environment.begin();it!=environment.end();){if(_wcsicmp(it->first.c_str(),name)==0)it=environment.erase(it);else++it;}
    for(const auto& item:overrides){for(auto it=environment.begin();it!=environment.end();){if(_wcsicmp(it->first.c_str(),item.first.c_str())==0)it=environment.erase(it);else++it;}if(!item.second.empty())environment[item.first]=item.second;}
    if(login){
        for(auto it=environment.begin();it!=environment.end();)
            if(!_wcsicmp(it->first.c_str(),L"CLAUDE_CONFIG_DIR"))it=environment.erase(it);else ++it;
        environment[L"CLAUDE_CONFIG_DIR"]=DesktopProfileDirectory()+L"\\claude-runtime";
    }
    std::wstring envBlock;for(const auto& pair:environment){envBlock+=pair.first+L"="+pair.second;envBlock.push_back(0);}envBlock.push_back(0);
    std::wstring command=SubQuote(exe);for(const auto& arg:args)command+=L" "+SubQuote(arg);std::vector<wchar_t> commandLine(command.begin(),command.end());commandLine.push_back(0);
    STARTUPINFOW start{};start.cb=sizeof(start);start.dwFlags=STARTF_USESTDHANDLES|STARTF_USESHOWWINDOW;start.wShowWindow=SW_HIDE;start.hStdInput=inRead;start.hStdOutput=outWrite;start.hStdError=outWrite;PROCESS_INFORMATION process{};
    auto cwd=DesktopProfileDirectory()+L"\\claude-runtime";fs::create_directories(cwd);SubPrivatePath(cwd);
    bool created=CreateProcessW(exe.c_str(),commandLine.data(),nullptr,nullptr,TRUE,CREATE_NO_WINDOW|CREATE_UNICODE_ENVIRONMENT,envBlock.data(),cwd.c_str(),&start,&process)!=FALSE;
    SecureZeroMemory(envBlock.data(),envBlock.size()*sizeof(wchar_t));CloseHandle(inRead);CloseHandle(outWrite);
    if(!created){CloseHandle(outRead);CloseHandle(inWrite);throw std::runtime_error("Не удалось запустить Claude Code.");}
    HANDLE job=CreateJobObjectW(nullptr,nullptr);if(job){JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};limits.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;SetInformationJobObject(job,JobObjectExtendedLimitInformation,&limits,sizeof(limits));AssignProcessToJobObject(job,process.hProcess);}
    std::thread inputWriter;
    if(login){std::lock_guard<std::mutex> guard(g_loginMutex);g_claudeLoginInput=inWrite;}else {inputWriter=std::thread([inWrite,&input](){size_t offset=0;while(offset<input.size()){DWORD written=0;if(!WriteFile(inWrite,input.data()+offset,static_cast<DWORD>(std::min<size_t>(16384,input.size()-offset)),&written,nullptr)||!written)break;offset+=written;}CloseHandle(inWrite);});inWrite=nullptr;}
    std::string output;auto began=GetTickCount64();bool timeout=false;
    for(;;){DWORD available=0;while(PeekNamedPipe(outRead,nullptr,0,nullptr,&available,nullptr)&&available){char buffer[4096];DWORD read=0;if(!ReadFile(outRead,buffer,std::min<DWORD>(sizeof(buffer),available),&read,nullptr)||!read)break;if(output.size()<4*1024*1024)output.append(buffer,read);}
        if(WaitForSingleObject(process.hProcess,50)==WAIT_OBJECT_0){if(!PeekNamedPipe(outRead,nullptr,0,nullptr,&available,nullptr)||!available)break;}
        if(install){std::lock_guard<std::mutex> guard(g_loginMutex);g_claudeLoginState["log"]=output.substr(output.size()>8000?output.size()-8000:0);if(g_claudeLoginState.value("status","")=="cancelled"){TerminateProcess(process.hProcess,125);break;}}
        if(login){std::lock_guard<std::mutex> guard(g_loginMutex);if(g_claudeLoginState.value("status","")=="cancelled"){TerminateProcess(process.hProcess,125);break;}std::smatch match;if(std::regex_search(output,match,std::regex(R"(https://(?:claude\.ai|console\.anthropic\.com|platform\.claude\.com)/[^\s\x1b]+)")))g_claudeLoginState["url"]=match[0].str();}
        if(!SubOwnerActive(RequestDesktopProfile())||(cancellation&&cancellation->load())){TerminateProcess(process.hProcess,125);break;}
        if(catalog&&output.find("\"request_id\":\"dictator-catalog\"")!=std::string::npos){auto p=output.find_last_of('\n');if(p!=std::string::npos){TerminateProcess(process.hProcess,0);break;}}
        if(GetTickCount64()-began>(timeoutMs?timeoutMs:(catalog?10000:600000))){timeout=true;TerminateProcess(process.hProcess,124);break;}
    }
    if(inputWriter.joinable())inputWriter.join();
    DWORD code=1;GetExitCodeProcess(process.hProcess,&code);if(login){std::lock_guard<std::mutex> guard(g_loginMutex);g_claudeLoginInput=nullptr;}if(inWrite)CloseHandle(inWrite);CloseHandle(outRead);CloseHandle(process.hThread);CloseHandle(process.hProcess);if(job)CloseHandle(job);
    return {{"ok",code==0&&!timeout},{"exitCode",code},{"output",output},{"timedOut",timeout}};
}
// Injectable installer seam is native-only; production always downloads the official script.
static std::function<void()> g_claudeInstallerTest;
static void SubEnsureClaude() {
    if(!SubClaudeExe().empty())return;
    {std::lock_guard<std::mutex> guard(g_loginMutex);g_claudeLoginState={{"status","installing"},{"message","Скачиваю официальный установщик Claude Code…"},{"log","Источник: https://claude.ai/install.ps1"}};}
    if(g_claudeInstallerTest){g_claudeInstallerTest();return;}
    std::string script;int status=SubHttp("https://claude.ai/install.ps1","GET","","",script);
    if(status!=200||script.empty()||script.size()>1024*1024||script.find("<html")!=std::string::npos)throw std::runtime_error("Не удалось скачать официальный установщик Claude Code. Проверьте сеть и повторите вход.");
    {std::lock_guard<std::mutex> guard(g_loginMutex);if(g_claudeLoginState.value("status","")=="cancelled")throw std::runtime_error("Установка отменена.");g_claudeLoginState["message"]="Устанавливаю Claude Code. Это может занять несколько минут…";}
    auto directory=g_dataDir+L"\\claude-installer";fs::create_directories(directory);SubPrivatePath(directory);
    auto path=directory+L"\\install.ps1";WriteTextFileUtf8Atomic(path,script);SubPrivatePath(path);
    wchar_t system[MAX_PATH];GetSystemDirectoryW(system,MAX_PATH);
    SubJson result;
    try {result=SubRunClaude({L"-NoLogo",L"-NoProfile",L"-NonInteractive",L"-ExecutionPolicy",L"Bypass",L"-File",path,L"stable"},"",{},false,std::wstring(system)+L"\\WindowsPowerShell\\v1.0\\powershell.exe",true);}
    catch(...){DeleteFileW(path.c_str());throw;}DeleteFileW(path.c_str());
    if(!result.value("ok",false)||SubClaudeExe().empty())throw std::runtime_error("Установка Claude Code не завершена. См. журнал установки в этом окне; повторите вход после устранения ошибки.");
    auto version=SubRunClaude({L"--version"},"",{});
    if(!version.value("ok",false))throw std::runtime_error("Claude Code установлен, но проверка запуска не прошла.");
}
static SubJson SubStartClaude() {
    {std::lock_guard<std::mutex> guard(g_loginMutex);if(g_claudeLoginBusy)throw std::runtime_error("Вход или установка Claude уже выполняется.");g_claudeLoginOwner=RequestDesktopProfile();g_claudeLoginBusy=true;g_claudeLoginState={{"status","waiting"},{"message","Проверяю Claude Code…"}};}
    std::thread([owner=RequestDesktopProfile()](){
        DesktopProfileBinding binding(owner);
        struct Finish { ~Finish(){std::lock_guard<std::mutex> guard(g_loginMutex);g_claudeLoginBusy=false;} } finish;
        try{
        SubEnsureClaude();
        {std::lock_guard<std::mutex> guard(g_loginMutex);if(g_claudeLoginState.value("status","")=="cancelled")return;g_claudeLoginState["status"]="waiting";g_claudeLoginState["message"]="Ожидаю вход на официальном сайте Claude…";}
        auto result=SubRunClaude({L"auth",L"login"},"",{{L"ANTHROPIC_API_KEY",L""},{L"ANTHROPIC_AUTH_TOKEN",L""},{L"CLAUDE_CODE_OAUTH_TOKEN",L""},{L"CLAUDECODE",L""}},true);
        if(!result.value("ok",false))throw std::runtime_error(result.value("timedOut",false)?"Время ожидания входа Claude истекло.":"Вход Claude Code не завершён. Повторите вход или импортируйте текущий вход.");
        if(!SubOwnerActive(owner))throw std::runtime_error("Profile changed");
        SubImportClaude();std::lock_guard<std::mutex> guard(g_loginMutex);g_claudeLoginState={{"status","connected"}};
    }catch(const std::exception& e){std::lock_guard<std::mutex> guard(g_loginMutex);if(g_claudeLoginState.value("status","")!="cancelled"){g_claudeLoginState["status"]="error";g_claudeLoginState["error"]=e.what();}}}).detach();return {{"ok",true},{"status","waiting"},{"provider","anthropic"}};
}
static std::string SubUuid(){auto id=RandomHex(16);id[12]='4';id[16]='8';return id.substr(0,8)+"-"+id.substr(8,4)+"-"+id.substr(12,4)+"-"+id.substr(16,4)+"-"+id.substr(20);}
static bool SubImageDataUrl(const std::string& url,std::string& mime,std::string& data) {
    if(url.rfind("data:",0)!=0)return false;
    auto comma=url.find(',');if(comma==std::string::npos||comma<=5)return false;
    auto header=url.substr(5,comma-5);auto semi=header.find(';');
    mime=semi==std::string::npos?header:header.substr(0,semi);
    if(mime!="image/png"&&mime!="image/jpeg"&&mime!="image/webp"&&mime!="image/gif")return false;
    if(semi!=std::string::npos&&header.substr(semi+1)!="base64")return false;
    data=url.substr(comma+1);return !data.empty();
}
static SubJson SubClaudeReply(const SubJson& parsed) {
    const auto usage=parsed.value("usage",SubJson::object());
    const auto input=usage.value("input_tokens",0LL)+usage.value("cache_read_input_tokens",0LL)+usage.value("cache_creation_input_tokens",0LL);
    const auto output=usage.value("output_tokens",0LL);
    SubJson counts={{"promptTokens",input},{"completionTokens",output},{"totalTokens",input+output},
        {"estimated",!usage.contains("input_tokens") || !usage.contains("output_tokens")}};
    if(usage.contains("cache_read_input_tokens"))counts["cachedTokens"]=usage["cache_read_input_tokens"];
    return {{"ok",true},{"text",parsed.value("result","")},{"usage",counts}};
}
// Effort is a value, never arbitrary command-line input.
static std::string SubReasoningEffort(const SubJson& args,bool claude=false) {
    auto effort=args.value("reasoning","");
    if(effort=="extra")effort="xhigh";
    if(effort=="low"||effort=="medium"||effort=="high"||effort=="xhigh"||effort=="max")return effort;
    if(!claude&&(effort=="none"||effort=="minimal"))return effort;
    return {};
}
static void SubClaudeEffort(std::vector<std::wstring>& cli,const SubJson& args) {
    auto effort=SubReasoningEffort(args,true);
    if(!effort.empty())cli.insert(cli.end(),{L"--effort",Utf8ToWide(effort)});
}
static SubJson SubRequestClaudeVision(const SubJson& args,const SubJson& grant,const std::wstring& systemPath) {
    SubJson content=SubJson::array();std::string transcript;
    for(const auto& message:args.value("messages",SubJson::array())){
        auto role=message.value("role","user");if(role=="system"||role=="developer")continue;
        if(role!="user"&&role!="assistant")continue;
        auto text=message.value("content","");
        if(!text.empty())transcript+=(transcript.empty()?"":"\n\n")+role+": "+text;
        if(role!="user")continue;
        for(const auto& image:message.value("images",SubJson::array())){
            if(!image.is_string())continue;
            std::string mime,data;if(!SubImageDataUrl(image.get<std::string>(),mime,data))continue;
            content.push_back({{"type","image"},{"source",{{"type","base64"},{"media_type",mime},{"data",data}}}});
        }
    }
    if(content.empty()||transcript.empty())throw std::runtime_error("Claude: не удалось подготовить изображения для запроса.");
    content.insert(content.begin(),{{"type","text"},{"text",transcript}});
    std::string input=SubJson({{"type","user"},{"message",{{"role","user"},{"content",content}}}}).dump()+"\n";
    std::vector<std::wstring> cli={L"--print",L"--input-format",L"stream-json",L"--output-format",L"stream-json",L"--verbose",L"--model",Utf8ToWide(args.value("model","sonnet")),L"--append-system-prompt-file",systemPath,L"--tools",L"",L"--strict-mcp-config",L"--setting-sources",L"",L"--no-session-persistence"};
    SubClaudeEffort(cli,args);
    auto result=SubRunClaude(cli,input,{{L"CLAUDE_CODE_OAUTH_TOKEN",Utf8ToWide(grant.value("access",""))},{L"ANTHROPIC_API_KEY",L""},{L"ANTHROPIC_AUTH_TOKEN",L""},{L"CLAUDE_CONFIG_DIR",DesktopProfileDirectory()+L"\\claude-runtime"},{L"CLAUDECODE",L""}});
    auto output=result.value("output","");SubJson parsed;bool found=false;
    std::istringstream lines(output);std::string line;
    while(std::getline(lines,line)){auto event=SubJson::parse(line,nullptr,false);if(!event.is_object()||event.value("type","")!="result")continue;parsed=event;found=true;}
    if(!result.value("ok",false)||!found||parsed.value("is_error",false))throw std::runtime_error("Claude Code отклонил запрос с изображениями. Проверьте вход, доступность модели и лимит подписки.");
    return SubClaudeReply(parsed);
}
static SubJson SubRequestClaude(const SubJson& args) {
    SubJson grant;{std::lock_guard<std::mutex> guard(g_subscriptionMutex);auto vault=SubReadVault();grant=SubRefresh(vault,"anthropic");}
    auto directory=DesktopProfileDirectory()+L"\\claude-runtime\\requests\\"+Utf8ToWide(RandomHex(16));fs::create_directories(directory);SubPrivatePath(directory);
    struct Cleanup {std::wstring path;~Cleanup(){std::error_code error;fs::remove_all(path,error);}} cleanup{directory};
    auto systemPath=directory+L"\\system.txt",historyPath=directory+L"\\history.jsonl";
    std::string system=args.value("system","");SubJson history=SubJson::array();
    for(const auto& message:args.value("messages",SubJson::array())){auto role=message.value("role","user");if(role=="system"||role=="developer"){system+="\n\n"+message.value("content","");}else if(role=="user"||role=="assistant")history.push_back(message);}
    WriteTextFileUtf8Atomic(systemPath,system);SubPrivatePath(systemPath);
    for(const auto& message:history)if(message.value("role","")=="user"&&message.contains("images")&&message["images"].is_array()&&!message["images"].empty())return SubRequestClaudeVision(args,grant,systemPath);
    if(history.empty()||history.back().value("role","")!="user")throw std::runtime_error("Claude: запрос должен завершаться сообщением пользователя.");
    std::string prompt=history.back().value("content","");history.erase(history.size()-1);
    std::vector<std::wstring> cli={L"--print",L"--output-format",L"json",L"--model",Utf8ToWide(args.value("model","sonnet")),L"--append-system-prompt-file",systemPath,L"--tools",L"",L"--strict-mcp-config",L"--setting-sources",L"",L"--no-session-persistence"};
    if(!history.empty()){
        std::string transcript,parent;auto session=SubUuid();for(const auto& message:history){auto role=message.value("role","user"),uuid=SubUuid();SubJson content={{"role",role},{"content",message.value("content","")}};
            if(role=="assistant"){content["content"]=SubJson::array({{{"type","text"},{"text",message.value("content","")}}});content["type"]="message";content["id"]=uuid;content["model"]=args.value("model","sonnet");content["stop_reason"]="end_turn";content["usage"]={{"input_tokens",0},{"output_tokens",0}};}
            transcript+=SubJson({{"type",role},{"uuid",uuid},{"parentUuid",parent.empty()?SubJson(nullptr):SubJson(parent)},{"sessionId",session},{"isSidechain",false},{"cwd",WideToUtf8(DesktopProfileDirectory()+L"\\claude-runtime")},{"message",content}}).dump()+"\n";parent=uuid;}
        WriteTextFileUtf8Atomic(historyPath,transcript);SubPrivatePath(historyPath);cli.insert(cli.end(),{L"--resume",historyPath,L"--fork-session"});
    }
    SubClaudeEffort(cli,args);
    auto result=SubRunClaude(cli,prompt,{{L"CLAUDE_CODE_OAUTH_TOKEN",Utf8ToWide(grant.value("access",""))},{L"ANTHROPIC_API_KEY",L""},{L"ANTHROPIC_AUTH_TOKEN",L""},{L"CLAUDE_CONFIG_DIR",DesktopProfileDirectory()+L"\\claude-runtime"},{L"CLAUDECODE",L""}});
    auto output=result.value("output","");SubJson parsed;try{parsed=SubJson::parse(output);}catch(...){auto start=output.find('{');if(start!=std::string::npos)parsed=SubJson::parse(output.substr(start),nullptr,false);}
    if(!result.value("ok",false)||!parsed.is_object()||parsed.value("is_error",false))throw std::runtime_error("Claude Code отклонил запрос. Проверьте вход, доступность модели и лимит подписки.");
    return SubClaudeReply(parsed);
}
static std::wstring SubProviderCli(const std::string& provider) {
    const bool gemini=provider=="gemini";
    const auto name=gemini?L"agy.exe":L"grok.exe";
    if(gemini) {
        wchar_t explicitBin[32768]{};
        const auto size=GetEnvironmentVariableW(L"AGY_BIN",explicitBin,32768);
        if(size && size<32768 && fs::path(explicitBin).is_absolute() && FileExistsW(explicitBin))return explicitBin;
    }
    wchar_t found[32768]{};
    wchar_t search[32768]{};
    const auto length=GetEnvironmentVariableW(L"PATH",search,32768);
    const auto size=length && length<32768?SearchPathW(search,name,nullptr,32768,found,nullptr):0;
    if(size>0&&size<32768)return found;
    const auto home=SubLocalHome(gemini?L"GEMINI_HOME":L"GROK_HOME",gemini?L".gemini":L".grok");
    const auto local=SubLocalHome(L"LOCALAPPDATA",L"AppData/Local");
    const auto profile=SubLocalHome(L"USERPROFILE",L".");
    if(gemini) {
        const auto standard=fs::path(local)/L"agy"/L"bin"/name;
        if(standard.is_absolute()&&FileExistsW(standard.wstring()))return standard.wstring();
    }
    for(const auto& binary:{fs::path(home)/L"bin"/name,
        fs::path(profile)/(gemini?L".gemini":L".grok")/L"bin"/name,
        fs::path(profile)/L".local"/L"bin"/name,
        fs::path(local)/L"Programs"/(gemini?L"antigravity":L"grok")/L"bin"/name}) {
        if(binary.is_absolute()&&FileExistsW(binary.wstring()))return binary.wstring();
    }
    return L"";
}

static bool SubOpenBrowser(const std::string& url) {
    const auto wide=Utf8ToWide(url);
    URL_COMPONENTS parts{};
    parts.dwStructSize=sizeof(parts);
    parts.dwSchemeLength=parts.dwHostNameLength=parts.dwUserNameLength=parts.dwPasswordLength=DWORD(-1);
    if(!WinHttpCrackUrl(wide.c_str(),0,0,&parts)||parts.nScheme!=INTERNET_SCHEME_HTTPS||
       parts.nPort!=443||parts.dwUserNameLength||parts.dwPasswordLength)return false;
    const std::wstring host(parts.lpszHostName,parts.dwHostNameLength);
    for(const auto* allowed:{L"auth.openai.com",L"claude.ai",L"console.anthropic.com",L"platform.claude.com",L"accounts.google.com",L"antigravity.google",L"accounts.x.ai",L"grok.com",L"x.ai",L"x.com"}){
        if(_wcsicmp(host.c_str(),allowed)==0)
            return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr,L"open",wide.c_str(),nullptr,nullptr,SW_SHOWNORMAL))>32;
    }
    return false;
}

static SubJson SubCliStatus(const std::string& provider) {
    const auto exe=SubProviderCli(provider);
    if(exe.empty())return {{"ok",true},{"installed",false},{"connected",false}};
    const bool gemini=provider=="gemini";
    const auto args=gemini?std::vector<std::wstring>{L"login",L"--status"}:
        std::vector<std::wstring>{L"--no-auto-update",L"models"};
    const auto result=SubRunClaude(args,"",{{L"GEMINI_API_KEY",L""},{L"GOOGLE_API_KEY",L""},{L"XAI_API_KEY",L""}},
        false,exe,false,nullptr,false,8000);
    const auto output=result.value("output","");
    bool connected=result.value("ok",false);
    if(!gemini){
        connected=result.value("ok",false)&&std::regex_search(output,std::regex(R"(grok-4\.[67])"))&&
            !std::regex_search(output,std::regex(R"(not (?:logged|signed) in|authentication required|grok login (?:first|to continue))",std::regex::icase));
    }
    return {{"ok",true},{"installed",true},{"connected",connected}};
}

static void SubInstallAgy() {
    static std::mutex installer;
    std::lock_guard<std::mutex> guard(installer);
    if(!SubProviderCli("gemini").empty())return;
    // Use Google's Windows release manifest. Stage in the target directory and
    // verify the complete payload before making it available to the launcher.
    const std::wstring script=LR"ps(
$ErrorActionPreference='Stop'
$arch=if ($env:PROCESSOR_ARCHITECTURE -eq 'ARM64') {'arm64'} else {'amd64'}
$manifest=Invoke-RestMethod -Uri ('https://antigravity-cli-auto-updater-974169037036.us-central1.run.app/manifests/windows_'+$arch+'.json') -TimeoutSec 30
$url=[uri]$manifest.url
if($url.Scheme -ne 'https' -or $url.Host -ne 'storage.googleapis.com' -or $manifest.sha512 -notmatch '^[a-f0-9]{128}$'){throw 'Invalid release manifest'}
$dir=Join-Path $env:LOCALAPPDATA 'agy\bin'
[IO.Directory]::CreateDirectory($dir) | Out-Null
$file=Join-Path $dir ([IO.Path]::GetRandomFileName())
try {
    $ProgressPreference='SilentlyContinue'
    Invoke-WebRequest -UseBasicParsing -Uri $url -OutFile $file -TimeoutSec 480
    if((Get-FileHash -LiteralPath $file -Algorithm SHA512).Hash -ne $manifest.sha512){throw 'Checksum mismatch'}
    [IO.File]::Move($file,(Join-Path $dir 'agy.exe'))
} finally {
    if(Test-Path -LiteralPath $file){Remove-Item -LiteralPath $file -Force}
}
)ps";
    wchar_t system[MAX_PATH]{};
    GetSystemDirectoryW(system,MAX_PATH);
    const auto result=SubRunClaude({L"-NoLogo",L"-NoProfile",L"-NonInteractive",L"-Command",script},"",{},
        false,std::wstring(system)+L"\\WindowsPowerShell\\v1.0\\powershell.exe");
    if(!result.value("ok",false)||SubProviderCli("gemini").empty())
        throw std::runtime_error("Не удалось установить Antigravity CLI. Проверьте сеть и свободное место на диске.");
}

static SubJson SubCliLogin(const std::string& provider) {
    if(!SubWindowsSessionAllowed())return {{"ok",false},{"error","Shared Windows session unavailable"}};
    const auto cli=SubProviderCli(provider);
    if(provider=="gemini" && cli.empty())return {{"ok",true},{"cli",false},{"needsInstall",true}};
    if(!cli.empty()){
        const auto started=ShellExecuteW(nullptr,L"open",cli.c_str(),L"login",nullptr,SW_SHOWNORMAL);
        if(reinterpret_cast<INT_PTR>(started)>32)return {{"ok",true},{"cli",true}};
    }
    if(provider=="gemini")return {{"ok",false},{"error","Не удалось запустить вход Google через Antigravity CLI."}};
    return {{"ok",SubOpenBrowser("https://grok.com/")},{"cli",false}};
}

static SubJson SubAntigravityQuota() {
    const auto exe=SubProviderCli("gemini");
    if(exe.empty())return {{"ok",true},{"groups",SubJson::array()}};
    const auto result=SubRunClaude({L"usage",L"--json"},"",{{L"GEMINI_API_KEY",L""},{L"GOOGLE_API_KEY",L""}},
        false,exe,false,nullptr,false,8000);
    auto output=result.value("output","");
    const auto first=output.find('{'),last=output.rfind('}');
    SubJson groups=SubJson::array();
    if(result.value("ok",false)&&first!=std::string::npos&&last!=std::string::npos&&last>=first){
        const auto data=SubJson::parse(output.substr(first,last-first+1),nullptr,false);
        const auto command=data.is_object()?data.value("command",SubJson::object()):SubJson::object();
        const auto usage=command.is_object()?command.value("data",SubJson::object()):SubJson::object();
        if(usage.is_object())for(const auto& group:usage.value("groups",SubJson::array())){
            if(!group.is_object())continue;
            SubJson buckets=SubJson::array();
            for(const auto& bucket:group.value("buckets",SubJson::array())){
                if(!bucket.is_object())continue;
                SubJson safe=SubJson::object();
                for(const auto* name:{"id","name","window","reset_time","remaining_fraction"}){
                    const auto field=bucket.find(name);
                    if(field!=bucket.end()&&(field->is_string()||field->is_number()))safe[name]=*field;
                }
                if(!safe.empty())buckets.push_back(std::move(safe));
            }
            if(!buckets.empty())groups.push_back({{"name",group.value("name","")},{"buckets",std::move(buckets)}});
        }
    }
    return {{"ok",true},{"groups",std::move(groups)}};
}

static SubJson SubGrokRequest(const SubJson& args) {
    const auto exe=SubProviderCli("xai");
    if(exe.empty())throw std::runtime_error("Установите и подключите Grok Build CLI.");
    const auto model=args.value("model","grok-4.7");
    if(model!="grok-4.7"&&model!="grok-4.6")throw std::runtime_error("Эта модель недоступна через Grok Build CLI.");
    std::string prompt=args.value("prompt","");
    if(prompt.empty()||prompt.size()>24000)throw std::runtime_error("Запрос к Grok CLI должен содержать от 1 до 24 000 байт.");
    const auto result=SubRunClaude({L"--no-auto-update",L"--model",Utf8ToWide(model),
        L"--output-format",L"json",L"--permission-mode",L"dontAsk",L"--sandbox",L"read-only",
        L"--tools",L"",L"--disable-web-search",L"--no-subagents",L"--no-memory",L"-p",Utf8ToWide(prompt)},
        "",{{L"XAI_API_KEY",L""}},false,exe,false,nullptr,false,120000);
    if(!result.value("ok",false))throw std::runtime_error("Grok Build CLI не завершил запрос. Проверьте вход и доступность модели.");
    const auto output=result.value("output","");
    const auto first=output.find('{'),last=output.rfind('}');
    if(first==std::string::npos||last==std::string::npos||last<first)throw std::runtime_error("Grok Build CLI не вернул JSON.");
    const auto data=SubJson::parse(output.substr(first,last-first+1),nullptr,false);
    if(!data.is_object()||data.value("is_error",false)||data.contains("error"))throw std::runtime_error("Grok Build CLI вернул ошибку.");
    std::string text;
    for(const auto* field:{"result","text","response","message"}) {
        const auto item=data.find(field);
        if(item!=data.end()&&item->is_string()) {text=item->get<std::string>();break;}
    }
    if(text.empty())throw std::runtime_error("Grok Build CLI не вернул ответ.");
    return {{"ok",true},{"text",text}};
}

static SubJson SubModels(const std::string& provider);
static SubJson SubRequestOpenAI(const SubJson& args);
static SubJson SubEndpoint(const std::string& action,const std::string& body,const std::string& query) {
    try {
        if(!SubOwnerActive(RequestDesktopProfile()))throw std::runtime_error("Profile changed");
        if(!SubWindowsSessionAllowed()) {
            if(action=="cli-status")return {{"ok",true},{"installed",false},{"connected",false}};
            if(action=="cli-login"||action=="grok-request"||action=="antigravity-quota"||action=="install-agy")
                throw std::runtime_error("Общая сессия Windows недоступна в профиле. Подключите API в настройках.");
        }
        auto args=body.empty()?SubJson::object():SubJson::parse(body);auto provider=args.value("provider",QueryParam(query,"provider"));
        if(action=="status"){auto status=SubStatus();std::lock_guard<std::mutex> guard(g_loginMutex);status["claudeLogin"]=SubOwnerActive(g_claudeLoginOwner)?g_claudeLoginState:SubJson({{"status","off"}});return status;}
        if(action=="browser"){
            if(!SubOpenBrowser(args.value("url","")))throw std::runtime_error("Не удалось открыть страницу входа в браузере.");
            return {{"ok",true}};
        }
        if(action=="grok-request")return SubGrokRequest(args);
        if(action=="antigravity-quota")return SubAntigravityQuota();
        if(action=="install-agy"){
            SubInstallAgy();
            return {{"ok",true}};
        }
        if(action=="cli-status"||action=="cli-login"){
            if(provider!="gemini"&&provider!="xai")throw std::runtime_error("Unknown CLI provider");
            return action=="cli-status"?SubCliStatus(provider):SubCliLogin(provider);
        }
        if(action=="start")return provider=="openai"?SubStartOpenAI():provider=="anthropic"?SubStartClaude():SubJson({{"ok",false},{"error","Unknown subscription provider"}});
        if(action=="import-claude")return SubImportClaude();
        if(action=="claude-code"){std::lock_guard<std::mutex> guard(g_loginMutex);auto code=args.value("code","");if(!SubOwnerActive(g_claudeLoginOwner)||!g_claudeLoginInput||code.empty())throw std::runtime_error("Нет активного входа Claude.");code+="\n";DWORD written=0;if(!WriteFile(g_claudeLoginInput,code.data(),static_cast<DWORD>(code.size()),&written,nullptr))throw std::runtime_error("Не удалось передать код Claude Code.");return {{"ok",true}};}
        if(action=="cancel"){std::lock_guard<std::mutex> guard(g_loginMutex);if(!SubOwnerActive(provider=="openai"?g_openLoginOwner:g_claudeLoginOwner))throw std::runtime_error("No active login");if(provider=="openai"){g_subLogin.status="cancelled";++g_subLogin.serial;g_subLogin.verifier.clear();}else g_claudeLoginState={{"status","cancelled"}};return {{"ok",true}};}
        if(action=="disconnect"){std::lock_guard<std::mutex> guard(g_subscriptionMutex);auto vault=SubReadVault();vault.erase(provider);vault["disabledLocal"][provider]=true;SubWriteVault(vault);auto error=SubSyncOpenCode(provider,SubJson::object(),true);return {{"ok",true},{"syncError",error}};}
        if(action=="models")return SubModels(provider);
        if(action=="sync"){std::lock_guard<std::mutex> guard(g_subscriptionMutex);auto vault=SubReadVault();SubJson errors=SubJson::array();for(auto p:{"openai","anthropic"})if(vault.contains(p)){auto error=SubSyncOpenCode(p,vault[p]);if(!error.empty())errors.push_back(error);}return {{"ok",true},{"errors",errors}};}
        if(action=="request")return provider=="openai"?SubRequestOpenAI(args):provider=="anthropic"?SubRequestClaude(args):SubJson({{"ok",false},{"error","Unknown subscription provider"}});
        throw std::runtime_error("Unknown subscription action");
    }catch(const std::exception& e){return {{"ok",false},{"error",e.what()}};}
}
static std::string SubModelId(std::string id){for(auto prefix:{"openai/","chatgpt/"})if(id.rfind(prefix,0)==0)id=id.substr(strlen(prefix));return id;}
static void SubCollectEfforts(const SubJson& item,const std::string& id,SubJson& efforts) {
    if(!item.is_object())return;
    if(item.contains("supportsEffort")&&item["supportsEffort"]==false){efforts[id]=SubJson::array();return;}
    for(const auto key:{"supported_reasoning_levels","supportedReasoningEfforts","supportedEffortLevels","supported_effort_levels"}){
        if(!item.contains(key)||!item[key].is_array())continue;
        SubJson values=SubJson::array();
        for(const auto& option:item[key]){
            std::string level;
            if(option.is_string())level=option.get<std::string>();
            else if(option.is_object())for(const auto field:{"effort","reasoningEffort","reasoning_effort","level"}){
                if(option.contains(field)&&option[field].is_string()){level=option[field].get<std::string>();break;}
            }
            if(!level.empty())values.push_back(level);
        }
        efforts[id]=values;
        return;
    }
}
static SubJson SubParseModels(const SubJson& data,SubJson* efforts=nullptr) {
    SubJson list=data;if(data.is_object()){if(data.contains("models"))list=data["models"];else if(data.contains("data"))return SubParseModels(data["data"],efforts);}
    SubJson models=SubJson::array();std::set<std::string> seen;
    auto add=[&](const SubJson& model,const std::string& key){
        std::string id;if(model.is_string())id=model.get<std::string>();else if(model.is_object()){
            for(auto field:{"slug","id","model"})if(model.contains(field)&&model[field].is_string()){id=model[field].get<std::string>();break;}
            if((model.contains("visibility")&&model["visibility"].is_string()&&(model["visibility"]=="hide"||model["visibility"]=="hidden"))||(model.contains("disabled")&&model["disabled"]==true))return;
        }else return;
        id=SubModelId(id.empty()?key:id);if(id.empty()||id=="codex-auto-review"||!seen.insert(id).second)return;models.push_back(id);
        if(efforts)SubCollectEfforts(model,id,*efforts);
    };
    if(list.is_array())for(const auto& m:list)add(m,"");else if(list.is_object())for(auto it=list.begin();it!=list.end();++it)add(it.value(),it.key());
    return models;
}
static std::wstring RuntimeCodexExe();
static std::string SubCodexCatalogVersion(){
    const auto exe=RuntimeCodexExe();
    if(!exe.empty()){
        auto result=SubRunClaude({L"--version"},"",{},false,exe,false,nullptr,false,5000);
        std::smatch match;
        const auto output=result.value("output","");
        if(result.value("ok",false) && std::regex_search(output,match,std::regex(R"(codex-cli ([0-9]+[.][0-9]+[.][0-9]+))")))
            return match[1].str();
    }
    // Before installation, use the same release metadata as RuntimeInstallCodex.
    std::string response;
    if(SubHttp("https://registry.npmjs.org/@openai/codex/latest","GET","","",response,5000)==200){
        auto metadata=SubJson::parse(response,nullptr,false);
        if(metadata.is_object()){
            const auto version=metadata.value("version","");
            if(std::regex_match(version,std::regex(R"([0-9]+[.][0-9]+[.][0-9]+)")))return version;
        }
    }
    return "0.174.0";
}
static SubJson SubClaudeCatalog(const SubJson& grant){
    auto result=SubRunClaude({L"--print",L"--input-format",L"stream-json",L"--output-format",L"stream-json",L"--verbose",L"--permission-prompt-tool",L"stdio",L"--strict-mcp-config",L"--setting-sources",L"",L"--no-session-persistence"},SubJson({{"type","control_request"},{"request_id","dictator-catalog"},{"request",{{"subtype","initialize"},{"hooks",SubJson::object()}}}}).dump()+"\n",{{L"CLAUDE_CODE_OAUTH_TOKEN",Utf8ToWide(grant.value("access",""))},{L"ANTHROPIC_API_KEY",L""},{L"ANTHROPIC_AUTH_TOKEN",L""},{L"CLAUDECODE",L""},{L"CLAUDE_CONFIG_DIR",DesktopProfileDirectory()+L"\\claude-runtime"}},false,L"",false,nullptr,true);
    std::istringstream lines(result.value("output",""));std::string line;SubJson models=SubJson::array(),names=SubJson::object(),aliases=SubJson::object(),efforts=SubJson::object();std::set<std::string> seen;
    while(std::getline(lines,line)){auto event=SubJson::parse(line,nullptr,false);if(!event.is_object()||event.value("type","")!="control_response")continue;auto data=event.value("response",SubJson::object()).value("response",SubJson::object());for(auto item:data.value("models",SubJson::array())){auto id=item.value("resolvedModel",item.value("value",""));if(id.rfind("claude-",0)!=0)continue;auto description=item.value("description",id);auto dot=description.find(" · ");auto label=dot==std::string::npos?id:description.substr(0,dot);if(seen.insert(id).second)models.push_back(id);names[id]=label;aliases[item.value("value",id)]=id;SubCollectEfforts(item,id,efforts);}}
    if(models.empty())throw std::runtime_error("Claude Code did not return versioned models. Update Claude Code and refresh the catalog.");return {{"ok",true},{"models",models},{"names",names},{"aliases",aliases},{"efforts",efforts},{"source","Claude Code initialize catalog"}};
}
static SubJson SubModels(const std::string& provider) {
    SubJson grant;{std::lock_guard<std::mutex> guard(g_subscriptionMutex);auto vault=SubReadVault();grant=SubRefresh(vault,provider);}
    if(provider=="anthropic")return SubClaudeCatalog(grant);
    auto version=SubCodexCatalogVersion();std::string response;int status=SubHttp("https://chatgpt.com/backend-api/codex/models?client_version="+version,"GET","Authorization: Bearer "+grant.value("access","")+"\r\nChatGPT-Account-Id: "+grant.value("accountId","")+"\r\nUser-Agent: Dictator/0.1 (Codex/"+version+")\r\noriginator: dictator\r\n", "",response);
    if(status<200||status>=300)throw std::runtime_error(SubSafeError(status));SubJson efforts=SubJson::object();auto models=SubParseModels(SubJson::parse(response),&efforts);
    if(models.empty())throw std::runtime_error("ChatGPT не вернул пользовательские модели. Обновите список или повторите вход; служебная codex-auto-review не подходит для чата.");
    return {{"ok",true},{"models",models},{"clientVersion",version},{"efforts",efforts},{"source","ChatGPT subscription catalog"}};
}
static SubJson SubRequestOpenAI(const SubJson& args) {
    SubJson grant;{std::lock_guard<std::mutex> guard(g_subscriptionMutex);auto vault=SubReadVault();grant=SubRefresh(vault,"openai");}
    if(SubModelId(args.value("model",""))=="codex-auto-review")throw std::runtime_error("codex-auto-review — служебная модель. Обновите список и выберите пользовательскую модель ChatGPT.");
    SubJson input=SubJson::array();std::string instructions=args.value("system","");
    for(const auto& message:args.value("messages",SubJson::array())){auto role=message.value("role","user");if(role=="system"||role=="developer"){instructions+="\n"+message.value("content","");continue;}SubJson parts=SubJson::array();auto text=message.value("content","");if(!text.empty()||role=="assistant")parts.push_back({{"type",role=="assistant"?"output_text":"input_text"},{"text",text}});if(role!="assistant")for(const auto& image:message.value("images",SubJson::array())){if(image.is_string()&&!image.get<std::string>().empty())parts.push_back({{"type","input_image"},{"image_url",image.get<std::string>()}});}if(parts.empty())parts.push_back({{"type","input_text"},{"text",""}});input.push_back({{"role",role},{"content",parts}});}
    SubJson body={{"model",SubModelId(args.value("model",""))},{"instructions",instructions.empty()?"You are a helpful assistant.":instructions},{"input",input},{"store",false},{"stream",true}};
    const auto effort=SubReasoningEffort(args);
    if(!effort.empty())body["reasoning"]={{"effort",effort}};
    const std::string requestHeaders="Authorization: Bearer "+grant.value("access","")+"\r\nChatGPT-Account-Id: "+grant.value("accountId","")+"\r\nContent-Type: application/json\r\nAccept: text/event-stream\r\n";
    SubJson responseHeaders=SubJson::object();
    std::string response;int status=SubHttp("https://chatgpt.com/backend-api/codex/responses","POST",requestHeaders,body.dump(),response,120000,&responseHeaders);
    // An explicit choice must not turn into a silent retry at the provider default.
    if(status<200||status>=300)return {{"ok",false},{"error",SubSafeError(status)},{"httpStatus",status},{"headers",responseHeaders}};
    std::string text,summary;SubJson usage=SubJson::object();std::istringstream lines(response);std::string line;
    while(std::getline(lines,line))if(line.rfind("data:",0)==0){try{auto event=SubJson::parse(TrimAscii(line.substr(5)));auto type=event.value("type","");if(type=="response.output_text.delta")text+=event.value("delta","");if(type=="response.reasoning_summary_part.done"){
        auto part=event.value("part",SubJson::object());auto value=part.value("text","");
        if(part.value("type","")=="summary_text"&&!value.empty()&&summary.size()+value.size()+2<=16000){
            if(!summary.empty())summary+="\n\n";
            summary+=value;
        }
    }if(type=="response.completed"||type=="response.done")usage=event.value("response",SubJson::object()).value("usage",SubJson::object());if(type=="error"||type=="response.failed")throw std::runtime_error("ChatGPT завершил запрос с ошибкой. Проверьте подписку и выбранную модель.");}catch(const SubJson::parse_error&){} }
    if(text.empty())return {{"ok",false},{"error","ChatGPT не вернул текст ответа."},{"httpStatus",status},{"headers",responseHeaders}};
    const auto promptCount=usage.value("input_tokens",0LL),outputCount=usage.value("output_tokens",0LL);
    SubJson counts={{"promptTokens",promptCount},{"completionTokens",outputCount},{"totalTokens",usage.value("total_tokens",promptCount+outputCount)},
        {"estimated",!usage.contains("input_tokens") || !usage.contains("output_tokens")}};
    if(usage.contains("input_tokens_details") && usage["input_tokens_details"].contains("cached_tokens"))
        counts["cachedTokens"]=usage["input_tokens_details"]["cached_tokens"];
    return {{"ok",true},{"text",text},{"reasoningSummary",summary},{"httpStatus",status},{"headers",responseHeaders},{"usage",counts}};
}
