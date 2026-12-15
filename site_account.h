// Firebase sign-in from the trusted Dictator site. The desktop never handles a
// Google or GitHub client secret or their provider access tokens.
#include <bcrypt.h>
#pragma comment(lib, "bcrypt.lib")

static const std::string SITE_LOGIN_URL = "https://dictator-ai.pages.dev/desktop-login";
static const std::string SITE_EMAIL_LOGIN_URL = "https://dictator-ai.pages.dev/desktop-email";
static const std::string SITE_EMAIL_STATUS_URL = "https://dictator-ai.pages.dev/api/account/email/status";
static const std::string SITE_FIREBASE_PROJECT = "dictator-66ed5";
static const std::string SITE_FIREBASE_APP_ID = "1:177303955550:web:f3cf2aab39c01a27036ccf";
static const std::string SITE_FIREBASE_PUBLIC_KEY = "AIzaSyBPI6m7K7PcxOqGZVD3i6Q9IYbO4UThkXE";
using SiteJson = nlohmann::json;

struct SiteLogin {
    std::string state, keyHex, provider, error;
    long long expiresAt = 0;
    bool checking = false;
    SiteJson account;
};
static std::mutex g_siteLoginMutex;
static SiteLogin g_siteLogin;
static unsigned long long g_siteAuthGeneration = 0;

static std::string SiteDecodeHex(const std::string& value, size_t maxBytes) {
    if (value.empty() || value.size()%2 || value.size()/2>maxBytes) return {};
    std::string bytes;
    bytes.reserve(value.size()/2);
    auto digit=[](char c){return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:-1;};
    for(size_t i=0;i<value.size();i+=2) {
        const int hi=digit(value[i]),lo=digit(value[i+1]);
        if(hi<0 || lo<0) return {};
        bytes.push_back(static_cast<char>((hi<<4)|lo));
    }
    return bytes;
}

static SiteJson SiteDecrypt(const SiteLogin& login, const SiteJson& envelope) {
    auto key=SiteDecodeHex(login.keyHex,32),iv=SiteDecodeHex(envelope.value("iv",""),12);
    auto ciphertext=SiteDecodeHex(envelope.value("box",""),12000);
    if(key.size()!=32||iv.size()!=12||ciphertext.size()<17)return {};
    BCRYPT_ALG_HANDLE algorithm=nullptr;
    BCRYPT_KEY_HANDLE aes=nullptr;
    int status=BCryptOpenAlgorithmProvider(&algorithm,BCRYPT_AES_ALGORITHM,nullptr,0);
    if(status>=0) status=BCryptSetProperty(algorithm,BCRYPT_CHAINING_MODE,
        reinterpret_cast<PUCHAR>(const_cast<wchar_t*>(BCRYPT_CHAIN_MODE_GCM)),sizeof(BCRYPT_CHAIN_MODE_GCM),0);
    if(status>=0) status=BCryptGenerateSymmetricKey(algorithm,&aes,nullptr,0,
        reinterpret_cast<PUCHAR>(key.data()),static_cast<ULONG>(key.size()),0);
    SecureZeroMemory(key.data(),key.size());
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
    BCRYPT_INIT_AUTH_MODE_INFO(info);
    info.pbNonce=reinterpret_cast<PUCHAR>(iv.data());
    info.cbNonce=static_cast<ULONG>(iv.size());
    info.pbAuthData=reinterpret_cast<PUCHAR>(const_cast<char*>(login.state.data()));
    info.cbAuthData=static_cast<ULONG>(login.state.size());
    info.cbTag=16;
    info.pbTag=reinterpret_cast<PUCHAR>(ciphertext.data()+ciphertext.size()-info.cbTag);
    const ULONG size=static_cast<ULONG>(ciphertext.size())-info.cbTag;
    ULONG written=0;
    std::string plain(size,'\0');
    if(status>=0)status=BCryptDecrypt(aes,reinterpret_cast<PUCHAR>(ciphertext.data()),size,
        &info,nullptr,0,reinterpret_cast<PUCHAR>(plain.data()),size,&written,0);
    if(aes)BCryptDestroyKey(aes);
    if(algorithm)BCryptCloseAlgorithmProvider(algorithm,0);
    auto result=status>=0 && written==size?SiteJson::parse(plain,nullptr,false):SiteJson();
    SecureZeroMemory(plain.data(),plain.size());
    return result;
}

