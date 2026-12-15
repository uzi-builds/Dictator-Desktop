// Feed only synthetic profiles to the native profile store; never start the app.
// Capture the final Windows dispatch, never launch an external browser from a test.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <windows.h>
#include <shellapi.h>
#include <string>
#include <cassert>
static std::wstring lastBrowserTarget;
static HINSTANCE WINAPI CaptureBrowser(HWND,LPCWSTR verb,LPCWSTR target,LPCWSTR args,LPCWSTR,int) {
    assert(verb && !wcscmp(verb,L"open") && target && !args);
    lastBrowserTarget=target;
    return reinterpret_cast<HINSTANCE>(42);
}
#define DICTATOR_ACCOUNT_TEST
#define ShellExecuteW CaptureBrowser
#include "../main.cpp"
#undef ShellExecuteW
#include <cassert>
#include <iostream>

static std::function<int(const std::string&,const std::string&,const std::string&,const std::string&,std::string&)> siteFixtureHttp;
static int SiteHttp(const std::string& url,const std::string& method,const std::string& headers,const std::string& body,std::string& response){
    assert(siteFixtureHttp);return siteFixtureHttp(url,method,headers,body,response);
}
static bool SiteOpenBrowser(const std::string& url){
    return reinterpret_cast<INT_PTR>(CaptureBrowser(nullptr,L"open",Utf8ToWide(url).c_str(),nullptr,nullptr,SW_SHOWNORMAL))>32;
}
static std::string SiteFixtureJwt(const SiteJson& payload){
    auto raw=payload.dump();std::string encoded(raw.size()*2+8,0);DWORD len=static_cast<DWORD>(encoded.size());
    assert(CryptBinaryToStringA(reinterpret_cast<const BYTE*>(raw.data()),static_cast<DWORD>(raw.size()),CRYPT_STRING_BASE64|CRYPT_STRING_NOCRLF,encoded.data(),&len));
    encoded.resize(len);while(!encoded.empty()&&encoded.back()==0)encoded.pop_back();while(!encoded.empty()&&encoded.back()=='=')encoded.pop_back();
    std::replace(encoded.begin(),encoded.end(),'+','-');std::replace(encoded.begin(),encoded.end(),'/','_');
    return "e30."+encoded+".fixture";
}
static void TestSavedWebsiteSession(){
    for(const std::string provider:{"google","github","dictator"}){
        const bool emailOtp=provider=="dictator";
        const std::string uid=emailOtp?"dct_otp_"+std::string(64,'a'):"synthetic-"+provider;
        const std::string email="fixture@example.test";
        const auto timestamp=NowMs()/1000;
        const auto proof=SiteFixtureJwt({{"exp",timestamp+3600}});
        const auto stale=SiteFixtureJwt({{"exp",timestamp-100}});
        SiteJson claims={{"sub",uid},{"aud",SITE_FIREBASE_PROJECT},{"iss","https://securetoken.google.com/"+SITE_FIREBASE_PROJECT},{"exp",timestamp+300},{"firebase",{{"sign_in_provider",emailOtp?"custom":provider+".com"}}}};
        if(emailOtp){
            assert(!SiteProviderMatches(claims,"dictator",uid));
            claims["dictator_email"]=email;claims["dictator_email_otp"]=true;
            assert(!SiteProviderMatches(claims,"dictator","unrelated-test-uid"));
            assert(!SiteProviderMatches(claims,"google",uid));
        }
        const auto id=SiteFixtureJwt(claims);
        SiteVaultWrite({{"provider",provider},{"refreshToken","synthetic-refresh"},{"appCheckToken",stale},{"sub",uid}});
        bool offline=false,revoked=false,blocked=false,needFresh=false;
        int renewed=0,httpCalls=0;
        g_siteTestRenewAppCheck=[&]{++renewed;return offline?std::string{}:proof;};
        siteFixtureHttp=[&](const std::string& url,const std::string& method,const std::string& headers,const std::string& body,std::string& result){
            ++httpCalls;
            assert(headers.find("X-Firebase-AppCheck: "+proof+"\r\n")!=std::string::npos);
            if(url.find("https://securetoken.googleapis.com/v1/token?")==0){
                assert(method=="POST"&&body.find("grant_type=refresh_token&refresh_token=synthetic-")==0);
                if(offline)return 0;
                if(revoked){result=R"({"error":{"message":"TOKEN_EXPIRED"}})";return 400;}
                if(needFresh){needFresh=false;return 403;}
                result=SiteJson{{"id_token",id},{"user_id",uid},{"refresh_token","synthetic-rotated"}}.dump();
            }else{
                assert(url=="https://firestore.googleapis.com/v1/projects/"+SITE_FIREBASE_PROJECT+"/databases/(default)/documents/users/"+uid);
                assert(method=="GET"&&headers.find("Authorization: Bearer "+id+"\r\n")!=std::string::npos);
                result=SiteJson{{"fields",{{"uid",{{"stringValue",uid}}},{"status",{{"stringValue",blocked?"blocked":"active"}}},{"email",{{"stringValue",email}}},{"provider",{{"stringValue",provider}}}}}}.dump();
            }return 200;
        };
        auto restore=[](){return SiteEndpoint("restore","","");};
        offline=true;
        assert(restore().at("retryable")==true && SiteVaultRead().at("appCheckToken")==stale && httpCalls==0);
        offline=false;
        const auto accepted=restore().at("account");
        assert(accepted.at("sub")==uid && renewed==2 && httpCalls==2);
        if(emailOtp)assert(accepted.at("provider")=="dictator"&&accepted.at("email")==email);
        const auto profile=CurrentDesktopProfile();
        assert(WriteDesktopProfileState(profile,R"({"prefs":{"onboarded":true,"compactAskHistory":true}})"));
        const auto stored=SiteVaultRead();
        assert(stored.at("appCheckToken")==proof&&stored.at("refreshToken")=="synthetic-rotated");
        SetDesktopProfileUid(""); // Model cold start: no active account, only the DPAPI vault.
        assert(restore().at("account").at("sub")==uid&&renewed==2);
        const auto restarted=CurrentDesktopProfile();
        assert(restarted.name==profile.name&&ReadDesktopProfileState(restarted)==R"({"prefs":{"onboarded":true,"compactAskHistory":true}})");
        offline=true;
        assert(restore().at("retryable")==true&&CurrentDesktopProfile().Version()==restarted.Version());
        assert(SiteVaultRead()==stored);
        offline=false;needFresh=true;
        assert(restore().at("ok")==true&&renewed==3);
        if(provider=="google")blocked=true;else revoked=true;
        assert(restore().at("error")== (blocked?"blocked":"invalid_session"));
        assert(SiteVaultRead().empty()&&CurrentDesktopProfile().name==L"guest");
        SiteVaultWrite(stored);
        assert(SiteEndpoint("signout","","").at("ok")==true&&SiteVaultRead().empty());
    }
    g_siteTestRenewAppCheck={};siteFixtureHttp={};
    std::cout<<"PASS expired App Check renewal, Google/GitHub/Dictator restore, DPAPI reuse, offline retry, invalidation and sign-out.\n";
}

