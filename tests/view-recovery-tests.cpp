// Test only: route foreground checks to an isolated hidden HWND. No focus
// changes, real system power changes, renderer termination, or real profiles.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <windows.h>
#include <cassert>
#include <iostream>
static HWND testFocus=nullptr;
static HWND WINAPI FixtureForeground(){return testFocus;}
#define GetForegroundWindow FixtureForeground
#include "../main.cpp"
#undef GetForegroundWindow
int wmain(){
    auto cwd=fs::current_path();
    assert(cwd.filename().wstring().rfind(L"Dictator-Wake-",0)==0);
    g_dataDir=(cwd/L"fixture").wstring();assert(fs::create_directories(g_dataDir));
    g_desktopCapability=DesktopCapability();
    assert(SUCCEEDED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED)));
    g_embeddedHtml=R"html(<!doctype html><meta charset="utf-8">
    <style>body,html{width:100%;height:100%;padding:0;margin:0;background:#26282e}
    #topBar{height:30px;background:#111}#appShellWrap{height:calc(100% - 30px);display:flex}
    #mainCanvas{background:#121212;width:70%;color:white}#ultraFrame{width:100%;height:100%}
    body.blank #appShellWrap{opacity:0.00001}body.ultra-active #appShellWrap{display:none}</style>
    <div id="topBar">Dictator</div><div id="appShellWrap"><main id="mainCanvas">Visible fixture<textarea id="promptInput"></textarea></main></div>
    <script>
    window.count=+(sessionStorage.n||0)+1;sessionStorage.n=count;
    window.__dictatorCanRestore=()=>!window.busy&&!document.getElementById('promptInput').value;
    </script>)html";
    assert(StartLocalHttpServer());
    WNDCLASSW cls{};cls.lpfnWndProc=WndProc;cls.hInstance=GetModuleHandleW(nullptr);
    cls.lpszClassName=L"DictatorWakeTest";assert(RegisterClassW(&cls));
    testFocus=g_mainHwnd=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,cls.lpszClassName,L"",
        WS_POPUP,-20000,-20000,880,640,nullptr,nullptr,cls.hInstance,nullptr);
    assert(g_mainHwnd&&InitWebView2(g_mainHwnd));
    auto wait=[](auto ready){
        auto start=GetTickCount64();
        while(!ready()){
            MSG msg{};
            while(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)){TranslateMessage(&msg);DispatchMessageW(&msg);}
            assert(GetTickCount64()-start<18000);Sleep(10);
        }
    };
    wait([]{return g_webview!=nullptr;});
    auto js=[&](const wchar_t* code){
        std::wstring result;bool done=false;
        auto cb=Callback<ICoreWebView2ExecuteScriptCompletedHandler>([&](HRESULT status,LPCWSTR json)->HRESULT{
            if(SUCCEEDED(status)&&json)result=json;
            done=true;return S_OK;
        });
        assert(SUCCEEDED(g_webview->ExecuteScript(code,cb.Get())));wait([&]{return done;});return result;
    };
    auto settle=[&](int ms){auto start=GetTickCount64();wait([&]{return GetTickCount64()-start>=ms;});};
    auto wake=[&](){
        SendMessageW(g_mainHwnd,WM_TIMER,VIEW_WAKE_TIMER,0);
        wait([]{return !g_probePending;});settle(150);
    };
    auto assertCount=[&](int n){
        wait([&]{return js(L"window.count") == std::to_wstring(n);});
        settle(250);
    };
    assertCount(1);assert(js(kViewHealthScript)==L"1");
    js(L"promptInput.value='draft';window.busy=true");
    SendMessageW(g_mainHwnd,WM_ACTIVATE,WA_INACTIVE,0);
    g_lastInactive=GetTickCount64()-70000;
    SendMessageW(g_mainHwnd,WM_ACTIVATE,WA_ACTIVE,0);assert(g_repaintAfterWake);
    wake();assert(!g_badFrames);assert(js(L"promptInput.value")==L"\"draft\"");
    SendMessageW(g_mainHwnd,WM_SIZE,SIZE_MINIMIZED,0);
    BOOL visible=TRUE;g_webviewController->get_IsVisible(&visible);assert(!visible);
    RECT bounds{};g_webviewController->get_Bounds(&bounds);assert(bounds.right==880&&bounds.bottom==640);
    Microsoft::WRL::ComPtr<ICoreWebView2_3> current;
    if(SUCCEEDED(g_webview->QueryInterface(IID_PPV_ARGS(&current)))){
        bool done=false;
        auto cb=Callback<ICoreWebView2TrySuspendCompletedHandler>([&](HRESULT hr,BOOL ok)->HRESULT{
            std::cout<<"WebView2 TrySuspend success="<<ok<<std::endl;done=true;return S_OK;});
        if(SUCCEEDED(current->TrySuspend(cb.Get())))wait([&]{return done;});
    }
    SendMessageW(g_mainHwnd,WM_SIZE,SIZE_RESTORED,0);
    SendMessageW(g_mainHwnd,WM_POWERBROADCAST,PBT_APMRESUMEAUTOMATIC,0);
    wake();g_webviewController->get_IsVisible(&visible);assert(visible);
    assert(js(L"promptInput.value")==L"\"draft\"");assertCount(1);
    std::cout<<"PASS foreground idle, minimize, restore and resume preserve DOM and draft"<<std::endl;

    // CSS fixture paints a uniform gray body despite a present mainCanvas.
    js(L"document.body.classList.add('blank')");settle(300);
    assert(js(kViewHealthScript)==L"1");
    ScheduleViewCheck(true);wake();assert(g_badFrames==1);
    wake();assertCount(1);assert(g_recoveryCount==0);
    js(L"window.busy=false;promptInput.value=''");settle(100);
    auto job=std::make_shared<RuntimeJob>();job->kind="terminal";
    g_runtimeJobs["test"]=job;
    wake();wake();assertCount(1);assert(g_recoveryCount==0);
    g_runtimeJobs.clear();
    wake();wake();assertCount(2);assert(g_recoveryCount==1);
    std::cout<<"PASS gray compositor body confirmed twice; draft + busy and native terminal defer reload; clean view reloads"<<std::endl;
    js(L"document.body.className='ultra-active';let f=document.createElement('iframe');f.id='ultraFrame';document.body.appendChild(f);");
    assert(js(kViewHealthScript)==L"0");wake();assert(g_badFrames==1);
    js(L"ultraFrame.contentDocument.body.innerHTML='<textarea id=promptInput></textarea>';ultraFrame.contentDocument.body.style.height='90vh'");
    assert(js(kViewHealthScript)==L"1");
    js(L"document.body.className='';ultraFrame.remove()");
    wake();assertCount(2);assert(!g_badFrames);
    // Simulate one stalled callback, never hang or kill a real renderer.
    g_probePending=true;g_capturePending=false;g_probeDeadline=0;
    SendMessageW(g_mainHwnd,WM_TIMER,VIEW_PROBE_TIMER,0);
    assert(g_hungChecks==1);wake();assert(!g_hungChecks);assertCount(2);
    const auto oldSerial=g_viewProbe;
    SendMessageW(g_mainHwnd,WM_ACTIVATE,WA_INACTIVE,0);
    SendMessageW(g_mainHwnd,WM_APP_CHECK_RELOAD,oldSerial,1);assertCount(2);
    SendMessageW(g_mainHwnd,WM_APP_RECOVER_VIEW,g_viewGeneration,COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED);
    assertCount(3);assert(g_recoveryCount==2);
    SendMessageW(g_mainHwnd,WM_APP_RECOVER_VIEW,g_viewGeneration,COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED);
    settle(250);assertCount(3);
    std::cout<<"PASS transient iframe, timeout recheck, stale callback rejected, simulated renderer exit and reload rate limit"<<std::endl;
    current.Reset();
    ReleaseMainView();DestroyWindow(g_mainHwnd);CoUninitialize();
}