static std::wstring SiteVaultPath() {
    const auto directory=g_dataDir+L"\\secure";
    fs::create_directories(directory);
    SubPrivatePath(directory);
    return directory+L"\\site-account.dpapi";
}

static SiteJson SiteVaultRead() {
    const auto path=SiteVaultPath();
    if(!FileExistsW(path))return {};
    auto bytes=ReadTextFileUtf8(path);
    DATA_BLOB input{static_cast<DWORD>(bytes.size()),reinterpret_cast<BYTE*>(bytes.data())}, output{};
    if(!CryptUnprotectData(&input,nullptr,nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&output))
        throw std::runtime_error("storage_unavailable");
    auto result=SiteJson::parse(reinterpret_cast<char*>(output.pbData),
        reinterpret_cast<char*>(output.pbData)+output.cbData,nullptr,false);
    SecureZeroMemory(output.pbData,output.cbData);
    LocalFree(output.pbData);
    if(!result.is_object())throw std::runtime_error("storage_unavailable");
    return result;
}

static void SiteVaultWrite(const SiteJson& value) {
    const auto path=SiteVaultPath();
    auto plain=value.dump();
    DATA_BLOB input{static_cast<DWORD>(plain.size()),reinterpret_cast<BYTE*>(plain.data())}, output{};
    const bool ok=CryptProtectData(&input,L"Dictator website account",nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&output)!=FALSE;
    SecureZeroMemory(plain.data(),plain.size());
    if(!ok)throw std::runtime_error("storage_unavailable");
    const std::string encrypted(reinterpret_cast<char*>(output.pbData),output.cbData);
    LocalFree(output.pbData);
    if(!WriteTextFileUtf8Atomic(path,encrypted))throw std::runtime_error("storage_unavailable");
    SubPrivatePath(path);
}

static void SiteVaultClear() {
    const auto path=SiteVaultPath();
    if(FileExistsW(path)&&!DeleteFileW(path.c_str()))throw std::runtime_error("storage_unavailable");
}

#ifndef DICTATOR_ACCOUNT_TEST
static int SiteHttp(const std::string& url,const std::string& method,
        const std::string& headers,const std::string& body,std::string& response) {
    auto result=ProxyHttpRequest(url,method,headers,body,"",12000,false);
    response=ExtractJsonString(result,"body");
    return ExtractJsonInt(result,"status");
}
static bool SiteOpenBrowser(const std::string& url) {
    return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr,L"open",Utf8ToWide(url).c_str(),nullptr,nullptr,SW_SHOWNORMAL))>32;
}
#else
static int SiteHttp(const std::string&,const std::string&,const std::string&,const std::string&,std::string&);
static bool SiteOpenBrowser(const std::string&);
#endif

static std::string SiteRenewAppCheck();

struct SiteSession {
    SiteJson account;
    std::string refreshToken;
};

// The site obtains ordinary web App Check attestation. This local check only
// detects stale or malformed input; Firebase authenticates the token itself.
static bool SiteAppCheckUsable(const std::string& token, long long nowSeconds) {
    if (token.empty() || token.size()>8192 ||
        token.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_.")!=std::string::npos ||
        std::count(token.begin(),token.end(),'.')!=2) return false;
    const auto claims=SubJwtClaims(token);
    const auto exp=claims.find("exp");
    return claims.is_object() && exp!=claims.end() && exp->is_number_integer() &&
        exp->get<long long>()>nowSeconds+30;
}

