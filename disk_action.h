#pragma once
// Included inside LocalAction; no directory traversal, globbing, shell or permanent delete.
namespace Disk {
struct Item{
    std::wstring path,backup;
    std::string op,content,sha;
    BY_HANDLE_FILE_INFORMATION original{},parent{};
    HANDLE source=INVALID_HANDLE_VALUE; // owned only by the current pass's Handles
};
struct Batch{
    std::wstring drive;
    std::vector<Item> items;
};
static std::string Digest(const std::string& data){
    BYTE sum[32]{};DWORD len=sizeof(sum);
    if(!CryptHashCertificate2(L"SHA256",0,nullptr,reinterpret_cast<const BYTE*>(data.data()),DWORD(data.size()),sum,&len)||len!=sizeof(sum))return {};
    std::string out;
    for(auto byte:sum){out+="0123456789abcdef"[byte>>4];out+="0123456789abcdef"[byte&15];}
    return out;
}
static bool Owned(HANDLE h,PSID sid){
    PSECURITY_DESCRIPTOR sd=nullptr;
    PSID owner=nullptr;
    auto err=GetSecurityInfo(h,SE_FILE_OBJECT,OWNER_SECURITY_INFORMATION,&owner,nullptr,nullptr,nullptr,&sd);
    bool ok=err==ERROR_SUCCESS && owner && EqualSid(sid,owner);
    if(sd)LocalFree(sd);return ok;
}
struct User{
    std::vector<BYTE> storage;
    PSID sid=nullptr;
    User(){
        HANDLE token=nullptr;
        if(!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&token))return;
        DWORD bytes=0;
        GetTokenInformation(token,TokenUser,nullptr,0,&bytes);
        storage.resize(bytes);
        if(bytes && GetTokenInformation(token,TokenUser,storage.data(),bytes,&bytes))
            sid=reinterpret_cast<TOKEN_USER*>(storage.data())->User.Sid;
        CloseHandle(token);
    }
    bool recovery(const std::wstring& where) const {
        if(!sid)return false;
        SECURITY_DESCRIPTOR sd{};
        std::vector<BYTE> buf(sizeof(ACL)+sizeof(ACCESS_ALLOWED_ACE)+GetLengthSid(sid));
        PACL acl=reinterpret_cast<PACL>(buf.data());
        if(!InitializeAcl(acl,DWORD(buf.size()),ACL_REVISION)||
           !AddAccessAllowedAceEx(acl,ACL_REVISION,OBJECT_INHERIT_ACE|CONTAINER_INHERIT_ACE,FILE_ALL_ACCESS,sid)||
           !InitializeSecurityDescriptor(&sd,SECURITY_DESCRIPTOR_REVISION)||
           !SetSecurityDescriptorDacl(&sd,TRUE,acl,FALSE)||
           !SetSecurityDescriptorControl(&sd,SE_DACL_PROTECTED,SE_DACL_PROTECTED))return false;
        SECURITY_ATTRIBUTES sa{sizeof(sa),&sd,FALSE};
        return CreateDirectoryW(where.c_str(),&sa)!=FALSE;
    }
};
static bool Under(const std::wstring& path,const std::wstring& root){
    return !root.empty() && (Eq(path,root)|| (path.size()>root.size()&&Eq(path.substr(0,root.size()+1),root+L"\\")));
}
static bool Sensitive(std::wstring text){
    for(auto& c:text){
        if(c>=L'A'&&c<=L'Z')c+=L'a'-L'A';
        if(c>=L'А'&&c<=L'Я')c+=L'а'-L'А';
    }
    for(auto pattern:{L"password",L"passwd",L"passphrase",L"credential",L"secret",L"private",L"token",L"key",L"cookie",L"login",L"vault",L"wallet",L"auth",L"парол",L"ключ",L"секрет",L"токен",L"dictator recovery",L"profiles-v1",L"system32",L"startup",L"appdata",L"node_modules",L"onedrive"})
        if(text.find(pattern)!=text.npos)return true;
    return false;
}
static bool Text(const std::string& content){
    if(content.empty())return true;
    if(!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,content.data(),int(content.size()),nullptr,0))return false;
    for(unsigned char c:content)if(c<32&&c!='\n'&&c!='\r'&&c!='\t')return false;
    for(auto prefix:{"-----BEGIN ","Bearer ","sk-","ghp_","github_pat_","AKIA","password=","password:","api_key","apiKey","client_secret","access_token","refresh_token","\"secret\"","\"password\""})
        if(content.find(prefix)!=content.npos)return false;
    return true;
}
static bool Local(const std::wstring& drive){
    if(drive.size()!=2||drive[0]<L'A'||drive[0]>L'Z'||drive[1]!=L':')return false;
    wchar_t device[512]{},type[64]{};auto root=drive+L"\\";
    return QueryDosDeviceW(drive.c_str(),device,512) && std::wstring(device).rfind(L"\\Device\\HarddiskVolume",0)==0 &&
        GetDriveTypeW(root.c_str())==DRIVE_FIXED &&
        GetVolumeInformationW(root.c_str(),nullptr,0,nullptr,nullptr,nullptr,type,64) && Eq(type,L"NTFS");
}
static std::wstring Volume(const std::wstring& drive){
    wchar_t guid[128]{};
    if(!Local(drive)||!GetVolumeNameForVolumeMountPointW((drive+L"\\").c_str(),guid,128))return {};
    return guid;
}
struct Grant{
    DesktopProfileScope profile;
    std::wstring drive,volume;
    std::string model,token;
    ULONGLONG until=0;
};
static bool Ordinary(DWORD attrs){
    return !(attrs&(FILE_ATTRIBUTE_SYSTEM|FILE_ATTRIBUTE_HIDDEN|FILE_ATTRIBUTE_REPARSE_POINT|
            FILE_ATTRIBUTE_OFFLINE|FILE_ATTRIBUTE_ENCRYPTED|FILE_ATTRIBUTE_TEMPORARY|0x00400000u));
}
static bool Same(const BY_HANDLE_FILE_INFORMATION& a,const BY_HANDLE_FILE_INFORMATION& b){
    return a.dwVolumeSerialNumber==b.dwVolumeSerialNumber && a.nFileIndexLow==b.nFileIndexLow &&
        a.nFileIndexHigh==b.nFileIndexHigh && CompareFileTime(&a.ftCreationTime,&b.ftCreationTime)==0;
}
static const char* Check(Batch& batch,Handles& keep,bool commit){
    if(!Local(batch.drive))return "invalid_drive";
    User user;
    if(!user.sid)return "protected_path";
    const auto home=Known(FOLDERID_Profile);
    if(home.empty())return "protected_path";
    const auto profiles=fs::path(home).parent_path().wstring();
    for(auto& item:batch.items){
        const auto& path=item.path;
        const auto parent=fs::path(path).parent_path().wstring();
        if((Under(path,profiles)||Under(path,batch.drive+L"\\Users"))&&!Under(path,home))return "protected_path";
        for(auto id:{&FOLDERID_Windows,&FOLDERID_ProgramFiles,&FOLDERID_ProgramFilesX86,&FOLDERID_ProgramData,
                     &FOLDERID_RoamingAppData,&FOLDERID_LocalAppData,&FOLDERID_Public,&FOLDERID_Startup,&FOLDERID_CommonStartup})
            if(Under(path,Known(*id)))return "protected_path";
        // Check every directory in order so an intermediate redirect is never followed.
        for(size_t i=3;;){
            size_t end=parent.find(L'\\',i);
            auto folder=parent.substr(0,end);
            if(!keep.pin(folder,true,end==parent.npos))return "invalid_path";
            auto h=keep.handles.back();
            BY_HANDLE_FILE_INFORMATION info{};
            if(!GetFileInformationByHandle(h,&info) || !Ordinary(info.dwFileAttributes))return "protected_path";
            if(!Eq(home,folder)&&GetFileAttributesW((folder+L"\\NTUSER.DAT").c_str())!=INVALID_FILE_ATTRIBUTES)return "protected_path";
            if(end==parent.npos){
                if(!Owned(h,user.sid))return "protected_path";
                if(commit&&!Same(info,item.parent))return "stale_file";
                item.parent=info;break;
            }
            i=end+1;
        }
        if(item.op=="create"){
            if(GetFileAttributesW(path.c_str())!=INVALID_FILE_ATTRIBUTES)return "file_exists";
            if(GetLastError()!=ERROR_FILE_NOT_FOUND)return "invalid_path";
            continue;
        }
        HANDLE h=CreateFileW(path.c_str(),GENERIC_READ|READ_CONTROL|DELETE,0,nullptr,OPEN_EXISTING,
                            FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_SEQUENTIAL_SCAN,nullptr);
        if(h==INVALID_HANDLE_VALUE)return "file_unavailable";
        keep.handles.push_back(h);
        BY_HANDLE_FILE_INFORMATION info{};wchar_t actual[512]{};
        auto n=GetFinalPathNameByHandleW(h,actual,512,FILE_NAME_NORMALIZED|VOLUME_NAME_DOS);
        if(!n||n>=512||!Eq(actual,L"\\\\?\\"+path)||!GetFileInformationByHandle(h,&info)||
           !Ordinary(info.dwFileAttributes)||(info.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_READONLY))||
           info.nNumberOfLinks!=1||info.nFileSizeHigh||info.nFileSizeLow>1048576||GetFileType(h)!=FILE_TYPE_DISK||!Owned(h,user.sid))return "protected_path";
        std::string data(info.nFileSizeLow,0);DWORD got=0;
        if(!ReadFile(h,data.data(),DWORD(data.size()),&got,nullptr)||got!=data.size()||!Text(data))return "protected_path";
        auto sha=Digest(data);
        if(sha.empty())return "file_unavailable";
        if(commit&&(!Same(info,item.original)||info.nFileSizeLow!=item.original.nFileSizeLow||
            CompareFileTime(&info.ftLastWriteTime,&item.original.ftLastWriteTime)!=0||sha!=item.sha))return "stale_file";
        item.original=info;item.sha=sha;
        item.source=commit?h:INVALID_HANDLE_VALUE;
    }
    return nullptr;
}
static const char* Parse(const Json& r,Batch& batch,std::string& open,const DesktopProfileScope& profile){
    for(auto& el:r.items())if(el.key()!="target"&&el.key()!="open"&&el.key()!="drive"&&el.key()!="operations")return "invalid_request";
    open=r.value("open",std::string());
    if(!open.empty()&&open!="browser"&&open!="settings"&&open!="bluetooth"&&open!="visual_studio"&&
       open!="vscode"&&open!="explorer"&&open!="notepad"&&open!="calculator")return "invalid_request";
    batch.drive=Utf8ToWide(r.value("drive",std::string()));
    if(!Local(batch.drive))return "invalid_drive";
    if(!r.contains("operations")||!r.at("operations").is_array()||r.at("operations").empty()||r.at("operations").size()>4)return "invalid_operations";
    size_t bytes=0;
    for(const auto& row:r.at("operations")){
        if(!row.is_object()||!row.contains("path")||!row.at("path").is_string()||!row.contains("op")||!row.at("op").is_string())return "invalid_operations";
        Item item;
        item.op=row.at("op").get<std::string>();
        if(item.op=="recycle"){
            if(row.size()!=2)return "invalid_operations";
        }else{
            if((item.op!="create"&&item.op!="replace")||row.size()!=3||!row.contains("content")||!row.at("content").is_string())return "invalid_operations";
            item.content=row.at("content").get<std::string>();
            if((bytes+=item.content.size())>32768||!Text(item.content))return "invalid_operations";
        }
        item.path=Utf8ToWide(row.at("path").get<std::string>());
        auto& path=item.path;
        if(path.rfind(batch.drive+L"\\",0)!=0||path.size()>200||path.find(L'\\',3)==path.npos||
           path.find_first_of(L"/<>|\"?*")!=path.npos||path.find(L'\0')!=path.npos||path.find(L':',2)!=path.npos)return "invalid_path";
        for(size_t i=3;;){
            size_t end=path.find(L'\\',i);
            auto component=path.substr(i,end-i);
            if(Sensitive(component))return "protected_path";
            if(end==path.npos){if(!PlainFile(component))return "invalid_path";break;}
            if(!Name(component))return "invalid_path";
            i=end+1;
        }
        for(const auto& other:batch.items)if(Eq(other.path,path))return "invalid_operations";
        if(item.op!="create"){
            auto token=DesktopCapability();
            auto scope=Digest(WideToUtf8(profile.name));
            if(token.size()!=64||scope.empty())return "backup_failed";
            auto folder=L"Dictator Recovery "+Utf8ToWide(scope.substr(0,8)+"-"+token.substr(0,16));
            item.backup=(fs::path(path).parent_path()/folder/fs::path(path).filename()).wstring();
        }
        batch.items.push_back(std::move(item));
    }
    return nullptr;
}
static Json Backup(const Item& item){return {{"path",WideToUtf8(item.path)},{"backup",WideToUtf8(item.backup)}};}
static bool MoveOriginal(const Item& item){
    const DWORD len=DWORD(item.backup.size()*sizeof(wchar_t));
    std::vector<BYTE> buffer(sizeof(FILE_RENAME_INFO)+len);
    auto info=reinterpret_cast<FILE_RENAME_INFO*>(buffer.data());
    info->ReplaceIfExists=FALSE;info->RootDirectory=nullptr;info->FileNameLength=len;
    memcpy(info->FileName,item.backup.data(),len);
    return SetFileInformationByHandle(item.source,FileRenameInfo,info,DWORD(buffer.size()))!=FALSE;
}
static bool Apply(const Batch& batch,Handles& keep,const DesktopProfileScope& profile,Json& result){
    User user;
    result["completed"]=Json::array();result["backups"]=Json::array();result["partial"]=false;
    auto fail=[&](const char* reason){result["error"]=reason;result["ok"]=false;return false;};
    for(auto& item:batch.items){
        if(!ProfileSessionValid(profile))return fail("profile_changed");
        Json done={{"op",item.op},{"path",WideToUtf8(item.path)}};
        if(!item.backup.empty()){
            const auto directory=fs::path(item.backup).parent_path().wstring();
            if(!user.recovery(directory))return fail("backup_failed");
            result["partial"]=true;
            if(!keep.pin(directory)||!MoveOriginal(item))return fail("backup_failed");
            done["backup"]=WideToUtf8(item.backup);
            result["backups"].push_back(Backup(item));
        }
        if(item.op!="recycle"){
            HANDLE h=CreateFileW(item.path.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,
                                 FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
            if(h==INVALID_HANDLE_VALUE)return fail("write_failed");
            keep.handles.push_back(h);result["partial"]=true;
            DWORD written=0;
            if(!WriteFile(h,item.content.data(),DWORD(item.content.size()),&written,nullptr)||
               written!=item.content.size()||!FlushFileBuffers(h))return fail("write_failed");
        }
        result["completed"].push_back(done);
    }
    result["partial"]=false;
    return true;
}

static Json Routine(const DesktopProfileScope& profile,Grant& grant,const Json& r){
    if(grant.token.empty()||!r.contains("grant")||r.at("grant")!=grant.token)return Error("grant_expired");
    if(r.size()==2&&r.value("target","")=="disk_revoke"){
        grant=Grant{};return {{"ok",true}};
    }
    if(!r.contains("model") || r.at("model")!=grant.model || r.value("drive","")!=WideToUtf8(grant.drive) ||
       Volume(grant.drive)!=grant.volume){
        grant=Grant{};return Error("grant_expired");
    }
    if(r.value("target","")!="disk_task"||!r.value("open","").empty())return Error("review_required");
    auto request=r;request.erase("grant");request.erase("model");
    Batch batch;
    std::string open;
    if(auto error=Parse(request,batch,open,profile))return Error(error);
    for(const auto& item:batch.items){
        auto ext=fs::path(item.path).extension().wstring();
        if(item.op!="create"||(!Eq(ext,L".txt")&&!Eq(ext,L".md")))return Error("review_required");
    }
    Handles keep;
    if(auto error=Check(batch,keep,false))return Error(error);
    if(grant.until<=GetTickCount64() || Volume(grant.drive)!=grant.volume)return Error("grant_expired");
    Json result={{"ok",true},{"opened",false}};
    if(Apply(batch,keep,profile,result))result["autoCompleted"]=true;
    return result;
}
}