static void TestAuthorizedWebViewRoundTrip() {
    assert(SUCCEEDED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED)));
    SetDesktopProfileUid("");
    g_embeddedHtml=R"HTML(<!doctype html><meta charset="utf-8"><main id="mainCanvas">waiting</main>
<script>
(async()=>{
    const initial=await fetch('/api/info').then(r=>r.json());
    const hydrated=await fetch('/api/auth/site/restore',{method:'POST'}).then(r=>r.json());
    if(!initial.isDesktop || !hydrated.ok || hydrated.account || !hydrated.profileVersion)
        throw Error('bootstrap');
    const headers={'Content-Type':'application/json','X-Dictator-Profile':hydrated.profileVersion};
    const drives=await fetch('/api/desktop/local-action/drives',{method:'POST',headers,body:'{}'}).then(r=>r.json());
    if(!drives.ok||Object.keys(drives).sort().join()!=='drives,ok'||!Array.isArray(drives.drives)||
       drives.drives.some(v=>!/^[A-Z]:$/.test(v))||new Set(drives.drives).size!==drives.drives.length)
        throw Error('drive list contract');
    const save=await fetch('/api/state',{method:'POST',headers,body:'{"chats":[{"text":"webview fixture only"}]}'});
    const read=await fetch('/api/state',{headers}).then(r=>r.json());
    if(!save.ok || read.profileVersion!==hydrated.profileVersion ||
       read.data?.chats?.[0]?.text!=='webview fixture only') throw Error('scope round trip');
    document.querySelector('main').textContent='authorized round trip passed';
})().catch(err=>{document.querySelector('main').textContent='fixture failed: '+err.message});
</script>)HTML";
    assert(StartLocalHttpServer());
    WNDCLASSW cls{};
    cls.lpfnWndProc=WndProc;
    cls.hInstance=GetModuleHandleW(nullptr);
    cls.lpszClassName=L"DictatorDesktopProfileTest";
    assert(RegisterClassW(&cls));
    g_mainHwnd=CreateWindowW(cls.lpszClassName,L"",WS_OVERLAPPEDWINDOW,0,0,800,600,
                             nullptr,nullptr,cls.hInstance,nullptr);
    assert(g_mainHwnd&&InitWebView2(g_mainHwnd));
    const auto start=GetTickCount64();
    auto wait=[&](auto ready){
        while(!ready()){
            MSG msg{};
            while(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)){
                TranslateMessage(&msg);DispatchMessageW(&msg);
            }
            assert(GetTickCount64()-start<45000);
            Sleep(10);
        }
    };
    wait([]{return g_webview!=nullptr;});
    if(GetEnvironmentVariableW(L"DICTATOR_TEST_LIVE_ATTESTATION",nullptr,0)){
        std::atomic<bool> done=false;
        bool attested=false;
        std::thread worker([&]{
            const auto proof=SiteRenewAppCheck();
            attested=SiteAppCheckUsable(proof,NowMs()/1000);
            if(attested){
                const auto header=SubJwtClaims("e30."+proof.substr(0,proof.find('.'))+".fixture");
                const auto claims=SubJwtClaims(proof);
                std::cout<<SiteJson{{"type",header.value("typ","")},{"algorithm",header.value("alg","")},
                    {"key_present",header.contains("kid")},{"issuer_project_number",claims.value("iss","")=="https://firebaseappcheck.googleapis.com/177303955550"},
                    {"audience_project_number",claims.value("aud",SiteJson::array()).dump().find("projects/177303955550")!=std::string::npos},
                    {"audience_project_id",claims.value("aud",SiteJson::array()).dump().find("projects/dictator-66ed5")!=std::string::npos},
                    {"subject_app",claims.value("sub","")==SITE_FIREBASE_APP_ID},{"issued_at",claims.contains("iat")}}.dump()<<std::endl;
            }
            done=true;
        });
        wait([&]{return done.load();});worker.join();
        std::cout<<(attested?"PASS live trusted-origin App Check with no user account.\n":"FAIL live trusted-origin App Check.\n")<<std::flush;
        assert(attested);
    }
    for(;;){
        bool done=false;
        std::wstring result;
        auto check=Callback<ICoreWebView2ExecuteScriptCompletedHandler>([&](HRESULT status,LPCWSTR json)->HRESULT{
            if(SUCCEEDED(status)&&json) result=json;
            done=true;
            return S_OK;
        });
        assert(SUCCEEDED(g_webview->ExecuteScript(L"document.querySelector('main')?.textContent?.trim()",check.Get())));
        wait([&]{return done;});
        if(result==L"\"authorized round trip passed\"")break;
        if(result.find(L"fixture failed:")!=std::wstring::npos){
            std::cerr<<WideToUtf8(result)<<"\n";
            assert(false);
        }
        assert(GetTickCount64()-start<45000);
        Sleep(25);
    }
    int registrationStatus=404;
    siteFixtureHttp=[&](const std::string& url,const std::string& method,const std::string&,const std::string& body,std::string& response){
        assert(url==SITE_EMAIL_STATUS_URL&&method=="GET"&&body.empty());
        response=registrationStatus==200?R"({"available":true})":R"({"available":false})";
        return registrationStatus;
    };
    lastBrowserTarget.clear();
    assert(SiteEndpoint("start",R"({"provider":"dictator"})","").at("error")=="email_registration_unavailable");
    assert(lastBrowserTarget.empty()&&SiteVaultRead().empty());
    registrationStatus=200;
    for (const std::string provider:{"google","github","dictator"}) {
        const auto started=SiteEndpoint("start",SiteJson{{"provider",provider}}.dump(),"");
        assert(started.value("ok",false));
        const auto target=WideToUtf8(lastBrowserTarget);
        const auto& expectedUrl=provider=="dictator"?SITE_EMAIL_LOGIN_URL:SITE_LOGIN_URL;
        assert(target.find(expectedUrl+"#port="+std::to_string(g_serverPort)+"&state="+started.at("state").get<std::string>()+"&key=")==0);
        assert(target.find("&protocol=2&provider="+provider+"&expires=")!=std::string::npos);
        assert(SiteEndpoint("cancel",SiteJson{{"state",started.at("state")}}.dump(),"").at("ok")==true);
        assert(SiteEndpoint("status","","state="+started.at("state").get<std::string>()).at("error")=="expired");
    }
    siteFixtureHttp={};
    for (const std::string host:{"auth.openai.com","claude.ai","accounts.google.com","accounts.x.ai"}) {
        const auto target="https://"+host+"/oauth?state=test%2Bfixture#fragment";
        assert(SubOpenBrowser(target) && lastBrowserTarget==Utf8ToWide(target));
    }
    lastBrowserTarget.clear();
    assert(SUCCEEDED(g_webview->ExecuteScript(L"window.open('https://example.test/authorize?state=a%2Bb&code_challenge=c#test','_blank','noopener')",nullptr)));
    wait([]{return !lastBrowserTarget.empty();});
    assert(lastBrowserTarget==L"https://example.test/authorize?state=a%2Bb&code_challenge=c#test");
    std::cout<<"PASS WebView2 new window, website sign-in, cancellation, provider URLs and exact Windows browser dispatch fixture.\n";
    std::cout<<"Begin WebView2 progress check"<<std::endl;
    // Exercise the real UI-thread bridge with a synthetic operation. It is not an install.
    {
        bool ready=false;
        auto cb=Callback<ICoreWebView2ExecuteScriptCompletedHandler>([&](HRESULT hr,LPCWSTR json)->HRESULT {
            ready=SUCCEEDED(hr);return S_OK;
        });
        assert(SUCCEEDED(g_webview->ExecuteScript(L"window.progressSeen=[];chrome.webview.addEventListener('message',e=>{if(e.data.kind==='dictator.update')progressSeen.push(e.data)})",cb.Get())));
        wait([&]{return ready;});
        const auto owner=CurrentDesktopProfile();
        auto stale=owner;stale.epoch++;
        bool rejected=false;
        try{Updates::Enqueue({stale,"stale",99,"downloading",1,10000});}catch(...){rejected=true;}
        assert(rejected);
        const std::string op(32,'b');
        std::thread worker([&]{
            Updates::Enqueue({owner,op,99,"downloading",4096,10000});
            Updates::Enqueue({owner,op,99,"verifying",10000,10000});
        });
        worker.join();
        std::cout<<"Queued native progress: "<<Updates::pending.size()<<std::endl;
        bool seen=false;
        wait([&]{
            bool done=false;
            auto read=Callback<ICoreWebView2ExecuteScriptCompletedHandler>([&](HRESULT hr,LPCWSTR json)->HRESULT {
                if(SUCCEEDED(hr)&&json){
                    const auto events=nlohmann::json::parse(WideToUtf8(json));
                    if(events.size()==2){
                        assert(events[0].at("received")==4096 && events[0].at("total")==10000);
                        assert(events[0].at("operation")==op && events[0].at("profileVersion")==owner.Version());
                        assert(events[1].at("phase")=="verifying");
                        seen=true;
                    }
                }
                done=true;return S_OK;
            });
            assert(SUCCEEDED(g_webview->ExecuteScript(L"window.progressSeen",read.Get())));
            wait([&]{return done;});
            return seen;
        });
        std::cout<<"PASS real worker -> scoped WebView2 byte progress, verification stage and rejection of stale profile.\n";
    }
    std::cout<<"WebView progress done"<<std::endl;
    if(GetEnvironmentVariableW(L"DICTATOR_TEST_FIRST_RUN",nullptr,0)) {
        // Load the same uninstrumented, embedded HTML as the native executable.
        std::cout<<"Loading embedded first run"<<std::endl;
        assert(LoadEmbeddedHtml());
        assert(SUCCEEDED(g_webview->Reload()));
        auto evaluate=[](LPCWSTR code){
            bool done=false;
            std::wstring result;
            auto cb=Callback<ICoreWebView2ExecuteScriptCompletedHandler>([&](HRESULT hr,LPCWSTR json)->HRESULT {
                if(SUCCEEDED(hr)&&json)result=json;
                done=true;
                return S_OK;
            });
            assert(SUCCEEDED(g_webview->ExecuteScript(code,cb.Get())));
            const auto deadline=GetTickCount64()+6000;
            while(!done){
                MSG m{};while(PeekMessageW(&m,nullptr,0,0,PM_REMOVE)){TranslateMessage(&m);DispatchMessageW(&m);}
                assert(GetTickCount64()<deadline);
                Sleep(10);
            }
            return result;
        };
        wait([&]{return evaluate(L"!!document.querySelector('#onboardingModal.is-visible')")==L"true";});
        auto result=evaluate(LR"JS((()=>{
            const el=id=>document.getElementById(id);
            if(!el('onbSkipBtn').classList.contains('hidden'))return 'premature skip';
            document.querySelector('[data-onb-provider="email"]').click();
            el('onbName').value='Fixture User';el('onbEmail').value='integration@synthetic.invalid';
            el('onbNextBtn').click();
        return 'continue';
    })())JS");
    assert(result==L"\"continue\"");
    wait([&]{return evaluate(L"!document.getElementById('onbSkipBtn').classList.contains('hidden')")==L"true";});
    result=evaluate(LR"JS((()=>{
        const el=id=>document.getElementById(id);
        el('onbSkipBtn').click();
            return 'skipped';
        })())JS");
        if(result!=L"\"skipped\"")std::cerr<<WideToUtf8(result)<<"\n";
        assert(result==L"\"skipped\"");
        wait([]{
            const auto data=nlohmann::json::parse(ReadDesktopProfileState(CurrentDesktopProfile()),nullptr,false);
            if(!data.is_object()||!data.contains("prefs"))return false;
            const auto prefs=data.at("prefs");
            return prefs.value("onboarded",false) && !prefs.value("agentTools",true) &&
            prefs.contains("account") && prefs["account"].value("name","")=="Fixture User" && !prefs["account"].value("verified",true) &&
                   prefs.contains("onboardingSetup") && prefs.at("onboardingSetup").value("skipped",false);
        });
        wchar_t port[8]{};
        if(GetEnvironmentVariableW(L"DICTATOR_BROWSER_FIXTURE_PORT",port,8)){
            assert(_wtoi(port)>1024 && _wtoi(port)<65536);
            const auto base=L"127.0.0.1:"+std::to_wstring(_wtoi(port));
            wait([&]{return evaluate(L"!document.querySelector('#appSplash,.modal-shell.is-visible')")==L"true";});
            for(bool ultra:{false,true}){
                const auto mode=ultra?"UltraCode":"Dictator";
                std::cout<<"Starting embedded browser "<<mode<<std::endl;
                if(ultra){
                    evaluate(L"document.getElementById('openUltraCodeBtn').click()");
                    wait([&]{return evaluate(L"!!document.getElementById('ultraFrame').contentDocument?.querySelector('#handleWorkspaceBar')")==L"true";});
                    evaluate(L"window.testDoc=document.getElementById('ultraFrame').contentDocument;testDoc.getElementById('handleWorkspaceBar').click();testDoc.querySelector('[data-ws=browser]').click()");
                }else evaluate(L"window.testDoc=document;document.getElementById('workbenchToggleBtn').click();[...document.querySelectorAll('.workbench-home button')].find(b=>/Browser|Браузер/i.test(b.textContent)).click()");
                assert(evaluate(L"window.navBox=testDoc.querySelector('.workbench-browser-toolbar');window.navInput=navBox.querySelector('input');window.navButtons=navBox.querySelectorAll('button');!!navInput")==L"true");
                auto go=[&](std::wstring path){
                    assert(evaluate((L"navInput.value='"+base+path+L"';navInput.dispatchEvent(new Event('input'));navInput.dispatchEvent(new KeyboardEvent('keydown',{key:'Enter'}));navInput.value").c_str())==L"\"http://"+base+path+L"\"");
                };
                auto loaded=[&](std::string title){
                    wait([&]{if(g_browserPages.size()!=1)return false;const auto p=g_browserPages.begin()->second;
                      return !p->loading&&p->title==title&&p->error.empty();});
                    std::cout<<mode<<" loaded "<<title<<std::endl;
                    wait([&]{return !g_browserVisible.empty();});
                };
                go(ultra?L"/one?ultra":L"/one");loaded("Page one");
                go(ultra?L"/two?ultra":L"/two");loaded("Page two");
                wait([&]{return evaluate(L"!navButtons[0].disabled")==L"true";});
                evaluate(L"navButtons[0].click()");loaded("Page one");
                wait([&]{return evaluate(L"!navButtons[1].disabled")==L"true";});
                evaluate(L"navButtons[1].click()");loaded("Page two");
                wait([&]{return evaluate(L"navButtons[2].textContent==='↻' && !navButtons[2].disabled && navInput.value.includes('/two')")==L"true";});
                evaluate(L"navButtons[2].click()");loaded("Page reloaded");
                if(ultra){
                    evaluate(L"document.getElementById('ultraBackBtn').click()");
                    wait([]{return g_browserVisible.empty();});
                    assert(g_browserPages.size()==1);
                    evaluate(L"document.getElementById('openUltraCodeBtn').click()");
                    loaded("Page reloaded");
                    std::cout<<"PASS UltraCode WebView2 mode switch and return."<<std::endl;
                    evaluate(L"testDoc.getElementById('btnCloseRightDrawer2').click()");
                    wait([]{return g_browserVisible.empty();});
                    evaluate(L"testDoc.getElementById('handleWorkspaceBar').click()");
                    loaded("Page reloaded");
                    evaluate(L"testDoc.getElementById('btnWsCloseActiveTab').click()");
                }else evaluate(L"testDoc.querySelector('.workbench-tab [aria-selected=true]+button').click()");
                wait([]{return g_browserPages.empty()&&g_browserVisible.empty();});
                std::cout<<"PASS "<<mode<<" WebView2 history, reload, visibility and close."<<std::endl;
            }
        }
        std::cout<<"PASS real embedded desktop UI: first-run account, skip without API key and native profile persistence.\n";
    }
    ReleaseMainView();
    DestroyWindow(g_mainHwnd);
    CoUninitialize();
    std::cout<<"Authorized WebView2 profile bootstrap, save and reload fixture passed.\n";
}


