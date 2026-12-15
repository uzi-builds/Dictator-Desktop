// Instrument only the test translation unit: direct the bundled CLI to
// a local SSE fixture, without exposing an endpoint override in Dictator.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <windows.h>
#include <cassert>
#include <string>
#include <iostream>
static std::wstring testPort;
static BOOL WINAPI FixtureLaunch(LPCWSTR app, LPWSTR line, LPSECURITY_ATTRIBUTES a,
    LPSECURITY_ATTRIBUTES b, BOOL inherit, DWORD flags, LPVOID environment,
    LPCWSTR cwd, LPSTARTUPINFOW si, LPPROCESS_INFORMATION pi) {
    std::wstring block;
    assert(app && std::wstring(app).find(L"\\opencode.exe")!=std::wstring::npos);
    assert(environment && (flags & CREATE_UNICODE_ENVIRONMENT));
    bool changed=false;
    for(const wchar_t* p=(const wchar_t*)environment;*p;p+=wcslen(p)+1){
        std::wstring entry=p;
        assert(entry.find(L"DICTATOR_TEST_MUST_NOT_LEAK")==std::wstring::npos);
        if(entry.rfind(L"OPENCODE_CONFIG_CONTENT=",0)==0){
            auto pos=entry.find(L'{');assert(pos!=std::wstring::npos);
            entry.insert(pos+1,L"\"provider\":{\"opencode\":{\"options\":{\"baseURL\":\"http://127.0.0.1:"+testPort+L"/v1\"}}},");
            changed=true;
        }
        if(entry.rfind(L"NO_PROXY=",0)==0)entry=L"NO_PROXY=127.0.0.1";
        block+=entry;block.push_back(0);
    }
    block.push_back(0);
    assert(changed);
    return CreateProcessW(app,line,a,b,inherit,flags,block.data(),cwd,si,pi);
}
#define CreateProcessW FixtureLaunch
#include "../main.cpp"
#undef CreateProcessW
int wmain(int argc,wchar_t**argv){
    assert(argc==2);testPort=argv[1];
    assert(testPort.size()<=5&&testPort.find_first_not_of(L"0123456789")==std::wstring::npos);
    auto cwd=fs::current_path();
    assert(cwd.filename().wstring().rfind(L"Dictator-OC-smoke-",0)==0);
    g_dataDir=(cwd/L"fixture").wstring();assert(fs::create_directories(g_dataDir));
    SetEnvironmentVariableW(L"DICTATOR_TEST_MUST_NOT_LEAK",L"1");
    assert(CurrentDesktopProfile().name==L"guest");
    const auto status=RuntimeEndpoint("status","","");
    assert(status.at("openCodeFreeModels").size()==1);
    assert(UltraOpenCodeError(R"({"statusCode":401})")=="opencode_auth");
    assert(UltraOpenCodeError("Rate limit exceeded")=="opencode_rate");
    assert(UltraOpenCodeError("TypeError: fetch failed")=="opencode_network");
    assert(UltraOpenCodeError("unknown")=="opencode_unavailable");
    std::string tail;
    auto feed=[&](const std::string& chunk){UltraOpenCodeDiagnostic(tail,chunk.data(),chunk.size());};
    feed("level=ERROR message=\"stream error\" error.error=\"AI_APICallError: Free us");
    try{feed("age limit reached.\n");assert(false);}catch(const std::runtime_error& e){assert(std::string(e.what())=="opencode_quota");}
    SubJson args={{"kind","opencode-cli"},{"model","opencode/not-free-or-supported"},{"prompt","synthetic fixture"}};
    assert(!RuntimeEndpoint("start",args.dump(),"").at("ok").get<bool>());
    args["model"]="opencode/deepseek-v4.1-flash-free";
    for(bool cancel:{false,true}){
        auto start=RuntimeEndpoint("start",args.dump(),"");
        if(!start.value("ok",false)){std::cerr<<start.dump()<<std::endl;return 1;}
        auto body=SubJson({{"id",start.at("id")}}).dump();
        bool done=false;auto began=GetTickCount64();
        for(int i=0;i<450&&!done;i++){
            auto res=RuntimeEndpoint("poll",body,"");
            if(res.at("status")=="error"){std::cerr<<res.at("error")<<std::endl;return 2;}
            if(cancel && res.at("status")=="running")RuntimeEndpoint("stop",body,"");
            if(cancel && res.at("status")=="stopped")done=true;
            if(!cancel && res.at("status")=="completed"){
                assert(res.at("text")=="Response from synthetic fixture");
                assert(res.at("usage").at("totalTokens")==5);done=true;
            }
            Sleep(100);
        }
        assert(done);
        std::cout<<"PASS guest CLI "<<(cancel?"stop":"Ask")<<" in "<<GetTickCount64()-began<<"ms"<<std::endl;
    }
    args["prompt"]="synthetic quota";
    auto quota=RuntimeEndpoint("start",args.dump(),"");
    auto body=SubJson({{"id",quota.at("id")}}).dump();
    auto began=GetTickCount64();
    for(;;){
        auto res=RuntimeEndpoint("poll",body,"");
        if(res.at("status")=="error"){
            assert(res.at("error")=="opencode_quota");
            std::cout<<"PASS CLI quota correctly detected before retry: "<<GetTickCount64()-began<<"ms"<<std::endl;
            break;
        }
        assert(GetTickCount64()-began<18000);Sleep(100);
    }
    return 0;
}
