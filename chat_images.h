// Read and store raster attachments for the local chat UI.
#pragma comment(lib, "uuid.lib")
struct ChatImage {
    const char* status="404 Not Found";
    const char* type="application/json";
    std::string body=R"({"error":"missing"})";
};
static constexpr size_t kChatImageLimit=16u*1024u*1024u;
static ChatImage ImageFailure(const char* status,const char* code) {
    return {status,"application/json",nlohmann::json{{"error",code}}.dump()};
}
static const char* ChatImageType(const std::string& bytes) {
    if(bytes.size()>=24 && bytes.compare(0,8,"\x89PNG\r\n\x1a\n",8)==0 && bytes.compare(12,4,"IHDR")==0)
        return "image/png";
    if(bytes.size()>=4 && bytes.compare(0,3,"\xff\xd8\xff",3)==0) return "image/jpeg";
    if(bytes.size()>=12 && bytes.compare(0,4,"RIFF")==0 && bytes.compare(8,4,"WEBP")==0) return "image/webp";
    if(bytes.size()>=13 && (bytes.compare(0,6,"GIF87a")==0 || bytes.compare(0,6,"GIF89a")==0)) return "image/gif";
    return nullptr;
}

static bool ChatImageLocalPath(const fs::path& path) {
    const auto drive=path.root_name().wstring();
    return drive.size()==2 && drive[1]==L':' && path.is_absolute() &&
        path.wstring().find(L':',2)==std::wstring::npos &&
        GetDriveTypeW(path.root_path().c_str())==DRIVE_FIXED;
}
static bool ChatImageInFolder(const fs::path& path,const fs::path& folder) {
    if(!ChatImageLocalPath(folder))return false;
    auto part=path.begin();
    for(const auto& parent:folder){
        if(part==path.end() || _wcsicmp(part->c_str(),parent.c_str())!=0)return false;
        ++part;
    }
    return part!=path.end();
}
static bool ChatImageCommonOutput(const fs::path& path) {
    for(const KNOWNFOLDERID* id:{&FOLDERID_Downloads,&FOLDERID_Desktop,&FOLDERID_Pictures}){
        PWSTR folder=nullptr;
        if(FAILED(SHGetKnownFolderPath(*id,KF_FLAG_DONT_VERIFY,nullptr,&folder)))continue;
        const bool inside=ChatImageInFolder(path,fs::path(folder).lexically_normal());
        CoTaskMemFree(folder);
        if(inside)return true;
    }
    PWSTR profile=nullptr;
    if(FAILED(SHGetKnownFolderPath(FOLDERID_Profile,KF_FLAG_DONT_VERIFY,nullptr,&profile)))return false;
    const bool generated=ChatImageInFolder(path,fs::path(profile)/L".codex"/L"generated_images");
    CoTaskMemFree(profile);
    return generated;
}
static bool ChatImageFresh(const FILETIME& time,const nlohmann::json& args) {
    ULARGE_INTEGER value{};
    value.LowPart=time.dwLowDateTime;
    value.HighPart=time.dwHighDateTime;
    constexpr uint64_t epoch=116444736000000000ull;
    if(value.QuadPart<epoch)return false;
    const auto ms=static_cast<int64_t>((value.QuadPart-epoch)/10000);
    const auto started=args.value("startedAt",int64_t{0}), finished=args.value("finishedAt",int64_t{0});
    const auto now=std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    return started>0 && finished>=started && finished<=now+2000 &&
           ms>=started-2000 && ms<=finished+2000;
}
static ChatImage ReadChatImage(const std::string& json) {
    try {
        const auto profile = RequestDesktopProfile();
        const auto args=nlohmann::json::parse(json);
        const auto id=args.value("id","");
        const bool stored=!id.empty();
        auto root=fs::path(Utf8ToWide(args.value("root",""))).lexically_normal();
        const auto raw=args.value("path","");
        if(raw.size()>32768 || raw.find('\0')!=std::string::npos)return ImageFailure("400 Bad Request","path");
        auto path=fs::path(Utf8ToWide(raw));
        if(stored) {
            if(id.size()!=32 || id.find_first_not_of("0123456789abcdef")!=std::string::npos)
                return ImageFailure("400 Bad Request","path");
            path=fs::path(profile.Directory())/L"chat-images"/Utf8ToWide(id);
        } else {
            const auto ext=path.extension().wstring();
            if(_wcsicmp(ext.c_str(),L".png") && _wcsicmp(ext.c_str(),L".jpg") &&
                 _wcsicmp(ext.c_str(),L".jpeg") && _wcsicmp(ext.c_str(),L".webp") &&
                 _wcsicmp(ext.c_str(),L".gif"))return ImageFailure("415 Unsupported Media Type","format");
            if(!path.is_absolute()){
                if(path.has_root_path() || !ChatImageLocalPath(root))return ImageFailure("403 Forbidden","permission");
                path=root/path;
            }
        }
        path=path.lexically_normal();
        if(!ChatImageLocalPath(path))return ImageFailure("403 Forbidden","path");
        const bool approved=stored || args.value("approved",false) || ChatImageInFolder(path,root);
        const bool output= !approved && args.contains("startedAt") && ChatImageCommonOutput(path);
        if(!approved && !output)return ImageFailure("403 Forbidden","permission");

        // Refuse redirected paths before opening. Only raster files on a local disk are read.
        fs::path ancestor;
        for(const auto& part:path){
            ancestor/=part;
            if(ancestor==path.root_name())continue;
            const DWORD flags=GetFileAttributesW(ancestor.c_str());
            if(flags==INVALID_FILE_ATTRIBUTES)return ImageFailure("404 Not Found","missing");
            if(flags&FILE_ATTRIBUTE_REPARSE_POINT)return ImageFailure("403 Forbidden","path");
        }
        struct ImageHandle {
            HANDLE value;
            ~ImageHandle(){if(value!=INVALID_HANDLE_VALUE)CloseHandle(value);}
        };
        ImageHandle file{CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
            nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_SEQUENTIAL_SCAN,nullptr)};
        if(file.value==INVALID_HANDLE_VALUE)return ImageFailure("404 Not Found","missing");
        BY_HANDLE_FILE_INFORMATION info{};
        if(GetFileType(file.value)!=FILE_TYPE_DISK || !GetFileInformationByHandle(file.value,&info) ||
            info.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))
            return ImageFailure("403 Forbidden","path");
        wchar_t finalPath[32768]{};
        const auto finalLength=GetFinalPathNameByHandleW(file.value,finalPath,32768,FILE_NAME_NORMALIZED|VOLUME_NAME_DOS);
        if(!finalLength || finalLength>=32768 || wcsncmp(finalPath,L"\\\\?\\",4)!=0 ||
           _wcsicmp(finalPath+4,path.c_str())!=0)return ImageFailure("403 Forbidden","path");
        if(!approved && !ChatImageFresh(info.ftLastWriteTime,args))return ImageFailure("403 Forbidden","permission");
        if(info.nFileSizeHigh || info.nFileSizeLow>kChatImageLimit+(stored?65536u:0u))return ImageFailure("413 Content Too Large","size");
        std::string bytes(info.nFileSizeLow,'\0');
        DWORD count=0;
        if(!ReadFile(file.value,bytes.data(),info.nFileSizeLow,&count,nullptr))return ImageFailure("404 Not Found","missing");
        bytes.resize(count);
        if (stored) {
            DATA_BLOB input{count,reinterpret_cast<BYTE*>(bytes.data())},
                      entropy=DesktopProfileEntropy(profile),output{};
            if(!CryptUnprotectData(&input,nullptr,&entropy,nullptr,nullptr,
                                   CRYPTPROTECT_UI_FORBIDDEN,&output))
                return ImageFailure("404 Not Found","missing");
            bytes.assign(reinterpret_cast<const char*>(output.pbData),output.cbData);
            SecureZeroMemory(output.pbData,output.cbData);
            LocalFree(output.pbData);
            if(bytes.size()>kChatImageLimit)return ImageFailure("413 Content Too Large","size");
        }
        const auto type=ChatImageType(bytes);
        if(!type)return ImageFailure("415 Unsupported Media Type","format");
        return {"200 OK",type,std::move(bytes)};
    } catch(...) {
        return ImageFailure("400 Bad Request","path");
    }
}
static ChatImage StoreChatImage(const std::string& bytes) {
    if(bytes.size()>kChatImageLimit)return ImageFailure("413 Content Too Large","size");
    const auto type=ChatImageType(bytes);
    if(!type)return ImageFailure("415 Unsupported Media Type","format");
    GUID guid{};
    if(FAILED(CoCreateGuid(&guid)))return ImageFailure("500 Internal Server Error","storage");
    constexpr char digits[]="0123456789abcdef";
    std::string id;
    for(size_t i=0;i<sizeof(guid);++i){
        const auto byte=reinterpret_cast<unsigned char*>(&guid)[i];
        id.push_back(digits[byte>>4]);
        id.push_back(digits[byte&15]);
    }
    const auto profile = RequestDesktopProfile();
    DATA_BLOB input{static_cast<DWORD>(bytes.size()),reinterpret_cast<BYTE*>(const_cast<char*>(bytes.data()))},
              entropy=DesktopProfileEntropy(profile),output{};
    if(!CryptProtectData(&input,L"Dictator chat image",&entropy,nullptr,nullptr,
                         CRYPTPROTECT_UI_FORBIDDEN,&output))
        return ImageFailure("500 Internal Server Error","storage");
    const std::string sealed(reinterpret_cast<const char*>(output.pbData),output.cbData);
    LocalFree(output.pbData);
    std::error_code ec;
    const auto folder=fs::path(profile.Directory())/L"chat-images";
    fs::create_directories(folder,ec);
    if(ec)return ImageFailure("500 Internal Server Error","storage");
    const auto target=folder/Utf8ToWide(id);
    const HANDLE file=CreateFileW(target.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(file==INVALID_HANDLE_VALUE)return ImageFailure("500 Internal Server Error","storage");
    DWORD count=0;
    const bool success=WriteFile(file,sealed.data(),static_cast<DWORD>(sealed.size()),&count,nullptr) && count==sealed.size();
    CloseHandle(file);
    if(!success){fs::remove(target,ec);return ImageFailure("500 Internal Server Error","storage");}
    return {"200 OK","application/json",nlohmann::json{{"id",id},{"mime",type}}.dump()};
}