static bool SiteProviderKnown(const std::string& p){return p=="google"||p=="github"||p=="dictator";}
static bool SiteProviderMatches(const SiteJson& claims,const std::string& provider,const std::string& uid){
    if(!SiteProviderKnown(provider))return false;
    const auto source=claims.value("firebase",SiteJson::object()).value("sign_in_provider","");
    if(provider!="dictator")return source==provider+".com";
    const auto email=claims.value("dictator_email","");
    return source=="custom" && claims.value("dictator_email_otp",false) && uid.size()==72 &&
           uid.rfind("dct_otp_",0)==0 && uid.find_first_not_of("0123456789abcdef",8)==std::string::npos &&
           !email.empty() && email.size()<=254;
}

static SiteSession SiteVerify(const std::string& refreshToken, const std::string& provider, const std::string& appCheck) {
    if(refreshToken.empty()||refreshToken.size()>8192||!SiteProviderKnown(provider))
        throw std::runtime_error("invalid_session");
    if (!SiteAppCheckUsable(appCheck, NowMs()/1000)) throw std::runtime_error("appcheck_expired");
    std::string response;
    const auto tokenStatus=SiteHttp("https://securetoken.googleapis.com/v1/token?key="+SITE_FIREBASE_PUBLIC_KEY,
        "POST","Content-Type: application/x-www-form-urlencoded\r\nX-Firebase-AppCheck: "+appCheck+"\r\n",
        "grant_type=refresh_token&refresh_token="+UrlEncode(refreshToken),response);
    if(tokenStatus==403)throw std::runtime_error("appcheck_unavailable");
    if(tokenStatus==400||tokenStatus==401){
        const auto error=SiteJson::parse(response,nullptr,false);
        const auto details=error.is_object()?error.value("error",SiteJson::object()):SiteJson::object();
        const auto code=details.is_object()?details.value("message",""):"";
        if(code=="USER_DISABLED")throw std::runtime_error("blocked");
        if(code=="TOKEN_EXPIRED"||code=="USER_NOT_FOUND"||code=="INVALID_REFRESH_TOKEN")
            throw std::runtime_error("invalid_session");
        if(code=="INVALID_APP_CHECK_TOKEN"||code=="MISSING_APP_CHECK_TOKEN")
            throw std::runtime_error("appcheck_unavailable");
    }
    if(tokenStatus!=200)throw std::runtime_error("network_unavailable");
    const auto token=SiteJson::parse(response);
    const auto idToken=token.value("id_token",""),uid=token.value("user_id","");
    // These claims come from the HTTPS token endpoint, never from browser-supplied JSON.
    const auto claims=SubJwtClaims(idToken);
    if(uid.empty() || uid.size()>128 || uid.find_first_of("/?#")!=std::string::npos || claims.value("sub","")!=uid || claims.value("aud","")!=SITE_FIREBASE_PROJECT
        || claims.value("iss","")!="https://securetoken.google.com/"+SITE_FIREBASE_PROJECT
        || claims.value("exp",0LL)<=NowMs()/1000
        || !SiteProviderMatches(claims,provider,uid))
        throw std::runtime_error("invalid_session");
    const auto profileStatus=SiteHttp("https://firestore.googleapis.com/v1/projects/"+SITE_FIREBASE_PROJECT+
        "/databases/(default)/documents/users/"+UrlEncode(uid),"GET",
        "Authorization: Bearer "+idToken+"\r\nX-Firebase-AppCheck: "+appCheck+"\r\n","",response);
    if(profileStatus==403)throw std::runtime_error("appcheck_unavailable");
    if(profileStatus!=200)throw std::runtime_error("profile_unavailable");
    const auto fields=SiteJson::parse(response).value("fields",SiteJson::object());
    auto field=[&](const std::string& key){return fields.value(key,SiteJson::object()).value("stringValue","");};
    const auto email=provider=="dictator"?claims.value("dictator_email",""):claims.value("email","");
    if(field("uid")!=uid || (provider=="dictator" && (field("provider")!="dictator"||field("email")!=email)))
        throw std::runtime_error("profile_unavailable");
    if(fields.contains("status") && field("status")!="active")throw std::runtime_error("blocked");
    std::string name=field("name");
    if(name.empty())name=claims.value("name",provider=="dictator"?"Dictator":(provider=="google"?"Google":"GitHub"));
    return {{
        {"provider",provider},{"sub",uid},{"name",name},{"email",email},
        {"dictatorId",field("dictatorId")},{"signedIn",true},{"verified",true},{"website",true}
    },token.value("refresh_token",refreshToken)};
}

