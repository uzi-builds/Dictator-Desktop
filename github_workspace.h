// Read-only association of one existing local checkout with a GitHub URL.
// Never invokes Git, expands local config directives, loads tokens, or fetches a repository.
static std::string GitHubLower(std::string value) {
    for(char& c:value)if(c>='A'&&c<='Z')c=static_cast<char>(c-'A'+'a');
    return value;
}

static std::string GitHubCanonicalUrl(std::string value, bool localOrigin=false) {
    value=TrimAscii(value);
    if(value.empty()||value.size()>256||value.find_first_of("\\%?#\r\n\t")!=std::string::npos) return {};
    auto lower=GitHubLower(value);
    const std::string https="https://github.com/", ssh="ssh://git@github.com/", scp="git@github.com:";
    size_t prefix=0;
    if(lower.rfind(https,0)==0)prefix=https.size();
    else if(localOrigin&&lower.rfind(ssh,0)==0)prefix=ssh.size();
    else if(localOrigin&&lower.rfind(scp,0)==0)prefix=scp.size();
    else return {};
    auto slug=lower.substr(prefix);
    if(!slug.empty()&&slug.back()=='/')slug.pop_back();
    if(slug.size()>4&&slug.compare(slug.size()-4,4,".git")==0)slug.resize(slug.size()-4);
    static const std::regex shape("^[a-z0-9]([a-z0-9-]{0,37}[a-z0-9])?/[a-z0-9_.-]{1,100}$");
    if(!std::regex_match(slug,shape))return {};
    const auto name=slug.substr(slug.find('/')+1);
    if(name=="."||name=="..")return {};
    return https+slug;
}

// Compare the opened handles' normalized paths, not only lexical components,
// before reading even one byte. Reject reparse points, offline files and drives
// that could perform network I/O; no .git file paths (linked worktrees).
struct GitHubLocalHandle {
    HANDLE value=INVALID_HANDLE_VALUE;
    explicit GitHubLocalHandle(const std::wstring& path,bool directory) {
        value=CreateFileW(path.c_str(),directory?FILE_READ_ATTRIBUTES:GENERIC_READ,
            FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,
            FILE_FLAG_OPEN_REPARSE_POINT|(directory?FILE_FLAG_BACKUP_SEMANTICS:0),nullptr);
        if(value==INVALID_HANDLE_VALUE)return;
        BY_HANDLE_FILE_INFORMATION info{};
        if(!GetFileInformationByHandle(value,&info)||GetFileType(value)!=FILE_TYPE_DISK||
           ((info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)!=0)!=directory||
           (info.dwFileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_OFFLINE|0x00400000u))) {
            CloseHandle(value);
            value=INVALID_HANDLE_VALUE;
        }
    }
    GitHubLocalHandle(const GitHubLocalHandle&)=delete;
    GitHubLocalHandle& operator=(const GitHubLocalHandle&)=delete;
    ~GitHubLocalHandle(){if(value!=INVALID_HANDLE_VALUE)CloseHandle(value);}
    std::wstring Path() const {
        if(value==INVALID_HANDLE_VALUE)return {};
        std::wstring out(32768,0);
        const auto size=GetFinalPathNameByHandleW(value,out.data(),static_cast<DWORD>(out.size()),FILE_NAME_NORMALIZED|VOLUME_NAME_DOS);
        if(!size||size>=out.size())return {};
        out.resize(size);
        return out;
    }
    std::string Read(size_t maxBytes) const {
        LARGE_INTEGER size{};
        if(value==INVALID_HANDLE_VALUE||!GetFileSizeEx(value,&size)||size.QuadPart<=0||size.QuadPart>static_cast<long long>(maxBytes))return {};
        std::string data(static_cast<size_t>(size.QuadPart),0);
        DWORD read=0;
        char extra=0;
        DWORD extraRead=0;
        if(!ReadFile(value,data.data(),static_cast<DWORD>(data.size()),&read,nullptr)||read!=data.size()||
           !ReadFile(value,&extra,1,&extraRead,nullptr)||extraRead||data.find('\0')!=std::string::npos) return {};
        return data;
    }
};

static bool GitHubLocalDrive(const std::wstring& path) {
    if(path.size()<3||!((path[0]>=L'A'&&path[0]<=L'Z')||(path[0]>=L'a'&&path[0]<=L'z'))||
       path[1]!=L':'||(path[2]!=L'\\'&&path[2]!=L'/'))return false;
    const auto drive=GetDriveTypeW((path.substr(0,2)+L"\\").c_str());
    return drive==DRIVE_FIXED||drive==DRIVE_REMOVABLE;
}

