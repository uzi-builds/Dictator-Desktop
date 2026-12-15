#pragma once
// Only a foreground wake/failure takes a transient, in-memory sample of the
// WebView's own compositor output. Never capture the desktop, retain an image,
// write it to disk, log pixel data, or sample routine 30-second heartbeats.
#include <wincodec.h>
#pragma comment(lib,"windowscodecs.lib")
static bool g_checkPaint=false,g_capturePending=false;
static unsigned g_badFrames=0,g_hungChecks=0,g_recoveryCount=0;
static ULONGLONG g_recoveryWindow=0,g_nextHungOffer=0;
static const UINT WM_APP_CHECK_RELOAD=WM_APP+17;
static bool MainViewHasJobs(){
    std::lock_guard<std::mutex> guard(g_runtimeMutex);
    for(const auto& item:g_runtimeJobs)if(!item.second->finished)return true;
    return false;
}
static bool CanRecoverView() {
    const auto now=GetTickCount64();
    if(!g_recoveryCount||now-g_recoveryWindow>=120000){
        g_recoveryWindow=now;g_recoveryCount=0;
    }
    if(g_recoveryCount>=2)return false;
    ++g_recoveryCount;
    return true;
}
static bool UniformWebViewBody(IStream* stream){
    using Microsoft::WRL::ComPtr;
    if(!stream||FAILED(stream->Seek({},STREAM_SEEK_SET,nullptr)))return false;
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICBitmapScaler> scaled;
    ComPtr<IWICFormatConverter> rgb;
    constexpr UINT w=192,h=96;
    UINT width=0,height=0;
    if(FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory)))||
       FAILED(factory->CreateDecoderFromStream(stream,nullptr,WICDecodeMetadataCacheOnDemand,&decoder))||
       FAILED(decoder->GetFrame(0,&frame))||FAILED(frame->GetSize(&width,&height))||
       width<300||height<180||FAILED(factory->CreateBitmapScaler(&scaled))||
       FAILED(scaled->Initialize(frame.Get(),w,h,WICBitmapInterpolationModeNearestNeighbor))||
       FAILED(factory->CreateFormatConverter(&rgb))||
       FAILED(rgb->Initialize(scaled.Get(),GUID_WICPixelFormat24bppRGB,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom)))return false;
    BYTE sample[w*h*3]{};
    if(FAILED(rgb->CopyPixels(nullptr,w*3,sizeof(sample),sample)))return false;
    // Ignore the title bar: it can paint even when the remaining client is grey.
    const UINT top=std::max<UINT>(9,(40*h+height-1)/height);
    for(UINT y=top;y<h;++y)for(UINT x=0;x<w;++x)for(UINT c=0;c<3;++c){
        int delta=int(sample[3*(y*w+x)+c])-int(sample[3*top*w+c]);
        if(delta>2||delta< -2)return false;
    }
    return true;
}
static constexpr auto kViewHealthScript=LR"js((()=>{
  const visible=node=>!!node&&node.clientWidth>8&&node.clientHeight>8&&
    getComputedStyle(node).visibility!=='hidden'&&getComputedStyle(node).opacity!=='0';
  if(!document.body||!document.body.childElementCount)return 0;
  let ok=!!document.getElementById('mainCanvas') && visible(document.body);
  const frameId=document.body.classList.contains('ultra-active')?'ultraFrame':
    document.body.classList.contains('prism-active')?'prismFrame':'';
  if(frameId){
    const frame=document.getElementById(frameId),doc=frame?.contentDocument;
    ok=ok&&visible(frame)&&visible(doc?.body)&&!!doc.getElementById('promptInput');
  }else{
    ok=ok&&visible(document.getElementById('topBar'))&&visible(document.getElementById('appShellWrap'));
  }
  return ok?1:0;
})())js";
static constexpr auto kViewSafeToReload=LR"js((()=>{
  try{
    if(typeof window.__dictatorCanRestore==='function')return window.__dictatorCanRestore()===true;
    return document.readyState==='complete' && !document.body?.childElementCount;
  }catch{return false;}
})())js";
static void FinishViewProbe(unsigned serial,bool healthy){
    if(serial!=g_viewProbe||!g_probePending)return;
    g_capturePending=false;
    g_hungChecks=0;
    CancelViewProbe();
    if(!MainViewActive())return;
    if(healthy){
        g_badFrames=0;
        g_checkPaint=false;
        ScheduleViewCheck(false,30000);
    }else if(!g_badFrames++){
        // Always try to repair the existing controller before any navigation.
        ScheduleViewCheck(true,2200);
    }else{
        g_badFrames=0;
        PostMessageW(g_mainHwnd,WM_APP_CHECK_RELOAD,g_viewProbe,0);
    }
}
static void StartViewProbe() {
    const unsigned serial=++g_viewProbe;
    g_probePending=true;g_capturePending=false;
    g_probeDeadline=GetTickCount64()+15000;
    SetTimer(g_mainHwnd,VIEW_PROBE_TIMER,15000,nullptr);
    auto callback=Callback<ICoreWebView2ExecuteScriptCompletedHandler>(
        [serial](HRESULT hr,LPCWSTR json)->HRESULT {
            if(serial!=g_viewProbe||FAILED(hr)||!g_webview)return S_OK;
            if(!json||wcscmp(json,L"1")!=0){FinishViewProbe(serial,false);return S_OK;}
            if(g_checkPaint&&MainViewActive()){
                Microsoft::WRL::ComPtr<IStream> stream;
                if(SUCCEEDED(CreateStreamOnHGlobal(nullptr,TRUE,&stream))){
                    auto done=Callback<ICoreWebView2CapturePreviewCompletedHandler>(
                        [serial,stream](HRESULT result)->HRESULT {
                            if(serial==g_viewProbe)FinishViewProbe(serial,FAILED(result)||!UniformWebViewBody(stream.Get()));
                            return S_OK;
                        });
                    g_capturePending=true;
                    if(SUCCEEDED(g_webview->CapturePreview(COREWEBVIEW2_CAPTURE_PREVIEW_IMAGE_FORMAT_PNG,stream.Get(),done.Get())))return S_OK;
                }
            }
            // Capture is optional; unsupported/failed capture is never proof of a fault.
            FinishViewProbe(serial,true);return S_OK;
        });
    g_webview->ExecuteScript(kViewHealthScript,callback.Get());
}
static void CheckViewReload(unsigned serial,bool approved){
    if(!g_webview||!MainViewActive()||serial!=g_viewProbe)return;
    if(MainViewHasJobs()){ScheduleViewCheck(true,30000);return;}
    if(!approved){
        ScheduleViewCheck(false,30000);
        auto cb=Callback<ICoreWebView2ExecuteScriptCompletedHandler>(
            [serial](HRESULT hr,LPCWSTR json)->HRESULT{
                if(serial==g_viewProbe&&SUCCEEDED(hr)&&json&&wcscmp(json,L"true")==0)
                    PostMessageW(g_mainHwnd,WM_APP_CHECK_RELOAD,serial,1);
                return S_OK;
            });
        g_webview->ExecuteScript(kViewSafeToReload,cb.Get());
        return;
    }
    if(!CanRecoverView()){ScheduleViewCheck(false,60000);return;}
    CancelViewProbe();
    g_checkPaint=true;
    // Run the final guard and navigation in one renderer task. A keystroke,
    // pending save or new turn between the first reply and this message wins.
    const std::wstring reload=std::wstring(L"if (")+kViewSafeToReload+L") window.location.reload();";
    if(FAILED(g_webview->ExecuteScript(reload.c_str(),nullptr)))SyncMainView(true);
    ScheduleViewCheck(false,15000);
}
static void ViewProbeTimeout(){
    CancelViewProbe();
    if(!MainViewActive()||!g_webview)return;
    if(g_capturePending){
        // A responsive renderer with a failed preview must never be destroyed.
        g_capturePending=false;
        ScheduleViewCheck(false,30000);return;
    }
    if(!g_hungChecks++){
        ScheduleViewCheck(true,1000);return;
    }
    // A hung renderer cannot vouch for a draft. Do not silently discard work.
    g_hungChecks=0;
    const auto generation=g_viewGeneration;
    if(GetTickCount64()>=g_nextHungOffer&&!MainViewHasJobs()){
        g_nextHungOffer=GetTickCount64()+300000;
        int choice=MessageBoxW(g_mainHwnd,ShellMessage(
            L"Окно не отвечает. Обновить интерфейс? Несохранённые черновики могут пропасть.",
            L"The window is not responding. Refresh the interface? Unsaved drafts may be lost."),
            APP_TITLE,MB_YESNO|MB_DEFBUTTON2|MB_ICONWARNING);
        if(choice==IDYES&&generation==g_viewGeneration&&g_webview&&!MainViewHasJobs()&&CanRecoverView()){
            CancelViewProbe();
            g_checkPaint=true;
            g_webview->Reload();
            ScheduleViewCheck(false,15000);return;
        }
    }
    ScheduleViewCheck(true,30000);
}
