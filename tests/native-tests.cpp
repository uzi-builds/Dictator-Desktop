// Exercise foreground checks without making the hidden test window steal focus.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <windows.h>
static HWND recoveryTestFocus=nullptr;
static HWND WINAPI RecoveryTestForeground(){return recoveryTestFocus?recoveryTestFocus:GetForegroundWindow();}
#define GetForegroundWindow RecoveryTestForeground
#include "../main.cpp"
#undef GetForegroundWindow
#include <iostream>
#include <cassert>

#include "subscriptions-tests.h"
#include "runtime-tests.h"

// Exercise the real WebView2 controller with an isolated, hidden test window.
static void TestViewRecovery() {
    assert(SUCCEEDED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED)));
    g_embeddedHtml="<!doctype html><html><body><div id='topBar' style='height:32px'></div><div id='appShellWrap'><main id='mainCanvas'>View fixture</main></div></body></html>";
    assert(StartLocalHttpServer());
    WNDCLASSW wc{};
    wc.lpfnWndProc=WndProc;
    wc.hInstance=GetModuleHandleW(nullptr);
    wc.lpszClassName=L"DictatorViewTest";
    assert(RegisterClassW(&wc));
    g_mainHwnd=CreateWindowW(wc.lpszClassName,L"",WS_OVERLAPPEDWINDOW,0,0,820,600,nullptr,nullptr,wc.hInstance,nullptr);
    recoveryTestFocus=g_mainHwnd;
    assert(g_mainHwnd && InitWebView2(g_mainHwnd));
    auto wait=[](auto ready){
        const auto start=GetTickCount64();
        while(!ready()){
            MSG msg{};
            while(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)){
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            assert(GetTickCount64()-start<20000);
            Sleep(10);
        }
    };
    auto waitForDocument=[&]{
        wait([]{return g_webview!=nullptr;});
        bool loaded=false;
        const auto started=GetTickCount64();
        while(!loaded){
            assert(GetTickCount64()-started<20000);
            bool done=false;
            auto check=Callback<ICoreWebView2ExecuteScriptCompletedHandler>([&](HRESULT hr,LPCWSTR json)->HRESULT{
                loaded=SUCCEEDED(hr)&&json&&std::wstring(json)==L"true";
                done=true;
                return S_OK;
            });
            assert(SUCCEEDED(g_webview->ExecuteScript(L"document.body?.textContent === 'View fixture'",check.Get())));
            wait([&]{return done;});
        }
    };
    waitForDocument();
    StartViewProbe();
    wait([]{return !g_probePending;});
    assert(g_badFrames==0);
    // A renderer can answer ExecuteScript even though the app disappeared.
    assert(SUCCEEDED(g_webview->ExecuteScript(L"document.body.replaceChildren()",nullptr)));
    StartViewProbe();
    wait([]{return !g_probePending;});
    assert(g_badFrames==1 && g_repaintAfterWake);
    StartViewProbe();
    const unsigned beforeTimeout=g_viewGeneration;
    SendMessageW(g_mainHwnd,WM_TIMER,VIEW_PROBE_TIMER,0);
    assert(g_probePending && g_viewGeneration==beforeTimeout);
    SendMessageW(g_mainHwnd,WM_POWERBROADCAST,PBT_APMSUSPEND,0);
    assert(!g_probePending && g_badFrames==0 && !g_capturePending);
    SendMessageW(g_mainHwnd,WM_APP_RECOVER_VIEW,g_viewGeneration,COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED);
    waitForDocument();
    BOOL visible=TRUE;
    SendMessageW(g_mainHwnd,WM_SIZE,SIZE_MINIMIZED,0);
    assert(SUCCEEDED(g_webviewController->get_IsVisible(&visible)) && !visible);
    SendMessageW(g_mainHwnd,WM_SIZE,SIZE_RESTORED,0);
    SendMessageW(g_mainHwnd,WM_POWERBROADCAST,PBT_APMRESUMEAUTOMATIC,0);
    assert(SUCCEEDED(g_webviewController->get_IsVisible(&visible)) && visible);
    RECT bounds{};
    assert(SUCCEEDED(g_webviewController->get_Bounds(&bounds)) && bounds.right>0 && bounds.bottom>0);
    const unsigned original=g_viewGeneration;
    SendMessageW(g_mainHwnd,WM_APP_RECOVER_VIEW,original,COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED);
    waitForDocument();
    assert(g_viewGeneration!=original);
    const unsigned restored=g_viewGeneration;
    SendMessageW(g_mainHwnd,WM_APP_RECOVER_VIEW,original,COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED);
    assert(g_viewGeneration==restored && g_webview);
    ReleaseMainView();
    recoveryTestFocus=nullptr;
    DestroyWindow(g_mainHwnd);
    CoUninitialize();
    std::cout<<"PASS WebView2 empty DOM, stale timeout, suspend, renderer reload, minimize, restore, resume, browser recreation and stale event handling\n";
}