static std::string GitHubDirectOrigin(const std::string& config) {
    // Match only the direct [remote "origin"] URL. Ignore other variables;
    // never process includes or insteadOf. Ambiguous multiline input fails closed.
    static const std::regex originSection(R"rx(^\[\s*[rR][eE][mM][oO][tT][eE]\s+"origin"\s*\]$)rx");
    std::istringstream input(config);
    std::string line, origin;
    bool inOrigin=false, found=false;
    while(std::getline(input,line)) {
        auto row=TrimAscii(line);
        if(row.empty()||row[0]=='#'||row[0]==';')continue;
        if(row.back()=='\\')return {};
        if(row[0]=='['){inOrigin=std::regex_match(row,originSection);continue;}
        if(!inOrigin)continue;
        const auto equals=row.find('=');
        if(equals==std::string::npos||GitHubLower(TrimAscii(row.substr(0,equals)))!="url")continue;
        if(found)return {};
        found=true;
        auto raw=TrimAscii(row.substr(equals+1));
        if(raw.size()>1&&raw.front()=='"'&&raw.back()=='"')raw=raw.substr(1,raw.size()-2);
        origin=GitHubCanonicalUrl(std::move(raw),true);
    }
    return origin;
}

static nlohmann::json GitHubCheckCheckout(const std::wstring& selected, const std::string& expected) {
    using json=nlohmann::json;
    const auto failure=[](const char* reason){return json{{"ok",false},{"error",reason}};};
    if(GitHubCanonicalUrl(expected)!=expected||expected.empty())return failure("github_invalid_url");
    if(!GitHubLocalDrive(selected))return failure("github_local_checkout_required");
    GitHubLocalHandle root(selected,true);
    auto rootPath=root.Path();
    const std::wstring pathPrefix=L"\\\\?\\";
    if(rootPath.rfind(pathPrefix,0)!=0||!GitHubLocalDrive(rootPath.substr(pathPrefix.size())))return failure("github_local_checkout_required");
    while(rootPath.size()>pathPrefix.size()+3 && rootPath.back()==L'\\')rootPath.pop_back();
    if(rootPath.size()==pathPrefix.size()+3)return failure("github_checkout_required"); // Never select the whole drive.
    const auto dotGit=rootPath+L"\\.git";
    GitHubLocalHandle git(dotGit,true);
    if(_wcsicmp(git.Path().c_str(),dotGit.c_str())!=0)return failure("github_checkout_required");
    const auto headPath=dotGit+L"\\HEAD";
    GitHubLocalHandle head(headPath,false);
    if(_wcsicmp(head.Path().c_str(),headPath.c_str())!=0)return failure("github_checkout_required");
    const auto configPath=dotGit+L"\\config";
    GitHubLocalHandle cfg(configPath,false);
    if(_wcsicmp(cfg.Path().c_str(),configPath.c_str())!=0)return failure("github_origin_unverified");
    auto raw=cfg.Read(64*1024);
    const auto origin=GitHubDirectOrigin(raw);
    if(!raw.empty())SecureZeroMemory(raw.data(),raw.size());
    if(origin.empty())return failure("github_origin_unverified");
    if(origin!=expected)return failure("github_origin_mismatch");
    return {{"ok",true},{"root",WideToUtf8(rootPath.substr(pathPrefix.size()))},{"url",expected}};
}

static nlohmann::json GitHubProjectEndpoint(const std::string& action,const std::string& body) {
    using json=nlohmann::json;
    try {
        if(body.size()>2048)return {{"ok",false},{"error","github_invalid_url"}};
        const auto args=json::parse(body);
        const auto url=GitHubCanonicalUrl(args.value("url",""));
        if(url.empty())return {{"ok",false},{"error","github_invalid_url"}};
        if(!ProfileSessionValid(RequestDesktopProfile()))return {{"ok",false},{"error","profile_changed"}};
        if(action=="open") {
            const bool opened=reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr,L"open",Utf8ToWide(url).c_str(),nullptr,nullptr,SW_SHOWNORMAL))>32;
            return opened?json{{"ok",true}}:json{{"ok",false},{"error","github_browser_unavailable"}};
        }
        const auto picked=PickWorkspace(false);
        if(!picked.value("ok",false))return picked;
        if(!ProfileSessionValid(RequestDesktopProfile()))return {{"ok",false},{"error","profile_changed"}};
        return GitHubCheckCheckout(Utf8ToWide(picked.value("root","")),url);
    } catch(...) {
        return {{"ok",false},{"error","github_unavailable"}};
    }
}