static std::string SiteSafeError(const std::exception& error) {
    const std::string code=error.what();
    for(const auto* allowed:{"blocked","invalid_session","network_unavailable","profile_unavailable","storage_unavailable","appcheck_unavailable","appcheck_expired","appcheck_update_required"})
        if(code==allowed)return code;
    return "account_unavailable";
}

static SiteJson SiteEndpoint(const std::string& action,const std::string& body,const std::string& query) {
    try {
        if(body.size()>26000)return {{"ok",false},{"error","invalid_request"}};
        if(action=="start") {
            const auto request=SiteJson::parse(body);
            const auto provider=request.value("provider","");
            if(!SiteProviderKnown(provider))return {{"ok",false},{"error","invalid_provider"}};
            if(provider=="dictator"){
                std::string response;
                const auto status=SiteHttp(SITE_EMAIL_STATUS_URL,"GET","Accept: application/json\r\n","",response);
                if(!status)return {{"ok",false},{"error","network_unavailable"}};
                const auto readiness=SiteJson::parse(response,nullptr,false);
                if(status!=200 || !readiness.is_object() || readiness.value("available",false)!=true)
                    return {{"ok",false},{"error","email_registration_unavailable"}};
            }
            SiteLogin attempt;
            attempt.provider=provider;
            attempt.state=RandomHex(32);
            attempt.keyHex=RandomHex(32);
            attempt.expiresAt=NowMs()+7*60*1000;
            const auto lang=request.value("lang","en")=="ru"?"ru":"en";
            std::string url=(provider=="dictator"?SITE_EMAIL_LOGIN_URL:SITE_LOGIN_URL)+"#port="+std::to_string(g_serverPort)+"&state="+attempt.state+
                "&key="+attempt.keyHex+"&protocol=2&provider="+provider+"&expires="+std::to_string(attempt.expiresAt)+"&lang="+lang;
            std::lock_guard<std::mutex> guard(g_siteLoginMutex);
            if(!g_siteLogin.state.empty()&&g_siteLogin.expiresAt>NowMs()&&g_siteLogin.error.empty()){
                if(g_siteLogin.provider==provider)
                    return {{"ok",true},{"state",g_siteLogin.state},{"expiresAt",g_siteLogin.expiresAt}};
                return {{"ok",false},{"error","signin_in_progress"}};
            }
            ++g_siteAuthGeneration;
            g_siteLogin=attempt;
            if(!SiteOpenBrowser(url)) {
                g_siteLogin={};
                return {{"ok",false},{"error","browser_unavailable"}};
            }
            return {{"ok",true},{"state",attempt.state},{"expiresAt",attempt.expiresAt}};
        }
        if(action=="cancel"||action=="signout") {
            std::lock_guard<std::mutex> guard(g_siteLoginMutex);
            const auto request=body.empty()?SiteJson::object():SiteJson::parse(body);
            if(action=="cancel"&&request.value("state","")!=g_siteLogin.state)return {{"ok",true}};
            ++g_siteAuthGeneration;
            g_siteLogin={};
            if(action=="signout"){SiteVaultClear();SetDesktopProfileUid("");}
            return {{"ok",true}};
        }
        if(action=="status") {
            std::lock_guard<std::mutex> guard(g_siteLoginMutex);
            if(g_siteLogin.state.empty() || QueryParam(query,"state")!=g_siteLogin.state ||
                g_siteLogin.expiresAt<=NowMs())return {{"ok",false},{"error","expired"}};
            if(!g_siteLogin.error.empty())return {{"ok",false},{"error",g_siteLogin.error}};
            if(!g_siteLogin.account.empty()){
                auto result=g_siteLogin.account;g_siteLogin={};
                return {{"ok",true},{"account",result}};
            }
            return {{"ok",true},{"pending",true}};
        }
        if(action=="callback") {
            const auto envelope=SiteJson::parse(body);
            SiteLogin attempt;
            unsigned long long generation;
            {
                std::lock_guard<std::mutex> guard(g_siteLoginMutex);
                if(g_siteLogin.state.empty()||envelope.value("state","")!=g_siteLogin.state||
                   g_siteLogin.keyHex.empty()||NowMs()>=g_siteLogin.expiresAt||g_siteLogin.checking)
                    return {{"ok",false},{"error","expired"}};
                attempt=g_siteLogin;
                generation=g_siteAuthGeneration;
            }
            const auto payload=SiteDecrypt(attempt,envelope);
            if(!payload.is_object() || !payload.contains("refreshToken") || !payload["refreshToken"].is_string())
                return {{"ok",false},{"error","invalid_callback"}};
            if(!payload.contains("appCheckToken") || !payload["appCheckToken"].is_string()) {
                std::lock_guard<std::mutex> guard(g_siteLoginMutex);
                if(generation==g_siteAuthGeneration && !g_siteLogin.keyHex.empty() && NowMs()<g_siteLogin.expiresAt) {
                    g_siteLogin.keyHex.clear();
                    g_siteLogin.error="appcheck_update_required";
                }
                return {{"ok",false},{"error","appcheck_update_required"}};
            }
            {
                std::lock_guard<std::mutex> guard(g_siteLoginMutex);
                if(generation!=g_siteAuthGeneration||g_siteLogin.keyHex.empty()||NowMs()>=g_siteLogin.expiresAt)
                    return {{"ok",false},{"error","expired"}};
                g_siteLogin.checking=true;
                g_siteLogin.keyHex.clear();
            }
            try {
                const auto attestation=payload.value("appCheckToken","");
                auto verified=SiteVerify(payload.value("refreshToken",""),attempt.provider,attestation);
                std::lock_guard<std::mutex> guard(g_siteLoginMutex);
                if(generation!=g_siteAuthGeneration||NowMs()>=g_siteLogin.expiresAt)
                    return {{"ok",false},{"error","expired"}};
                SiteVaultWrite({{"provider",attempt.provider},{"refreshToken",verified.refreshToken},{"appCheckToken",attestation},{"sub",verified.account["sub"]}});
                SetDesktopProfileUid(verified.account.value("sub",""));
                g_siteLogin.account=verified.account;
                g_siteLogin.checking=false;
                return {{"ok",true}};
            }catch(const std::exception& e) {
                std::lock_guard<std::mutex> guard(g_siteLoginMutex);
                if(generation==g_siteAuthGeneration){g_siteLogin.error=SiteSafeError(e);g_siteLogin.checking=false;}
                return {{"ok",false},{"error",SiteSafeError(e)}};
            }
        }
        if(action=="restore") {
            static std::mutex restoreMutex;
            std::lock_guard<std::mutex> serial(restoreMutex);
            SiteJson saved;
            unsigned long long generation;
            {
                std::lock_guard<std::mutex> guard(g_siteLoginMutex);
                if(!g_siteLogin.state.empty()&&g_siteLogin.expiresAt>NowMs())
                    return {{"ok",false},{"error","signin_in_progress"}};
                generation=g_siteAuthGeneration;
                try { saved=SiteVaultRead(); }
                catch (...) { SetDesktopProfileUid(""); throw; }
                if(saved.empty()) {
                    SetDesktopProfileUid("");
                    return {{"ok",true},{"account",nullptr},{"profileVersion",CurrentDesktopProfile().Version()}};
                }
            }
            try {
                auto attestation=saved.value("appCheckToken","");
                const auto verify=[&]{return SiteVerify(saved.value("refreshToken",""),saved.value("provider",""),attestation);};
                const auto renew=[&]{
                    attestation=SiteRenewAppCheck();
                    if(!SiteAppCheckUsable(attestation,NowMs()/1000))throw std::runtime_error("appcheck_unavailable");
                    std::lock_guard<std::mutex> guard(g_siteLoginMutex);
                    if(generation!=g_siteAuthGeneration)throw std::runtime_error("expired");
                };
                const bool fresh=!SiteAppCheckUsable(attestation,NowMs()/1000);
                if(fresh)renew();
                SiteSession verified;
                try { verified=verify(); }
                catch(const std::runtime_error& error){
                    const std::string code=error.what();
                    if(fresh||(code!="appcheck_unavailable"&&code!="appcheck_expired"))throw;
                    renew();
                    verified=verify();
                }
                std::lock_guard<std::mutex> guard(g_siteLoginMutex);
                if(generation!=g_siteAuthGeneration)return {{"ok",false},{"error","expired"}};
                if(verified.account["sub"]!=saved["sub"])throw std::runtime_error("invalid_session");
                if(saved.value("refreshToken","")!=verified.refreshToken||saved.value("appCheckToken","")!=attestation) {
                    saved["refreshToken"]=verified.refreshToken;
                    saved["appCheckToken"]=attestation;
                    SiteVaultWrite(saved);
                }
                SetDesktopProfileUid(verified.account.value("sub",""));
                return {{"ok",true},{"account",verified.account},{"profileVersion",CurrentDesktopProfile().Version()}};
            }catch(const std::exception& error) {
                std::lock_guard<std::mutex> guard(g_siteLoginMutex);
                if(generation==g_siteAuthGeneration) {
                    const std::string code=error.what();
                    const bool ended=code=="invalid_session"||code=="blocked";
                    if(ended){SetDesktopProfileUid("");SiteVaultClear();}
                    return {{"ok",false},{"error",SiteSafeError(error)},{"retryable",!ended},
                            {"profileVersion",CurrentDesktopProfile().Version()}};
                }
                return {{"ok",false},{"error","expired"}};
            }
        }
        return {{"ok",false},{"error","invalid_request"}};
    }catch(const std::exception& error) {
        return {{"ok",false},{"error",SiteSafeError(error)}};
    }
}

