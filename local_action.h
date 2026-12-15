#pragma once
#include <aclapi.h>
#include <wintrust.h>
#include <softpub.h>
#pragma comment(lib,"wintrust.lib")
#pragma comment(lib,"crypt32.lib")

// One pending native approval, not a generic desktop tool or command endpoint.
// Same local capability and profile guards as /api/state, checked again at commit.
namespace LocalAction {
using Json=nlohmann::json;
static Json Error(const char* reason){return {{"ok",false},{"error",reason}};}
static bool Eq(const std::wstring& a,const std::wstring& b){
    return CompareStringOrdinal(a.data(),int(a.size()),b.data(),int(b.size()),TRUE)==CSTR_EQUAL;
}
static bool Name(const std::wstring& s){
    if(s.empty()||s.size()>64||s.front()==L' '||s.back()==L' '||s.front()==L'-')return false;
    for(auto c:s)if(!((c>=L'a'&&c<=L'z')||(c>=L'A'&&c<=L'Z')||(c>=L'0'&&c<=L'9')||
        (c>=L'А'&&c<=L'я')||c==L'Ё'||c==L'ё'||c==L'_'||c==L'-'||c==L' '))return false;
    for(const auto word:{L"CON",L"PRN",L"AUX",L"NUL",L"Startup",L"AppData",L"Windows",L"ProgramData",L"Program Files"})if(Eq(s,word))return false;
    return !(s.size()==4 && s[3]>=L'0' && s[3]<=L'9' && (Eq(s.substr(0,3),L"COM")||Eq(s.substr(0,3),L"LPT")));
}
static bool PlainFile(const std::wstring& name){
    auto dot=name.find(L'.');
    if(dot==name.npos||!Name(name.substr(0,dot)))return false;
    for(auto ext:{L".txt",L".md",L".cs",L".cpp",L".py",L".js",L".css",L".html",L".json"})
        if(Eq(name.substr(dot),ext)){
            if(Eq(ext,L".json"))for(auto reserved:{L"package",L"tasks",L"extensions",L"launch",L"settings",L"tsconfig",L"jsconfig",L"global",L"project",L"CMakePresets",L"CMakeUserPresets"})
                if(Eq(name.substr(0,dot),reserved))return false;
            return true;
        }
    return false;
}
static std::wstring Known(REFKNOWNFOLDERID id){
    PWSTR p=nullptr;
    if(FAILED(SHGetKnownFolderPath(id,KF_FLAG_DONT_VERIFY,nullptr,&p)))return {};
    std::wstring result(p);CoTaskMemFree(p);return result;
}
struct Handles{
    std::vector<HANDLE> handles;
    Handles()=default;
    Handles(const Handles&)=delete;
    ~Handles(){for(auto h:handles)CloseHandle(h);}
    bool pin(const std::wstring& path,bool dir=true,bool readOwner=false){
        auto h=CreateFileW(path.c_str(),dir?(FILE_READ_ATTRIBUTES|(readOwner?READ_CONTROL:0)):GENERIC_READ,
            FILE_SHARE_READ|(dir?FILE_SHARE_WRITE:0),nullptr,OPEN_EXISTING,
            FILE_FLAG_OPEN_REPARSE_POINT|(dir?FILE_FLAG_BACKUP_SEMANTICS:0),nullptr);
        if(h==INVALID_HANDLE_VALUE)return false;
        handles.push_back(h);
        BY_HANDLE_FILE_INFORMATION info{};wchar_t actual[512]{};
        auto n=GetFinalPathNameByHandleW(h,actual,512,FILE_NAME_NORMALIZED|VOLUME_NAME_DOS);
        return n && n<512 && Eq(actual,L"\\\\?\\"+path) && GetFileType(h)==FILE_TYPE_DISK &&
            GetFileInformationByHandle(h,&info) && bool(info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)==dir &&
            !(info.dwFileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_OFFLINE|0x00400000u));
    }
    bool tree(const std::wstring& dir){
        if(dir.size()<4||dir.size()>240||dir[1]!=L':'||dir[2]!=L'\\'||!iswalpha(dir[0])||
            dir.find(L':',2)!=dir.npos||dir.find_first_of(L"/\"<>|*?")!=dir.npos||dir.find(L'\0')!=dir.npos||
            GetDriveTypeW(dir.substr(0,3).c_str())!=DRIVE_FIXED)return false;
        for(size_t start=3;;){
            size_t end=dir.find(L'\\',start);
            auto segment=dir.substr(start,end-start);
            if(segment.empty()||segment.back()==L'.'||segment.back()==L' '||!pin(dir.substr(0,end)))return false;
            if(end==dir.npos)return true;
            start=end+1;
        }
    }
};
static std::wstring Resolve(const std::wstring& dest){
    for(auto pair:{std::make_pair(L"desktop",&FOLDERID_Desktop),std::make_pair(L"documents",&FOLDERID_Documents),
                   std::make_pair(L"downloads",&FOLDERID_Downloads)}){
        auto path=Known(*pair.second);
        if(path.empty())continue;
        if(dest==pair.first||Eq(dest,path))return path;
        if(dest.size()>path.size() && Eq(dest.substr(0,path.size()+1),path+L"\\")){
            size_t i=path.size()+1;
            for(;;){
                auto j=dest.find(L'\\',i);
                if(!Name(dest.substr(i,j-i)))return {};
                if(j==dest.npos)return dest;
                i=j+1;
            }
        }
    }
    return {};
}
// Accept only standard installed Microsoft IDE paths and an offline verified publisher.
static bool MicrosoftSigned(const std::wstring& path,HANDLE file){
    WINTRUST_FILE_INFO info{};info.cbStruct=sizeof(info);info.pcwszFilePath=path.c_str();info.hFile=file;
    WINTRUST_DATA data{};data.cbStruct=sizeof(data);data.dwUIChoice=WTD_UI_NONE;data.dwUnionChoice=WTD_CHOICE_FILE;
    data.pFile=&info;data.dwStateAction=WTD_STATEACTION_VERIFY;
    data.dwProvFlags=WTD_CACHE_ONLY_URL_RETRIEVAL|WTD_REVOCATION_CHECK_NONE;
    GUID action=WINTRUST_ACTION_GENERIC_VERIFY_V2;
    bool ok=false;
    if(WinVerifyTrust(nullptr,&action,&data)==ERROR_SUCCESS){
        auto provider=WTHelperProvDataFromStateData(data.hWVTStateData);
        auto signer=provider?WTHelperGetProvSignerFromChain(provider,0,FALSE,0):nullptr;
        if(signer&&signer->csCertChain&&signer->pasCertChain[0].pCert){
            wchar_t publisher[256]{};
            CertGetNameStringW(signer->pasCertChain[0].pCert,CERT_NAME_SIMPLE_DISPLAY_TYPE,0,nullptr,publisher,256);
            ok=wcscmp(publisher,L"Microsoft Corporation")==0;
        }
    }
    data.dwStateAction=WTD_STATEACTION_CLOSE;WinVerifyTrust(nullptr,&action,&data);
    return ok;
}
static std::wstring Executable(const std::string& id,Handles& keep){
    if(id.empty()||id=="settings"||id=="bluetooth"||id=="browser")return {};
    std::vector<std::wstring> candidates;
    if(id=="visual_studio"){
        const auto root=Known(FOLDERID_ProgramFiles);
        if(root.empty())return {};
        for(auto version:{L"18",L"2022"})for(auto edition:{L"Community",L"Professional",L"Enterprise"})
            candidates.push_back(root+L"\\Microsoft Visual Studio\\"+version+L"\\"+edition+L"\\Common7\\IDE\\devenv.exe");
    }else if(id=="vscode"){
        for(auto root:{Known(FOLDERID_ProgramFiles),Known(FOLDERID_UserProgramFiles)})
            if(!root.empty())candidates.push_back(root+L"\\Microsoft VS Code\\Code.exe");
    }else{
        const wchar_t* exe=id=="notepad"?L"notepad.exe":id=="calculator"?L"calc.exe":id=="explorer"?L"explorer.exe":nullptr;
        if(!exe)return {};
        wchar_t root[MAX_PATH]{};
        UINT n=id=="explorer"?GetSystemWindowsDirectoryW(root,MAX_PATH):GetSystemDirectoryW(root,MAX_PATH);
        if(!n||n>=MAX_PATH)return {};
        candidates.push_back(std::wstring(root)+L"\\"+exe);
    }
    for(auto& path:candidates){
        if(keep.tree(fs::path(path).parent_path().wstring())&&keep.pin(path,false)&&
            ((id!="visual_studio"&&id!="vscode")||MicrosoftSigned(path,keep.handles.back())))return path;
    }
    return {};
}
#include "disk_action.h"
struct Plan{
    Disk::Batch disk;
    Disk::Grant scope;
    ULONGLONG until=0;
    DesktopProfileScope profile;
    std::string target,open,id;
    std::wstring dest,folder,exe;
    Json files=Json::array();
};
static const char* Check(Plan& p,Handles& keep,bool commit){
    if(p.target=="disk_task")if(auto error=Disk::Check(p.disk,keep,commit))return error;
    if(!p.folder.empty()){
        const auto parent=Resolve(p.dest);
        if(parent.empty())return "invalid_destination";
        if(!Eq(parent,fs::path(p.folder).parent_path().wstring())||!keep.tree(parent))return "desktop_unavailable";
        if(GetFileAttributesW(p.folder.c_str())!=INVALID_FILE_ATTRIBUTES)return "project_exists";
        if(GetLastError()!=ERROR_FILE_NOT_FOUND)return "invalid_destination";
    }
    const auto exe=Executable(p.open,keep);
    if(!p.open.empty()&&p.open!="settings"&&p.open!="bluetooth"&&p.open!="browser"&&
       (exe.empty()||(commit&&!Eq(exe,p.exe))))return p.open=="visual_studio"?"visual_studio_unavailable":"app_unavailable";
    p.exe=exe;return nullptr;
}
static bool Launch(const Plan& p){
    if(p.open.empty()||p.open=="browser")return true;
    if(p.open=="settings"||p.open=="bluetooth"){
        const wchar_t* page=p.open=="settings"?L"ms-settings:":L"ms-settings:bluetooth";
        return reinterpret_cast<INT_PTR>(ShellExecuteW(g_mainHwnd,L"open",page,nullptr,nullptr,SW_SHOWNORMAL))>32;
    }
    if(p.exe.empty())return false;
    std::wstring args=L"\""+p.exe+L"\"";
    if(!p.folder.empty())args+=L" \""+p.folder+L"\""; // validated new folder only, never a source file
    STARTUPINFOW start{};start.cb=sizeof(start);
    PROCESS_INFORMATION process{};
    if(!CreateProcessW(p.exe.c_str(),args.data(),nullptr,nullptr,FALSE,0,nullptr,
        fs::path(p.exe).parent_path().c_str(),&start,&process))return false;
    CloseHandle(process.hThread);CloseHandle(process.hProcess);return true;
}
static const char* WriteNew(const Plan& p,Handles& keep){
    if(!CreateDirectoryW(p.folder.c_str(),nullptr))return GetLastError()==ERROR_ALREADY_EXISTS?"project_exists":"write_failed";
    if(!keep.pin(p.folder))return "write_failed";
    Handles created;
    for(const auto& item:p.files){
        auto path=p.folder+L"\\"+Utf8ToWide(item.at("name").get<std::string>());
        const auto& content=item.at("content").get_ref<const std::string&>();
        auto file=CreateFileW(path.c_str(),GENERIC_WRITE|DELETE,0,nullptr,CREATE_NEW,
                              FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
        if(file!=INVALID_HANDLE_VALUE)created.handles.push_back(file);
        DWORD written=0;
        if(file==INVALID_HANDLE_VALUE||!WriteFile(file,content.data(),DWORD(content.size()),&written,nullptr)||
           written!=content.size()||!FlushFileBuffers(file)){
            // Roll back only our own new file handles, never delete an existing or replaced path.
            FILE_DISPOSITION_INFO remove{TRUE};
            for(auto h:created.handles)SetFileInformationByHandle(h,FileDispositionInfo,&remove,sizeof(remove));
            return "write_failed";
        }
    }
    return nullptr;
}
static const char* Parse(const Json& r,Plan& p){
    if(!r.contains("target")||!r.at("target").is_string())return "invalid_request";
    p.target=r.at("target").get<std::string>();
    if(p.target=="disk_grant"){
        if(r.size()!=3||!r.contains("drive")||!r.contains("model")||!r.at("model").is_string()||!r.at("drive").is_string())return "invalid_request";
        p.scope.profile=p.profile;p.scope.drive=Utf8ToWide(r.at("drive").get<std::string>());
        p.scope.model=r.at("model").get<std::string>();
        if(p.scope.model.empty()||p.scope.model.size()>512||p.scope.model.find_first_of("\r\n\t")!=std::string::npos||p.scope.model.find(char(0))!=std::string::npos)return "invalid_request";
        p.scope.volume=Disk::Volume(p.scope.drive);
        return p.scope.volume.empty()?"invalid_drive":nullptr;
    }
    if(p.target=="disk_task")return Disk::Parse(r,p.disk,p.open,p.profile);
    const bool preset=p.target=="visual_studio_project";
    if(!preset&&p.target!="create_files"){
        if(r.size()!=1)return "invalid_request";
        for(auto id:{"browser","notepad","calculator","explorer","settings","bluetooth","visual_studio","vscode"})
            if(p.target==id){p.open=id;return nullptr;}
        return "invalid_request";
    }
    for(const auto& entry:r.items()){
        auto& k=entry.key();
        if(k!="target"&&k!="project"&&(preset||(k!="files"&&k!="open"&&k!="destination")))return "invalid_request";
    }
    const auto project=Utf8ToWide(r.value("project",preset?std::string("HelloWorld"):std::string()));
    if(!Name(project))return "invalid_project";
    p.dest=Utf8ToWide(r.value("destination",std::string("desktop")));
    const auto parent=Resolve(p.dest);
    if(parent.empty())return "invalid_destination";
    p.folder=parent+L"\\"+project;
    if(p.folder.size()>230)return "invalid_destination";
    if(preset){
        p.open="visual_studio";
        p.files.push_back({{"name","HelloWorld.csproj"},{"content",
            "<Project Sdk=\"Microsoft.NET.Sdk\">\n  <PropertyGroup>\n    <OutputType>Exe</OutputType>\n    <TargetFramework>net8.0</TargetFramework>\n  </PropertyGroup>\n</Project>\n"}});
        p.files.push_back({{"name","Program.cs"},{"content","System.Console.WriteLine(\"Hello, World!\");\n"}});
    }else{
        p.open=r.value("open",std::string());
        if(!p.open.empty()&&p.open!="explorer"&&p.open!="visual_studio"&&p.open!="vscode")return "invalid_request";
        if(r.contains("files")){
            const auto& items=r.at("files");
            if(!items.is_array()||items.size()>8)return "invalid_files";
            size_t bytes=0;
            for(const auto& item:items){
                if(!item.is_object()||item.size()!=2||!item.contains("name")||!item.contains("content")||
                    !item.at("name").is_string()||!item.at("content").is_string())return "invalid_files";
                auto name=Utf8ToWide(item.at("name").get<std::string>());
                const auto& content=item.at("content").get_ref<const std::string&>();
                if(!PlainFile(name)||p.folder.size()+name.size()+1>250||
                   (bytes+=content.size())>32768||content.find('\0')!=content.npos)return "invalid_files";
                for(const auto& added:p.files)
                    if(Eq(name,Utf8ToWide(added.at("name").get<std::string>())))return "invalid_files";
                p.files.push_back(item);
            }
        }
    }
    return nullptr;
}
// A new preview supersedes the older preview. Decision consumes it before any side effect.
static Json Request(const DesktopProfileScope& profile,bool prepare,const std::string& body,bool routine=false){
    static std::mutex guard;
    static Plan pending;
    static Disk::Grant grant;
    std::lock_guard<std::mutex> serial(guard);
    if(!ProfileSessionValid(profile))return Error("profile_changed");
    if(pending.until<=GetTickCount64()||pending.profile.epoch!=profile.epoch||pending.profile.name!=profile.name)
        pending=Plan{};
    if(grant.until<=GetTickCount64()||grant.profile.epoch!=profile.epoch||grant.profile.name!=profile.name)grant=Disk::Grant{};
    if(body.size()>((prepare||routine)?210000:128))return Error("invalid_request");
    const auto r=Json::parse(body,nullptr,false);
    if(!r.is_object())return Error("invalid_request");
    if(routine)return Disk::Routine(profile,grant,r);
    if(prepare){
        pending=Plan{};
        Plan next;next.profile=profile;
        if(auto error=Parse(r,next))return Error(error);
        Handles keep;
        if(auto error=Check(next,keep,false))return Error(error);
        if(!ProfileSessionValid(profile))return Error("profile_changed");
        next.id=DesktopCapability();
        if(next.id.empty())return Error("unavailable");
        next.until=GetTickCount64()+120000;
        Json reply={{"ok",true},{"id",next.id},{"target",next.target},{"open",next.open}};
        if(next.target=="disk_grant"){
            grant=Disk::Grant{};
            reply["model"]=next.scope.model;reply["drive"]=WideToUtf8(next.scope.drive);
        }
        if(next.target=="disk_task"){
            reply["drive"]=WideToUtf8(next.disk.drive);reply["operations"]=r.at("operations");
            reply["backups"]=Json::array();
            for(const auto& item:next.disk.items)if(!item.backup.empty())reply["backups"].push_back(Disk::Backup(item));
        }
        if(!next.folder.empty()){
            reply["path"]=WideToUtf8(next.folder);
            reply["contents"]=next.files;
            reply["files"]=Json::array();
            for(auto& f:next.files)reply["files"].push_back(f.at("name"));
        }
        pending=std::move(next);return reply;
    }
    if(r.size()!=2||!r.contains("id")||!r.at("id").is_string()||!r.contains("allow")||!r.at("allow").is_boolean())return Error("invalid_request");
    if(pending.id.empty()||pending.id!=r.at("id"))return Error("expired");
    auto plan=std::move(pending);pending=Plan{};
    if(!r.at("allow").get<bool>())return Error("cancelled");
    Handles keep;
    if(auto error=Check(plan,keep,true))return Error(error);
    if(GetTickCount64()>=plan.until)return Error("expired");
    if(!ProfileSessionValid(profile))return Error("profile_changed");
    Json result={{"ok",true},{"opened",false}};
    if(plan.target=="disk_grant"){
        if(plan.scope.volume!=Disk::Volume(plan.scope.drive))return Error("invalid_drive");
        plan.scope.token=DesktopCapability();if(plan.scope.token.empty())return Error("unavailable");
        plan.scope.until=GetTickCount64()+1800000;grant=std::move(plan.scope);
        return {{"ok",true},{"drive",WideToUtf8(grant.drive)},{"model",grant.model},{"grant",grant.token},{"expiresIn",1800}};
    }
    if(plan.target=="disk_task"&&!Disk::Apply(plan.disk,keep,profile,result))return result;
    if(!plan.folder.empty()){
        if(auto error=WriteNew(plan,keep))return Error(error);
        result["path"]=result["workspace"]=WideToUtf8(plan.folder);
    }
    if(!plan.open.empty()){
        if(!ProfileSessionValid(profile)||!Launch(plan)){
            result["ok"]=false;result["error"]=ProfileSessionValid(profile)?"open_failed":"profile_changed";
            if(plan.target=="disk_task")result["partial"]=true;
            return result;
        }
        if(plan.open=="browser")result["opened"]="panel";
        else result["opened"]=true;
    }
    return result;
}
}