int wmain(int argc, wchar_t** argv) {
    if(GetEnvironmentVariableW(L"DICTATOR_TEST_SIGNED_DOWNLOAD",nullptr,0)){
        const auto m=Updates::VerifyManifest(Updates::Fetch(L"/updates/stable.json",8192));
        const auto build=m.at("build").get<int>();
        const auto size=m.at("size").get<size_t>();
        size_t last=0,reports=0;
        const auto bytes=Updates::Fetch(L"/updates/windows-x64/"+std::to_wstring(build)+
            L"/Dictator-Setup.exe",size,[&](size_t received){
                assert(received>last&&received<=size);
                last=received;++reports;
            });
        assert(Updates::Match(m,bytes)&&last==size&&reports>1);
        std::cout<<"PASS real WinHTTP bytes, signed release build "<<build<<": "<<last<<" bytes in "<<reports<<" positive reads. No installer launched."<<std::endl;
        return 0;
    }
    if(argc==2 && std::wstring(argv[1])==L"--live-update-check"){
        try {
            const auto page=Updates::Fetch(L"/desktop-login",65536);
            assert(page.find("/desktop-login.js")!=std::string::npos);
            std::cout<<"PASS desktop login page over HTTPS."<<std::endl;
            auto result=Updates::Endpoint(false,"");
            std::cout<<result.dump()<<std::endl;
            if(!result.value("ok",false))return 1;
            const auto m=Updates::VerifyManifest(Updates::Fetch(L"/updates/stable.json",8192));
            const auto build=m.at("build").get<int>();
            assert(build==DICTATOR_BUILD && m.at("version")==DICTATOR_VERSION);
            assert(Updates::Match(m,Updates::Fetch(L"/updates/windows-x64/"+std::to_wstring(build)+
                L"/Dictator-Setup.exe",m.at("size").get<size_t>())));
            std::cout<<"PASS downloaded package matches signed metadata."<<std::endl;
            return 0;
        }catch(const std::exception& e){std::cerr<<e.what()<<std::endl;return 1;}
    }
    wchar_t current[32768]{}, temp[32768]{};
    assert(GetCurrentDirectoryW(32768,current)>0);
    assert(GetTempPathW(32768,temp)>0);
    if(argc==3){
        auto raw=ReadTextFileUtf8(argv[1]);
        const auto m=Updates::VerifyManifest(raw);
        auto package=ReadTextFileUtf8(argv[2]);
        assert(Updates::Match(m,package));
        package.back()^=1;assert(!Updates::Match(m,package));
        auto changed=nlohmann::json::parse(raw);
        changed["payload"]=changed["payload"].get<std::string>()+" ";
        bool rejected=false;try{Updates::VerifyManifest(changed.dump());}catch(...){rejected=true;}
        assert(rejected);
        std::cout<<"PASS signed manifest, package hash, changed installer and changed manifest rejected.\n";
    }
    const auto cwd=fs::path(current);
    const auto fixturePrefix=fs::path(temp)/L"DictatorProfileCheck";
    assert(cwd.wstring().rfind(fixturePrefix.wstring(),0)==0 &&
           cwd.filename().wstring().rfind(L"DictatorProfileCheck",0)==0);
    g_dataDir=(cwd/L"fixture").wstring();
    assert(fs::create_directories(g_dataDir));
    g_statePath=g_dataDir+L"\\state.json";
    const std::string legacy=R"({"chats":[{"text":"legacy dummy, do not claim"}]})";
    assert(WriteTextFileUtf8Atomic(g_statePath,legacy));
    g_desktopCapability=DesktopCapability();
    assert(g_desktopCapability.size()==64);
    assert(DesktopCapabilityMatches(g_desktopCapability));
    assert(!DesktopCapabilityMatches(""));
    assert(!DesktopCapabilityMatches(std::string(64,'x')));

    const auto guest=CurrentDesktopProfile();
    assert(ReadDesktopProfileState(guest)=="{}");
    const std::string alice=R"({"keys":[{"secret":"dummy-only"}],"chats":[{"text":"test A only"}]})";
    const std::string bob=R"({"keys":[],"chats":[{"text":"test B only"}]})";
    SetDesktopProfileUid("synthetic-profile-alice");
    const auto a=CurrentDesktopProfile();
    assert(a.name!=guest.name&&a.epoch!=guest.epoch);
    assert(ReadDesktopProfileState(a)=="{}");
    assert(WriteDesktopProfileState(a,alice));
    assert(ReadDesktopProfileState(a)==alice);
    const DroppedPayload attachment{a,"synthetic.txt","synthetic A only"};
    assert(CanDeliverDroppedPayload(attachment));
    const auto encrypted=ReadTextFileUtf8(a.Directory()+L"\\state.dpapi");
    assert(!encrypted.empty()&&encrypted.find("dummy-only")==std::string::npos);

    std::string id;
    const char png[]="\x89PNG\r\n\x1a\n" "\x00\x00\x00\x0dIHDR" "\x12\x34\x56\x78\x00\x00\x00\x00";
    {
        const DesktopProfileBinding bound(a);
        auto saved=StoreChatImage(std::string(png,sizeof(png)-1));
        assert(std::string(saved.status)=="200 OK");
        id=nlohmann::json::parse(saved.body).value("id","");
        assert(!id.empty());
        auto read=ReadChatImage(nlohmann::json{{"id",id}}.dump());
        assert(read.body==std::string(png,sizeof(png)-1));
    }

    auto wrong=a;wrong.name=guest.name;
    assert(!ProfileSessionValid(wrong)&&ReadDesktopProfileState(wrong).empty()&&!WriteDesktopProfileState(wrong,bob));
    g_profileVerifiedUntil=GetTickCount64();
    assert(!ProfileSessionValid(a)&&ReadDesktopProfileState(a).empty()&&!WriteDesktopProfileState(a,bob));
    SetDesktopProfileUid("synthetic-profile-bob");
    const auto b=CurrentDesktopProfile();
    assert(b.name!=a.name&&b.epoch!=a.epoch);
    assert(!CanDeliverDroppedPayload(attachment));
    assert(ReadDesktopProfileState(a).empty());
    assert(!WriteDesktopProfileState(a,bob));
    assert(ReadDesktopProfileState(b)=="{}");
    assert(WriteDesktopProfileState(b,bob));
    {
        const DesktopProfileBinding bound(b);
        auto read=ReadChatImage(nlohmann::json{{"id",id}}.dump());
        assert(std::string(read.status)=="404 Not Found");
    }
    {
        const DesktopProfileBinding bound(a);
        t_desktopResponseScoped=true;
        assert(DesktopResponseProfileStale());
        t_desktopResponseScoped=false;
    }

    SetDesktopProfileUid("");
    assert(ReadDesktopProfileState(CurrentDesktopProfile())=="{}");
    assert(ReadTextFileUtf8(g_statePath)==legacy);
    SetDesktopProfileUid("synthetic-profile-alice");
    assert(ReadDesktopProfileState(CurrentDesktopProfile())==alice);
    TestSavedWebsiteSession();
    TestAuthorizedWebViewRoundTrip();
    std::cout << "Desktop profile fixture passed: guest and two synthetic accounts, "
                 "stale writes, encrypted state and attachments, untouched legacy state.\n";
}