static const char* SITE_CALLBACK_HTML=R"HTML(<!doctype html>
<html lang="ru"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
<meta name="referrer" content="no-referrer">
<meta http-equiv="Content-Security-Policy" content="default-src 'none'; script-src 'self'; connect-src 'self'; style-src 'unsafe-inline'; base-uri 'none'; form-action 'none'">
<title>Dictator</title><style>body{display:grid;place-items:center;min-height:90vh;background:#101725;color:#eef4fc;font:16px/1.5 system-ui;text-align:center;padding:20px}main{padding:30px;border:1px solid #ffffff25;border-radius:20px}h1{font-size:23px}</style>
<script defer src="/oauth/site/callback.js"></script></head><body><main><h1>Dictator</h1><p id="status" role="status">Завершаем вход…</p></main></body></html>)HTML";

static const char* SITE_CALLBACK_JS=R"JS('use strict';
(async()=>{
  const values=new URLSearchParams(location.hash.slice(1));
  history.replaceState(null,'',location.pathname);
  const ru=values.get('lang')!=='en';
  document.documentElement.lang=ru?'ru':'en';
  const status=document.getElementById('status');
  status.textContent=ru?'Завершаем вход…':'Finishing sign-in…';
  let ok=false;
  try {
    const result=await fetch('/api/auth/site/callback',{
      method:'POST',headers:{'Content-Type':'application/json'},
      body:JSON.stringify({state:values.get('state'),iv:values.get('iv'),box:values.get('box')})
    }).then(response=>response.json());
    ok=result.ok===true;
  }catch{}
  status.textContent=ok
    ?(ru?'Вход выполнен. Вернитесь в Dictator, эту вкладку можно закрыть.':'Signed in. Return to Dictator and close this tab.')
    :(ru?'Не удалось завершить вход. Вернитесь в Dictator и начните заново.':'Sign-in failed. Return to Dictator and start again.');
})();
)JS";

