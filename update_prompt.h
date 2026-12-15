#pragma once
#include <windows.h>
#include <string>

namespace UpdatePrompt {
struct Theme {
    COLORREF surface, text, muted, line, action, onAction, focus;
    static Theme palette(bool light){
        if(light)return {RGB(249,250,253),RGB(22,28,40),RGB(73,85,105),RGB(191,203,220),RGB(34,75,180),RGB(255,255,255),RGB(35,90,189)};
        return {RGB(16,19,26),RGB(238,243,250),RGB(174,184,203),RGB(64,74,92),RGB(46,91,197),RGB(255,255,255),RGB(155,191,255)};
    }
};
struct Dialog {
    HWND owner, cancel=nullptr, yes=nullptr;
    bool ru,light,high=false;
    std::wstring version;
    Theme colors;
    HBRUSH bg=nullptr;
    HFONT title=nullptr, body=nullptr, medium=nullptr;
    UINT dpi=96;
    int px(int n)const{return MulDiv(n,dpi,96);}
    const wchar_t* t(const wchar_t* r,const wchar_t* e)const{return ru?r:e;}
    ~Dialog(){if(bg)DeleteObject(bg);if(title)DeleteObject(title);if(body)DeleteObject(body);if(medium)DeleteObject(medium);}
};
static void place(HWND dlg,Dialog& d){
    RECT own{},bounds{};GetWindowRect(d.owner,&own);
    MONITORINFO mi{sizeof(mi)};
    if(GetMonitorInfoW(MonitorFromWindow(d.owner,MONITOR_DEFAULTTONEAREST),&mi))bounds=mi.rcWork;
    else SystemParametersInfoW(SPI_GETWORKAREA,0,&bounds,0);
    RECT client{0,0,d.px(464),d.px(221)};
    AdjustWindowRectExForDpi(&client,DWORD(GetWindowLongPtrW(dlg,GWL_STYLE)),FALSE,DWORD(GetWindowLongPtrW(dlg,GWL_EXSTYLE)),d.dpi);
    const int w=client.right-client.left,ht=client.bottom-client.top;
    const auto clamp=[](int n,int min,int max){if(max<min)return min;return n<min?min:n>max?max:n;};
    const int x=clamp(int(own.left+(own.right-own.left-w)/2),int(bounds.left),int(bounds.right)-w);
    const int y=clamp(int(own.top+(own.bottom-own.top-ht)/2),int(bounds.top),int(bounds.bottom)-ht);
    SetWindowPos(dlg,nullptr,x,y,w,ht,SWP_NOZORDER|SWP_NOACTIVATE);
}
static HWND control(HWND dlg,Dialog& d,const wchar_t* type,const wchar_t* label,DWORD style,int id,int x,int y,int w,int h,HFONT font){
    auto hctl=CreateWindowExW(0,type,label,WS_CHILD|WS_VISIBLE|style,d.px(x),d.px(y),d.px(w),d.px(h),dlg,
        reinterpret_cast<HMENU>(INT_PTR(id)),GetModuleHandleW(nullptr),nullptr);
    if(hctl&&font)SendMessageW(hctl,WM_SETFONT,WPARAM(font),FALSE);
    return hctl;
}
static INT_PTR CALLBACK procedure(HWND dlg,UINT msg,WPARAM wp,LPARAM lp){
    auto* p=reinterpret_cast<Dialog*>(GetWindowLongPtrW(dlg,DWLP_USER));
    if(msg==WM_INITDIALOG){
        p=reinterpret_cast<Dialog*>(lp);SetWindowLongPtrW(dlg,DWLP_USER,LONG_PTR(p));auto& d=*p;
        d.dpi=GetDpiForWindow(dlg);if(!d.dpi)d.dpi=96;
        HIGHCONTRASTW hc{sizeof(hc)};
        d.high=SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(hc),&hc,0)&&(hc.dwFlags&HCF_HIGHCONTRASTON);
        if(d.high)d.colors={GetSysColor(COLOR_WINDOW),GetSysColor(COLOR_WINDOWTEXT),GetSysColor(COLOR_WINDOWTEXT),
            GetSysColor(COLOR_WINDOWTEXT),GetSysColor(COLOR_HIGHLIGHT),GetSysColor(COLOR_HIGHLIGHTTEXT),GetSysColor(COLOR_HIGHLIGHT)};
        else if(auto dwm=LoadLibraryW(L"dwmapi.dll")){
            using Setter=HRESULT(WINAPI*)(HWND,DWORD,LPCVOID,DWORD);
            if(auto set=reinterpret_cast<Setter>(GetProcAddress(dwm,"DwmSetWindowAttribute"))){
                BOOL dark=!d.light; DWORD round=2;
                set(dlg,20,&dark,sizeof(dark));set(dlg,33,&round,sizeof(round));
                set(dlg,35,&d.colors.surface,sizeof(COLORREF));set(dlg,36,&d.colors.text,sizeof(COLORREF));
            }
            FreeLibrary(dwm);
        }
        d.bg=CreateSolidBrush(d.colors.surface);
        const auto font=[&](int n,int weight){return CreateFontW(-d.px(n),0,0,0,weight,FALSE,FALSE,FALSE,
            DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Segoe UI");};
        d.title=font(22,FW_SEMIBOLD);d.body=font(15,FW_NORMAL);d.medium=font(14,FW_SEMIBOLD);
        auto htitle=control(dlg,d,L"STATIC",d.t(L"Установить обновление?",L"Install update?"),SS_LEFT,100,24,20,416,30,d.title);
        const std::wstring version=L"Dictator "+d.version;
        auto hver=control(dlg,d,L"STATIC",version.c_str(),SS_LEFT,101,24,59,416,25,d.medium);
        auto hdesc=control(dlg,d,L"STATIC",d.t(L"Сохраните работу перед установкой. Dictator проверит скачанный файл и перезапустится после обновления.",
            L"Save your work before installing. Dictator will verify the downloaded file and restart after the update."),SS_LEFT,102,24,91,416,66,d.body);
        d.cancel=control(dlg,d,L"BUTTON",d.t(L"Отмена",L"Cancel"),WS_TABSTOP|BS_OWNERDRAW,IDCANCEL,164,159,94,37,d.medium);
        d.yes=control(dlg,d,L"BUTTON",d.t(L"Скачать и установить",L"Download and install"),WS_TABSTOP|BS_OWNERDRAW,IDOK,268,159,172,37,d.medium);
        if(!d.bg||!htitle||!hver||!hdesc||!d.title||!d.body||!d.medium||!d.cancel||!d.yes){EndDialog(dlg,-1);return TRUE;}
        place(dlg,d);
        SendMessageW(dlg,DM_SETDEFID,IDCANCEL,0);SetFocus(d.cancel);
        return FALSE;
    }
    if(!p)return FALSE;
    auto& d=*p;
    switch(msg){
    case WM_CTLCOLORDLG:return reinterpret_cast<INT_PTR>(d.bg);
    case WM_CTLCOLORSTATIC:{
        auto dc=reinterpret_cast<HDC>(wp);
        SetBkMode(dc,TRANSPARENT);
        SetTextColor(dc,GetDlgCtrlID(reinterpret_cast<HWND>(lp))==102?d.colors.muted:d.colors.text);
        return reinterpret_cast<INT_PTR>(d.bg);
    }
    case WM_DRAWITEM:{
        auto* item=reinterpret_cast<DRAWITEMSTRUCT*>(lp);
        if(!item||item->CtlType!=ODT_BUTTON)return FALSE;
        const bool primary=item->CtlID==IDOK, pressed=(item->itemState&ODS_SELECTED)!=0;
        const bool focussed=(item->itemState&ODS_FOCUS)!=0;
        auto dc=item->hDC;RECT box=item->rcItem;
        FillRect(dc,&box,d.bg);
        const COLORREF face=primary?d.colors.action:pressed?d.colors.line:d.colors.surface;
        HBRUSH brush=CreateSolidBrush(face);
        HPEN pen=CreatePen(PS_SOLID,d.px(focussed?2:1),focussed?d.colors.focus:primary?d.colors.action:d.colors.line);
        if(brush&&pen){
            HGDIOBJ ob=SelectObject(dc,brush),op=SelectObject(dc,pen);
            RoundRect(dc,box.left+1,box.top+1,box.right-1,box.bottom-1,d.px(14),d.px(14));
            SelectObject(dc,op);SelectObject(dc,ob);
        }
        if(pen)DeleteObject(pen);if(brush)DeleteObject(brush);
        const auto font=SelectObject(dc,d.medium);
        SetBkMode(dc,TRANSPARENT);SetTextColor(dc,primary?d.colors.onAction:d.colors.text);
        wchar_t label[80]{};GetWindowTextW(item->hwndItem,label,80);
        if(pressed)OffsetRect(&box,0,1);
        DrawTextW(dc,label,-1,&box,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);
        SelectObject(dc,font);
        return TRUE;
    }
    case WM_COMMAND:
        if(LOWORD(wp)==IDCANCEL){EndDialog(dlg,IDCANCEL);return TRUE;}
        if(LOWORD(wp)==IDOK&&HIWORD(wp)==BN_CLICKED){
            if(reinterpret_cast<HWND>(lp)==d.yes){EndDialog(dlg,IDOK);return TRUE;}
            if(GetFocus()==d.yes){EndDialog(dlg,IDOK);return TRUE;}
            EndDialog(dlg,IDCANCEL);return TRUE;
        }
        return FALSE;
    case WM_CLOSE:EndDialog(dlg,IDCANCEL);return TRUE;
    }
    return FALSE;
}
// The modal button is still a native consent boundary on the signed update path.
static bool confirm(HWND owner,const std::wstring& ver,bool light,bool ru){
    if(!IsWindow(owner))return false;
    struct alignas(DWORD) Template { DLGTEMPLATE header; WORD menu, cls; wchar_t caption[32]; };
    static_assert(offsetof(Template,menu)==sizeof(DLGTEMPLATE),"dialog trailer layout");
    Template in{};
    in.header.style=WS_POPUP|WS_CAPTION|WS_SYSMENU|DS_MODALFRAME|DS_CENTER;
    in.header.dwExtendedStyle=WS_EX_DLGMODALFRAME;
    in.header.cx=240;in.header.cy=110;
    const wchar_t* caption=ru?L"Обновление Dictator":L"Dictator update";
    lstrcpynW(in.caption,caption,32);
    Dialog d{owner,nullptr,nullptr,ru,light,false,ver,Theme::palette(light)};
    return DialogBoxIndirectParamW(GetModuleHandleW(nullptr),&in.header,owner,procedure,LPARAM(&d))==IDOK;
}
}
