// Independent WebView2 pages for the workspace browser. All calls run on the UI thread.
#include <wrl.h>
#include <map>
using Microsoft::WRL::ComPtr;
using Microsoft::WRL::Callback;
struct BrowserPage {
    std::string id, url, title, error, createRequest;
    ComPtr<ICoreWebView2Controller> controller;
    ComPtr<ICoreWebView2> view;
    RECT bounds{};
    bool closed=false, creating=false, visible=false, loading=false;
};
static std::map<std::string,std::shared_ptr<BrowserPage>> g_browserPages;
static ComPtr<ICoreWebView2Environment> g_browserEnvironment;
static CreateWV2EnvFunc g_browserCreateEnvironment=nullptr;
static bool g_browserEnvironmentPending=false, g_browserClosing=false;
static std::string g_browserVisible;
static unsigned long long g_browserEpoch = 0;
static void BrowserSend(nlohmann::json value){
    if(!g_webview||g_browserClosing||g_browserEpoch!=CurrentDesktopProfile().epoch)return;
    value["kind"]="dictator.browser";
    const auto json=Utf8ToWide(value.dump(-1,' ',false,nlohmann::json::error_handler_t::replace));
    g_webview->PostWebMessageAsJson(json.c_str());
}
static bool BrowserAllowedUrl(const std::string& value){
    if(value.size()>16384||value.find_first_of("\r\n\t")!=std::string::npos)return false;
    auto wide=Utf8ToWide(value);URL_COMPONENTS parts{};parts.dwStructSize=sizeof(parts);
    parts.dwHostNameLength=parts.dwUserNameLength=parts.dwPasswordLength=(DWORD)-1;
    if(!WinHttpCrackUrl(wide.c_str(),0,0,&parts))return false;
    if(parts.nScheme!=INTERNET_SCHEME_HTTP&&parts.nScheme!=INTERNET_SCHEME_HTTPS)return false;
    if(parts.dwUserNameLength||parts.dwPasswordLength||!parts.dwHostNameLength)return false;
    // Do not expose the privileged app port or an existing unscoped legacy bridge.
    return parts.nPort != g_serverPort && !LegacyBridgePort(parts.nPort);
}
static void BrowserReply(const std::string& request,bool ok,const std::string& error=""){
    if(!request.empty())BrowserSend({{"requestId",request},{"ok",ok},{"error",error}});
}
static void BrowserState(const std::shared_ptr<BrowserPage>& page){
    if(page->closed||!page->view)return;
    LPWSTR text=nullptr;BOOL back=FALSE,forward=FALSE;
    if(SUCCEEDED(page->view->get_Source(&text))&&text){page->url=WideToUtf8(text);CoTaskMemFree(text);text=nullptr;}
    if(SUCCEEDED(page->view->get_DocumentTitle(&text))&&text){page->title=WideToUtf8(text);CoTaskMemFree(text);}
    page->view->get_CanGoBack(&back);page->view->get_CanGoForward(&forward);
    BrowserSend({{"event","state"},{"id",page->id},{"url",page->url},{"title",page->title},{"loading",page->loading},{"canGoBack",!!back},{"canGoForward",!!forward},{"error",page->error}});
}
static void BrowserHideAll(){g_browserVisible.clear();for(auto& [id,page]:g_browserPages){page->visible=false;if(page->controller)page->controller->put_IsVisible(FALSE);}}
static void BrowserCloseAll(){g_browserClosing=true;BrowserHideAll();for(auto& [id,page]:g_browserPages){page->closed=true;if(page->controller)page->controller->Close();}g_browserPages.clear();g_browserEnvironment.Reset();}
static void BrowserEnsureProfile() {
    const auto epoch=CurrentDesktopProfile().epoch;
    if(epoch==g_browserEpoch)return;
    BrowserHideAll();
    for(auto& [id,page]:g_browserPages){
        page->closed=true;
        if(page->controller)page->controller->Close();
    }
    g_browserPages.clear();
    g_browserEnvironment.Reset();
    g_browserEnvironmentPending=false;
    g_browserEpoch=epoch;
}
static void BrowserCreatePage(const std::shared_ptr<BrowserPage>& page){
    if(!g_browserEnvironment||page->creating||page->closed||page->controller)return;
    page->creating=true;std::weak_ptr<BrowserPage> weak=page;
    const HRESULT started=g_browserEnvironment->CreateCoreWebView2Controller(g_mainHwnd,Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>([weak](HRESULT result,ICoreWebView2Controller* controller)->HRESULT{
        auto p=weak.lock();if(!p||p->closed||g_browserClosing){if(controller)controller->Close();return S_OK;}
        p->creating=false;
        if(FAILED(result)||!controller){BrowserReply(p->createRequest,false,"Could not create workspace browser");p->createRequest.clear();return S_OK;}
        p->controller=controller;controller->get_CoreWebView2(&p->view);controller->put_IsVisible(FALSE);
        ComPtr<ICoreWebView2Settings> settings;if(SUCCEEDED(p->view->get_Settings(&settings))){settings->put_IsWebMessageEnabled(FALSE);settings->put_AreHostObjectsAllowed(FALSE);settings->put_IsStatusBarEnabled(FALSE);}
        EventRegistrationToken token{};
        p->view->add_NavigationStarting(Callback<ICoreWebView2NavigationStartingEventHandler>([weak](ICoreWebView2*,ICoreWebView2NavigationStartingEventArgs* args)->HRESULT{
            auto p=weak.lock();if(!p||p->closed)return S_OK;LPWSTR uri=nullptr;args->get_Uri(&uri);const auto value=uri?WideToUtf8(uri):"";CoTaskMemFree(uri);
            if(!BrowserAllowedUrl(value)){args->put_Cancel(TRUE);p->error="Only HTTP/HTTPS websites outside the Dictator app origin are allowed";BrowserState(p);return S_OK;}
            p->loading=true;p->error.clear();BrowserState(p);return S_OK;
        }).Get(),&token);
        p->view->add_NavigationCompleted(Callback<ICoreWebView2NavigationCompletedEventHandler>([weak](ICoreWebView2*,ICoreWebView2NavigationCompletedEventArgs* args)->HRESULT{
            auto p=weak.lock();if(!p||p->closed)return S_OK;BOOL success=FALSE;args->get_IsSuccess(&success);p->loading=false;
            if(!success){COREWEBVIEW2_WEB_ERROR_STATUS error;args->get_WebErrorStatus(&error);if(error!=COREWEBVIEW2_WEB_ERROR_STATUS_OPERATION_CANCELED)p->error="Navigation failed ("+std::to_string((int)error)+")";}
            BrowserState(p);return S_OK;
        }).Get(),&token);
        p->view->add_SourceChanged(Callback<ICoreWebView2SourceChangedEventHandler>([weak](ICoreWebView2*,ICoreWebView2SourceChangedEventArgs*)->HRESULT{if(auto p=weak.lock())BrowserState(p);return S_OK;}).Get(),&token);
        p->view->add_HistoryChanged(Callback<ICoreWebView2HistoryChangedEventHandler>([weak](ICoreWebView2*,IUnknown*)->HRESULT{if(auto p=weak.lock())BrowserState(p);return S_OK;}).Get(),&token);
        p->view->add_DocumentTitleChanged(Callback<ICoreWebView2DocumentTitleChangedEventHandler>([weak](ICoreWebView2*,IUnknown*)->HRESULT{if(auto p=weak.lock())BrowserState(p);return S_OK;}).Get(),&token);
        p->view->add_NewWindowRequested(Callback<ICoreWebView2NewWindowRequestedEventHandler>([weak](ICoreWebView2*,ICoreWebView2NewWindowRequestedEventArgs* args)->HRESULT{
            args->put_Handled(TRUE);auto p=weak.lock();if(!p||p->closed)return S_OK;LPWSTR uri=nullptr;args->get_Uri(&uri);auto value=uri?WideToUtf8(uri):"";CoTaskMemFree(uri);
            if(BrowserAllowedUrl(value))p->view->Navigate(Utf8ToWide(value).c_str());return S_OK;
        }).Get(),&token);
        BrowserReply(p->createRequest,true);p->createRequest.clear();BrowserState(p);return S_OK;
    }).Get());
    if(FAILED(started)){page->creating=false;BrowserReply(page->createRequest,false,"Could not start workspace browser");page->createRequest.clear();}
}
static void BrowserEnsureEnvironment(){
    if(g_browserEnvironment){for(auto& [id,page]:g_browserPages)BrowserCreatePage(page);return;}
    if(g_browserEnvironmentPending)return;
    if(!g_browserCreateEnvironment)throw std::runtime_error("WebView2 browser is unavailable");
    const auto scope=CurrentDesktopProfile();
    if(scope.epoch!=g_browserEpoch)return;
    const auto directory=scope.Directory()+L"\\BrowserWebView2";
    std::error_code ec;
    fs::create_directories(scope.Directory(),ec);
    if(ec)throw std::runtime_error("Could not initialize browser profile");
    g_browserEnvironmentPending=true;
    const auto hr=g_browserCreateEnvironment(nullptr,directory.c_str(),nullptr,Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>([epoch=scope.epoch](HRESULT result,ICoreWebView2Environment* environment)->HRESULT{
        if(g_browserClosing||epoch!=g_browserEpoch||epoch!=CurrentDesktopProfile().epoch)return S_OK;
        g_browserEnvironmentPending=false;
        if(SUCCEEDED(result)&&environment){g_browserEnvironment=environment;for(auto& [id,page]:g_browserPages)BrowserCreatePage(page);}
        else for(auto& [id,page]:g_browserPages){BrowserReply(page->createRequest,false,"Could not initialize browser profile");page->createRequest.clear();}
        return S_OK;
    }).Get());
    if(FAILED(hr)){g_browserEnvironmentPending=false;throw std::runtime_error("Could not initialize browser environment");}
}
static void BrowserCommand(const nlohmann::json& args){
    const auto request=args.value("requestId","");
    try{
        BrowserEnsureProfile();
        if(args.value("profileVersion","")!=CurrentDesktopProfile().Version())return;
        const auto action=args.value("action","");if(action=="hide"){BrowserHideAll();BrowserReply(request,true);return;}
        const auto id=args.value("id","");if(id.empty()||id.size()>100)throw std::runtime_error("Invalid browser tab");
        auto found=g_browserPages.find(id);
        if(action=="create"){
            if(found!=g_browserPages.end()){auto page=found->second;if(page->controller){BrowserReply(request,true);return;}if(!page->creating&&page->createRequest.empty()){page->createRequest=request;BrowserEnsureEnvironment();return;}throw std::runtime_error("Browser tab is starting");}
            if(g_browserPages.size()>=12)throw std::runtime_error("Close a browser tab first");
            auto page=std::make_shared<BrowserPage>();page->id=id;page->createRequest=request;g_browserPages[id]=page;BrowserEnsureEnvironment();return;
        }
        if(found==g_browserPages.end())throw std::runtime_error("Browser tab no longer exists");auto page=found->second;
        if(action=="close"){page->closed=true;if(page->controller)page->controller->Close();if(g_browserVisible==id)g_browserVisible.clear();g_browserPages.erase(id);BrowserReply(request,true);return;}
        if(!page->controller||!page->view)throw std::runtime_error("Browser tab is not ready");
        if(action=="layout"){
            BrowserHideAll();if(args.value("visible",false)){
                RECT client{};GetClientRect(g_mainHwnd,&client);const auto rect=args.value("bounds",nlohmann::json::object());
                const int x=std::clamp(rect.value("x",0),0,(int)client.right),y=std::clamp(rect.value("y",0),0,(int)client.bottom);
                page->bounds={x,y,std::clamp(x+std::clamp(rect.value("width",0),0,10000),x,(int)client.right),std::clamp(y+std::clamp(rect.value("height",0),0,10000),y,(int)client.bottom)};
                page->visible=page->bounds.right>x&&page->bounds.bottom>y;page->controller->put_Bounds(page->bounds);page->controller->put_IsVisible(page->visible);if(page->visible)g_browserVisible=id;
            }
        }else if(action=="navigate"){
            const auto url=args.value("url","");if(!BrowserAllowedUrl(url))throw std::runtime_error("Use an HTTP/HTTPS address outside Dictator");page->error.clear();if(FAILED(page->view->Navigate(Utf8ToWide(url).c_str())))throw std::runtime_error("Could not navigate to the website");
        }else if(action=="back")page->view->GoBack();else if(action=="forward")page->view->GoForward();else if(action=="reload")page->view->Reload();else if(action=="stop")page->view->Stop();else if(action=="focus")page->controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);else throw std::runtime_error("Unknown browser action");
        BrowserReply(request,true);BrowserState(page);
    }catch(const std::exception& e){BrowserReply(request,false,e.what());}
}
static const wchar_t* BrowserBridgeScript=LR"JS((()=>{
 if(window.top!==window||!window.chrome?.webview)return;
 const host=window.chrome.webview,pending=new Map(),listeners=new Set();let serial=0;
 host.addEventListener('message',event=>{const data=event.data;if(data?.kind!=='dictator.browser')return;const waiter=pending.get(data.requestId);if(waiter){clearTimeout(waiter.timer);pending.delete(data.requestId);data.ok?waiter.resolve(data):waiter.reject(Error(data.error));}if(data.event)for(const listener of listeners)listener(data);});
 Object.defineProperty(window,'dictatorBrowserNative',{value:Object.freeze({call(action,args={}){return new Promise((resolve,reject)=>{const requestId='browser-'+(++serial),timer=setTimeout(()=>{pending.delete(requestId);reject(Error('Browser request timed out'));},30000);pending.set(requestId,{resolve,reject,timer});host.postMessage({...args,kind:'dictator.browser',action,requestId,profileVersion:window.__dictatorProfileVersion||''});});},subscribe(listener){listeners.add(listener);return()=>listeners.delete(listener);}})});
})();)JS";
static void BrowserInstallBridge(){
    EventRegistrationToken token{};
    g_webview->add_WebMessageReceived(Callback<ICoreWebView2WebMessageReceivedEventHandler>([](ICoreWebView2*,ICoreWebView2WebMessageReceivedEventArgs* args)->HRESULT{
        LPWSTR source=nullptr,json=nullptr;args->get_Source(&source);const auto origin=L"http://127.0.0.1:"+std::to_wstring(g_serverPort)+L"/";
        const bool trusted=source&&std::wstring(source).rfind(origin,0)==0;CoTaskMemFree(source);if(!trusted)return S_OK;
        if(SUCCEEDED(args->get_WebMessageAsJson(&json))&&json){try{auto message=nlohmann::json::parse(WideToUtf8(json));if(message.value("kind","")=="dictator.browser")BrowserCommand(message);}catch(...){}CoTaskMemFree(json);}return S_OK;
    }).Get(),&token);
    g_webview->AddScriptToExecuteOnDocumentCreated(BrowserBridgeScript,nullptr);
}