int main(int argc, char** argv) {
    int runtimeResult=RuntimeFixtureMain(argc,argv);if(runtimeResult>=0)return runtimeResult;
    if(argc>1 && std::string(argv[1])=="--print") {
        auto option=[&](const std::string& flag){for(int i=1;i<argc-1;i++)if(argv[i]==flag)return std::string(argv[i+1]);return std::string();};
        auto system=ReadTextFileUtf8(Utf8ToWide(option("--append-system-prompt-file")));assert(system.find("SYSTEM_EXACT\n  indentation")!=std::string::npos);
        auto history=ReadTextFileUtf8(Utf8ToWide(option("--resume")));std::istringstream lines(history);std::string line;int count=0;
        while(std::getline(lines,line)){auto item=SubJson::parse(line);assert(item["type"]==item["message"]["role"]);++count;}assert(count==2);
        std::string input((std::istreambuf_iterator<char>(std::cin)),std::istreambuf_iterator<char>());assert(input=="LATEST_EXACT\n  user text");
std::cout << R"({"result":"CLAUDE_FIXTURE_REPLY","usage":{"input_tokens":3,"output_tokens":4},"is_error":false})";return 0;}
    // The test executable also acts as the deterministic plugin CLI fixture.
    if (argc > 1 && std::string(argv[1]) == "plugin") {
        std::cout << "Installed " << (argc > 2 ? argv[2] : "") << std::endl;
        return argc > 2 && std::string(argv[2]) == "fail-plugin" ? 9 : 0;
    }
    fs::path testRoot = fs::current_path() / L"tests" / L"results" / L"native-test-data";
    fs::create_directories(testRoot);
    g_dataDir = testRoot.wstring(); g_openCodeProjectDir = testRoot.wstring();
    if(argc>1 && std::string(argv[1])=="--codex-version"){
        std::cout << WideToUtf8(RuntimeCodexExe()) << " " << SubCodexCatalogVersion() << std::endl;
        return 0;
    }
    if(argc>1 && std::string(argv[1])=="--obsidian-desktop"){
        const auto info=ObsidianEndpoint("desktop","{}","");
        assert(info.value("installed",false) && info["vault"].is_object());
        const nlohmann::json args={{"scope","project"},{"vaultId",info["vault"]["id"]},{"query","Dictator"}};
        const auto result=ObsidianEndpoint("search",args.dump(),"");
        assert(result.value("total",0)>0);
        std::cout << "PASS desktop vault discovery and search\n";
        return 0;
    }
    if(argc>1 && std::string(argv[1])=="--gemini-status"){
        const auto status=SubCliStatus("gemini");
        std::cout<<status.dump()<<"\n";
        return status.value("connected",false)?0:1;
    }
    if(argc>1 && std::string(argv[1])=="--gemini-paths"){
        const auto home=testRoot/Utf8ToWide(RandomHex(8));
        for(const auto* name:{L"USERPROFILE",L"LOCALAPPDATA",L"PATH"})SetEnvironmentVariableW(name,home.c_str());
        SetEnvironmentVariableW(L"AGY_BIN",nullptr);
        SetEnvironmentVariableW(L"GEMINI_HOME",nullptr);
        assert(SubCliLogin("gemini").value("needsInstall",false));
        for(auto dir:{home/L".gemini"/L"bin",home/L"agy"/L"bin"}) {
            fs::create_directories(dir);
            assert(WriteTextFileUtf8Atomic((dir/L"agy.exe").wstring(),"fixture"));
            assert(SubProviderCli("gemini")==dir/L"agy.exe");
        }
        std::cout<<"PASS missing CLI prompts for install, current and legacy Gemini paths detected\n";
        return 0;
    }
    if(argc>1 && std::string(argv[1])=="--view-recovery"){
        TestViewRecovery();
        return 0;
    }
    g_openCodeDir = (testRoot / L"opencode").wstring();
    fs::create_directories(fs::path(g_openCodeDir) / L"runtime/node_modules/opencode-ai/bin");
    fs::copy_file(GetModuleDir() + L"\\native-tests.exe", fs::path(g_openCodeDir) / L"runtime/node_modules/opencode-ai/bin/opencode.exe", fs::copy_options::overwrite_existing);
    const std::string config = R"({
      // preserve the structured entry and all unrelated settings
      "model":"test/model",
      "plugin":[{"package":"structured-plugin","options":{"enabled":true,"value":"https://example.test/a,b"}},],
      "mcp":{"test":{"command":["test"]}},
    })";
    WriteTextFileUtf8Atomic(PluginConfigPath(), config);
    std::string error;
    assert(UpdateOpenCodePluginConfig("test-plugin", true, error));
    auto parsed = ParseOpenCodeConfig(ReadTextFileUtf8(PluginConfigPath()));
    assert(parsed["plugin"].size() == 2 && parsed["plugin"][0]["options"]["enabled"] == true);
    assert(parsed["mcp"]["test"]["command"][0] == "test");
    assert(UpdateOpenCodePluginConfig("test-plugin", false, error));
    assert(ReadConfigPluginSpecs().size() == 1);
    assert(PluginSpecError("@scope/plugin@1.2.3").empty());
    assert(PluginSpecError("github:owner/repo#v1").empty());
    assert(!PluginSpecError("--global").empty());
    assert(!PluginSpecError("package name").empty());
    assert(!PluginSpecError("github:owner/repo;calc").empty());
    assert(NormalizePluginSpec("https://github.com/owner/repo.git") == "github:owner/repo");
    std::cout << "PASS JSONC config, structured plugin options and spec validation\n";
    auto installed = nlohmann::json::parse(InstallPluginJson("fixture-plugin", false));
    assert(installed.value("ok", false));
    auto failed = nlohmann::json::parse(InstallPluginJson("fail-plugin", false));
    assert(!failed.value("ok", true));
    assert(ReadTextFileUtf8(PluginConfigPath()).find("fail-plugin") == std::string::npos);
    assert(nlohmann::json::parse(InstallPluginJson("fixture-plugin", true)).value("ok", false));
    std::cout << "PASS CLI install, failure rollback, uninstall and status (isolated fixture)\n";
    auto root = WideToUtf8(testRoot.wstring());
    auto request = [&](const nlohmann::json& args) { auto body=args;body["root"]=root;return WorkspaceTool(body.dump()); };
    assert(request({{"tool","write_file"},{"path","src/test.txt"},{"content","first line"}}).value("ok",false));
    assert(request({{"tool","read_file"},{"path","src/test.txt"}})["content"] == "first line\n");
    assert(request({{"tool","edit_file"},{"path","src/test.txt"},{"old_string","first"},{"new_string","second"}}).value("ok",false));
    assert(!request({{"tool","read_file"},{"path","../outside.txt"}}).value("ok",true));
    assert(request({{"tool","search_files"},{"path","src"},{"query","second"}})["matches"].size()==1);
    assert(request({{"tool","list_dir"},{"path","src"}})["entries"].size()==1);
    assert(request({{"tool","run_command"},{"cmd","echo NATIVE_COMMAND_TEST"}})["output"].get<std::string>().find("NATIVE_COMMAND_TEST")!=std::string::npos);
    std::cout << "PASS native workspace read/write/edit/search/list/command and path containment\n";
    {
        const auto call=[](const char* action,const nlohmann::json& args) {return ObsidianEndpoint(action,args.dump(),"");};
        const auto suffix=Utf8ToWide(RandomHex(8));
        const auto vaultA=testRoot/(L"project-vault-a-"+suffix);
        const auto vaultB=testRoot/(L"project-vault-b-"+suffix);
        fs::create_directories(vaultA/L".obsidian");
        fs::create_directories(vaultB/L".obsidian");
        const auto registry=vaultA/L".obsidian"/L"registry.json";
        nlohmann::json registered;
        registered["vaults"]["real"]["path"]=WideToUtf8(vaultA.wstring());
        registered["vaults"]["stale"]["path"]=WideToUtf8((vaultA/L"missing").wstring());
        assert(WriteTextFileUtf8Atomic(registry.wstring(),registered.dump()));
        const auto discovered=ObsidianDesktopVaults(registry);
        assert(discovered.size()==1 && discovered[0]["desktopId"]=="real");
        const auto a=call("project-connect",{{"path",WideToUtf8(vaultA.wstring())}});
        const auto b=call("project-connect",{{"path",WideToUtf8(vaultB.wstring())}});
        assert(a["ok"]==true && b["ok"]==true && a["vault"]["id"]!=b["vault"]["id"]);
        nlohmann::json plan={{"scope","project"},{"vaultId",a["vault"]["id"]},{"path","Plans/Plan.md"},{"source","user"},
            {"content","# Plan\n- [ ] Verify"},{"create",true}};
        const auto created=call("write",plan);
        assert(created["ok"]==true && fs::is_regular_file(vaultA/L"Plans/Plan.md"));
        assert(call("disconnect",nlohmann::json::object())["connected"]==false);
        assert(call("read",plan)["note"]["content"]==plan["content"]);
        plan["create"]=false;
        plan["version"]=created["note"]["version"];
        assert(WriteTextFileUtf8Atomic((vaultA/L"Plans/Plan.md").wstring(),"# External edit"));
        assert(call("write",plan)["code"]=="conflict");
        plan["vaultId"]=b["vault"]["id"];
        assert(call("read",plan)["code"]=="not_found");
        plan["path"]="../escape.md";
        assert(call("write",plan)["code"]=="path");
        std::cout << "PASS project Obsidian vault isolation, persistence and version conflicts\n";
    }
    assert(!EmbeddedAsset(IDR_TAILWIND).empty() && !EmbeddedAsset(IDR_PDF_WORKER).empty());
    assert(LoadEmbeddedHtml() && g_embeddedHtml.find("projectChatBanner")!=std::string::npos);
    assert(StartLocalHttpServer());
    std::string response; std::string base="http://127.0.0.1:"+std::to_string(g_serverPort);
    assert(HttpText(base+"/projects/test-project","GET","","",response)==200 && response.find("projectChatBanner")!=std::string::npos);
    assert(HttpText(base+"/assets/file-support.js","GET","","",response)==200 && response.find("DictatorFiles")!=std::string::npos);
    const auto desktopProof="X-Dictator-Desktop: "+g_desktopCapability+"\r\nX-Dictator-Profile: "+CurrentDesktopProfile().Version()+"\r\n";
    assert(HttpText(base+"/api/agents/status","GET",desktopProof,"",response)==200 &&
           nlohmann::json::parse(response).at("opencode").value("disabled",false));
    assert(HttpText(base+"/api/ws/info?root="+UrlEncode(root),"GET",desktopProof,"",response)==200 &&
           nlohmann::json::parse(response)["exists"]==true);
    assert(HttpText(base+"/api/ws/tool","POST","Origin: https://untrusted.example\r\nContent-Type: application/json\r\n","{}",response)==403);
    std::cout << "PASS local API rejects foreign browser origins\n";
    const SOCKET quotaServer=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
    sockaddr_in quotaAddress{};
    quotaAddress.sin_family=AF_INET;
    quotaAddress.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    assert(quotaServer!=INVALID_SOCKET&&bind(quotaServer,reinterpret_cast<sockaddr*>(&quotaAddress),sizeof(quotaAddress))==0);
    assert(listen(quotaServer,1)==0);
    int quotaAddressSize=sizeof(quotaAddress);
    assert(getsockname(quotaServer,reinterpret_cast<sockaddr*>(&quotaAddress),&quotaAddressSize)==0);
    std::thread quotaFixture([quotaServer]{
        const auto client=accept(quotaServer,nullptr,nullptr);
        assert(client!=INVALID_SOCKET);
        char buffer[2048]{};
        assert(recv(client,buffer,sizeof(buffer),0)>0);
        const std::string reply="HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n"
            "X-RateLimit-Limit-Requests: 60\r\nX-RateLimit-Reset-Requests: 11s\r\n"
            "Anthropic-RateLimit-Input-Tokens-Remaining: 115\r\nSet-Cookie: fixture=private\r\n\r\n{}";
        assert(send(client,reply.data(),static_cast<int>(reply.size()),0)>0);
        closesocket(client);
        closesocket(quotaServer);
    });
    nlohmann::json quotaHeaders;
    const auto quotaUrl="http://127.0.0.1:"+std::to_string(ntohs(quotaAddress.sin_port))+"/quota";
    assert(HttpText(quotaUrl,"GET","","",response,5000,&quotaHeaders)==200);
    quotaFixture.join();
    assert(quotaHeaders.value("x-ratelimit-limit-requests","")=="60");
    assert(quotaHeaders.value("x-ratelimit-reset-requests","")=="11s");
    assert(quotaHeaders.value("anthropic-ratelimit-input-tokens-remaining","")=="115");
    assert(!quotaHeaders.contains("set-cookie"));
    std::cout << "PASS native proxy captures provider quota headers without forwarding cookies\n";
    RunSubscriptionTests();
    RunRuntimeTests();
    g_running=false;
    std::cout << "PASS native HTTP project route, embedded assets, agent status and workspace info\n";
    return 0;
}
