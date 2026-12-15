// Local Markdown vault integration. No Obsidian plugin, process or database is required.
static std::mutex g_obsidianMutex;
struct ObsidianError:std::runtime_error{std::string code;ObsidianError(const std::string& c,const std::string& message):std::runtime_error(message),code(c){}};
static std::wstring ObsidianFold(const std::wstring& text){if(text.empty())return text;const auto size=LCMapStringEx(LOCALE_NAME_INVARIANT,LCMAP_LOWERCASE,text.data(),(int)text.size(),nullptr,0,nullptr,nullptr,0);std::wstring result(size,0);if(size)LCMapStringEx(LOCALE_NAME_INVARIANT,LCMAP_LOWERCASE,text.data(),(int)text.size(),result.data(),size,nullptr,nullptr,0);return size?result:text;}
static std::string ObsidianHash(const std::string& text){const auto bytes=Sha256Raw(text);if(bytes.size()!=32)throw ObsidianError("hash","Could not calculate note version");std::string hex;for(unsigned char byte:bytes){hex+="0123456789abcdef"[byte>>4];hex+="0123456789abcdef"[byte&15];}return hex;}
static bool WriteObsidianConfig(const nlohmann::json& config){
    const auto directory=DesktopProfileDirectory();std::error_code ec;
    fs::create_directories(directory,ec);
    return !ec&&WriteTextFileUtf8Atomic(directory+L"\\obsidian.json",config.dump(2));
}
static nlohmann::json ObsidianConfig(){auto raw=ReadTextFileUtf8(DesktopProfileDirectory()+L"\\obsidian.json");if(raw.empty())return nlohmann::json::object();auto value=nlohmann::json::parse(raw,nullptr,false);if(!value.is_object())throw ObsidianError("config","Obsidian connection settings are damaged. Reconnect the vault.");return value;}
static nlohmann::json ObsidianStatus(){auto config=ObsidianConfig();if(!config.contains("vault"))return {{"ok",true},{"connected",false}};auto vault=config["vault"];std::error_code ec;const fs::path root=Utf8ToWide(vault.value("path",""));return {{"ok",true},{"connected",true},{"available",fs::is_directory(root,ec)},{"vault",vault}};}
static fs::path ObsidianRoot(const nlohmann::json& args){
    const auto id=args.value("vaultId","");
    if(args.value("scope","")=="project"){
        const auto vaults=ObsidianConfig().value("projectVaults",nlohmann::json::object());
        const auto vault=vaults.find(id);
        if(vault==vaults.end())throw ObsidianError("vault_changed","Reconnect the project's Obsidian vault.");
        const fs::path root=Utf8ToWide(vault->value("path",""));
        std::error_code ec;
        if(!fs::is_directory(root,ec))throw ObsidianError("unavailable","The project vault folder is unavailable");
        const auto resolved=fs::canonical(root);
        if(ObsidianHash(WideToUtf8(ObsidianFold(resolved.wstring())))!=id)
            throw ObsidianError("vault_changed","The project vault path has changed. Reconnect it.");
        return resolved;
    }
    const auto status=ObsidianStatus();
    if(!status.value("connected",false))throw ObsidianError("disconnected","Connect an Obsidian vault first");
    const auto vault=status["vault"];
    if(id!=vault.value("id",""))throw ObsidianError("vault_changed","The vault has changed or was disconnected. Reconnect it or remove its note references.");
    if(!status.value("available",false))throw ObsidianError("unavailable","The connected vault folder is unavailable");
    return fs::canonical(Utf8ToWide(vault["path"].get<std::string>()));
}
static nlohmann::json ObsidianVault(const std::string& value){
    if(value.empty()||value.find('\0')!=std::string::npos)throw ObsidianError("path","Choose an existing vault folder");
    const fs::path path=Utf8ToWide(value);
    std::error_code ec;
    if(!path.is_absolute()||!fs::is_directory(path,ec))throw ObsidianError("path","Choose an existing vault folder");
    const auto root=fs::canonical(path);
    return {{"id",ObsidianHash(WideToUtf8(ObsidianFold(root.wstring())))},
        {"name",WideToUtf8(root.filename().wstring())},{"path",WideToUtf8(root.wstring())},
        {"isObsidian",fs::is_directory(root/L".obsidian",ec)}};
}
static bool ObsidianHidden(const fs::path& path){const auto name=path.filename().wstring();return !name.empty()&&name[0]==L'.';}
static bool ObsidianReparse(const fs::path& path){const auto attrs=GetFileAttributesW(path.c_str());return attrs!=INVALID_FILE_ATTRIBUTES&&(attrs&FILE_ATTRIBUTE_REPARSE_POINT);}
static fs::path ObsidianPath(const fs::path& root,const std::string& raw){
    if(raw.empty()||raw.size()>3000||raw.find('\0')!=std::string::npos)throw ObsidianError("path","Use a relative Markdown note path");const fs::path relative=Utf8ToWide(raw);
    if(relative.is_absolute()||relative.has_root_name())throw ObsidianError("path","Use a relative Markdown note path");
    auto current=root;
    for(const auto& part:relative){const auto value=part.wstring();if(value.empty()||value==L"."||value==L".."||value[0]==L'.'||value.back()==L'.'||value.back()==L' '||value.find_first_of(L"<>:\"|?*")!=std::wstring::npos)throw ObsidianError("path","Hidden folders, traversal and invalid Windows names are not allowed");const auto stem=ObsidianFold(value.substr(0,value.find('.')));if(stem==L"con"||stem==L"prn"||stem==L"aux"||stem==L"nul"||(stem.size()==4&&(stem.substr(0,3)==L"com"||stem.substr(0,3)==L"lpt")&&stem[3]>=L'1'&&stem[3]<=L'9'))throw ObsidianError("path","Reserved Windows file name");current/=part;if(ObsidianReparse(current))throw ObsidianError("path","Linked folders and files are not followed in vaults");}
    if(ObsidianFold(relative.extension().wstring())!=L".md")throw ObsidianError("path","Only Markdown (.md) notes are supported");
    try{return WorkspacePath(root,raw);}catch(...){throw ObsidianError("path","Note path leaves the connected vault");}
}
static std::string ObsidianReadBytes(const fs::path& path){std::error_code ec;if(!fs::is_regular_file(path,ec))throw ObsidianError("not_found","The note no longer exists");if(fs::file_size(path)>1024*1024)throw ObsidianError("too_large","Notes larger than 1 MB cannot be opened here");std::ifstream input(path,std::ios::binary);if(!input)throw ObsidianError("read","Could not read the note");std::string bytes((std::istreambuf_iterator<char>(input)),std::istreambuf_iterator<char>());if(bytes.size()>1024*1024)throw ObsidianError("too_large","Notes larger than 1 MB cannot be opened here");if(bytes.find('\0')!=std::string::npos||(!bytes.empty()&&!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,bytes.data(),(int)bytes.size(),nullptr,0)))throw ObsidianError("encoding","The note is not valid UTF-8 Markdown");return bytes;}
static nlohmann::json ObsidianNote(const fs::path& root,const fs::path& path){auto bytes=ObsidianReadBytes(path);auto content=bytes;if(content.rfind("\xef\xbb\xbf",0)==0)content.erase(0,3);return {{"path",WideToUtf8(path.lexically_relative(root).generic_wstring())},{"title",WideToUtf8(path.stem().wstring())},{"content",content},{"version",ObsidianHash(bytes)},{"bytes",bytes.size()},{"eol",bytes.find("\r\n")!=std::string::npos?"crlf":"lf"}};}
static std::vector<fs::path> ObsidianFiles(const fs::path& root,bool& limited){std::vector<fs::path> files;size_t visited=0;std::error_code ec;auto it=fs::recursive_directory_iterator(root,fs::directory_options::skip_permission_denied,ec);for(;it!=fs::recursive_directory_iterator();it.increment(ec)){if(ec){ec.clear();continue;}if(++visited>50000||files.size()>=20000){limited=true;break;}const auto path=it->path();std::error_code kindError;const bool directory=it->is_directory(kindError);if(ObsidianHidden(path)||ObsidianReparse(path)){if(directory)it.disable_recursion_pending();continue;}if(!directory&&it->is_regular_file(kindError)&&ObsidianFold(path.extension().wstring())==L".md")files.push_back(path);}std::sort(files.begin(),files.end(),[](const auto& a,const auto& b){return ObsidianFold(a.wstring())<ObsidianFold(b.wstring());});return files;}
static bool ObsidianNeedsApproval(const nlohmann::json& args,const fs::path& path){const auto mode=args.value("mode","Agent"),access=args.value("access","ask");if(mode!="Agent")throw ObsidianError("read_only","Ask and Plan cannot modify notes");if(access!="ask"&&access!="auto"&&access!="full")throw ObsidianError("access","Invalid access policy");if(access=="full")return false;if(access=="ask")return true;auto info=WorkspaceInfo(args.value("workspace",""));if(!info.value("exists",false))return true;try{const auto workspace=fs::canonical(Utf8ToWide(info["root"].get<std::string>())),relative=path.lexically_relative(workspace);if(relative.empty()||relative.is_absolute()||relative.has_root_name())return true;WorkspacePath(workspace,WideToUtf8(relative.generic_wstring()));return false;}catch(...){return true;}}
static nlohmann::json ObsidianPick(){HRESULT init=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);IFileOpenDialog* dialog=nullptr;nlohmann::json result={{"ok",true},{"cancelled",true}};if(SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&dialog)))){DWORD options=0;dialog->GetOptions(&options);dialog->SetOptions(options|FOS_PICKFOLDERS|FOS_FORCEFILESYSTEM|FOS_PATHMUSTEXIST|FOS_NOCHANGEDIR);dialog->SetTitle(L"Dictator — хранилище Obsidian / Markdown");if(SUCCEEDED(dialog->Show(g_mainHwnd))){IShellItem* item=nullptr;if(SUCCEEDED(dialog->GetResult(&item))){PWSTR value=nullptr;if(SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH,&value))){result={{"ok",true},{"path",WideToUtf8(value)}};CoTaskMemFree(value);}item->Release();}}dialog->Release();}else result={{"ok",false},{"code","picker"},{"error","Could not open the vault folder picker"}};if(SUCCEEDED(init))CoUninitialize();return result;}
// Read the desktop app's vault registry. Never edit it or scan unrelated folders.
static nlohmann::json ObsidianDesktopVaults(const fs::path& registry) {
    auto config=nlohmann::json::parse(ReadTextFileUtf8(registry.wstring()),nullptr,false);
    auto list=nlohmann::json::array();
    if(!config.is_object() || !config.contains("vaults") || !config["vaults"].is_object())return list;
    for(const auto& item:config["vaults"].items()){
        if(!item.value().is_object() || !item.value().contains("path") || !item.value()["path"].is_string())continue;
        try {
            auto vault=ObsidianVault(item.value().value("path",""));
            vault["desktopId"]=item.key();
            list.push_back(vault);
        }catch(const std::exception&){} // Removable drive or deleted vault.
    }
    return list;
}
static nlohmann::json ObsidianDesktop(const std::string& action,const nlohmann::json& args) {
    wchar_t roaming[MAX_PATH]{},docs[MAX_PATH]{};
    if(FAILED(SHGetFolderPathW(nullptr,CSIDL_APPDATA,nullptr,SHGFP_TYPE_CURRENT,roaming)))
        throw ObsidianError("config","Windows app data is unavailable.");
    const auto vaults=ObsidianDesktopVaults(fs::path(roaming)/L"obsidian"/L"obsidian.json");
    HKEY key=nullptr;
    const bool registered=RegOpenKeyExW(HKEY_CLASSES_ROOT,L"obsidian\\shell\\open\\command",0,KEY_READ,&key)==ERROR_SUCCESS;
    if(key)RegCloseKey(key);
    auto config=ObsidianConfig();
    const bool selecting=action=="desktop-select";
    const auto preferred=selecting?args.value("vaultId",""):config.value("ultraVaultId","");
    const bool useDefault=!selecting&&!config.contains("ultraVaultId")&&
        SUCCEEDED(SHGetFolderPathW(nullptr,CSIDL_PERSONAL,nullptr,SHGFP_TYPE_CURRENT,docs));
    nlohmann::json current=nullptr;
    for(const auto& vault:vaults){
        if(vault["id"]==preferred || (useDefault && ObsidianFold(Utf8ToWide(vault.value("path","")))==
            ObsidianFold((fs::path(docs)/L"Dictator").wstring()))){current=vault;break;}
    }
    if(action=="desktop-open"){
        const auto id=args.value("vaultId","");
        std::string uri="obsidian://choose-vault";
        if(!id.empty()){
            const auto match=std::find_if(vaults.begin(),vaults.end(),[&](const auto& v){return v["id"]==id;});
            if(match==vaults.end())throw ObsidianError("unavailable","Open this folder as a vault in Obsidian first.");
            uri="obsidian://open?vault="+UrlEncode(match->value("desktopId",""));
        }
        if(!registered || reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr,L"open",Utf8ToWide(uri).c_str(),nullptr,nullptr,SW_SHOWNORMAL))<=32)
            throw ObsidianError("app_unavailable","Obsidian is not installed.");
        return {{"ok",true}};
    }
    if(selecting && !preferred.empty() && current.is_null())throw ObsidianError("unavailable","Vault no longer available");
    if(selecting || (useDefault && !current.is_null())){
        config["ultraVaultId"]=current.is_null()?"":current.value("id","");
        if(!current.is_null())config["projectVaults"][current.value("id","")]=current;
        if(!WriteObsidianConfig(config))throw ObsidianError("config","Could not save vault selection");
    }
    return {{"ok",true},{"installed",registered},{"vaults",vaults},{"vault",current}};
}
static nlohmann::json ObsidianEndpoint(const std::string& action,const std::string& body,const std::string& query){
    try{
        if(action=="pick")return ObsidianPick();
        const auto args=body.empty()?nlohmann::json::object():nlohmann::json::parse(body);std::lock_guard<std::mutex> guard(g_obsidianMutex);
        if(action=="status")return ObsidianStatus();
        if(action=="desktop"||action=="desktop-select"||action=="desktop-open")return ObsidianDesktop(action,args);
        if(action=="default"){
            auto existing=ObsidianStatus();if(existing.value("connected",false))return existing;
            const auto directory=fs::path(DesktopProfileDirectory())/L"Notes";std::error_code ec;fs::create_directories(directory,ec);if(ec)throw ObsidianError("write","Could not create the local notes folder");const auto root=fs::canonical(directory);
            auto config=ObsidianConfig();
            config["version"]=1;
            config["vault"]=ObsidianVault(WideToUtf8(root.wstring()));
            config["vault"]["name"]="Dictator Notes";
            if(!WriteObsidianConfig(config))throw ObsidianError("config","Could not save local notes settings");return ObsidianStatus();
        }
        if(action=="connect"||action=="project-connect"){
            const auto vault=ObsidianVault(args.value("path",""));
            auto config=ObsidianConfig();
            config["version"]=1;
            if(action=="connect")config["vault"]=vault;
            else config["projectVaults"][vault["id"].get<std::string>()]=vault;
            if(!WriteObsidianConfig(config))throw ObsidianError("config","Could not save vault connection");
            return {{"ok",true},{"connected",true},{"available",true},{"vault",vault}};
        }
        if(action=="disconnect"){
            auto config=ObsidianConfig();
            config.erase("vault");
            if(!WriteObsidianConfig(config))throw ObsidianError("config","Could not disconnect the vault");
            return ObsidianStatus();
        }
        const auto root=ObsidianRoot(args);
        if(action=="search"){
            const auto needle=ObsidianFold(Utf8ToWide(args.value("query","")));bool limited=false;auto files=ObsidianFiles(root,limited);nlohmann::json matches=nlohmann::json::array();size_t budget=64*1024*1024;int skipped=0;
            for(const auto& path:files){const auto relative=WideToUtf8(path.lexically_relative(root).generic_wstring());bool found=needle.empty()||ObsidianFold(Utf8ToWide(relative)).find(needle)!=std::wstring::npos;std::string excerpt;
                if(!found){std::error_code ec;const auto size=fs::file_size(path,ec);if(ec||size>1024*1024){++skipped;continue;}if(size>budget){limited=true;break;}budget-=size;try{const auto content=Utf8ToWide(ObsidianReadBytes(path)),folded=ObsidianFold(content);const auto position=folded.find(needle);if(position!=std::wstring::npos){found=true;excerpt=WideToUtf8(content.substr(position>50?position-50:0,180));}}catch(...){++skipped;}}
                if(found)matches.push_back({{"path",relative},{"title",WideToUtf8(path.stem().wstring())},{"excerpt",excerpt}});
            }
            const auto offset=std::max(0,args.value("offset",0)),limit=std::clamp(args.value("limit",100),1,200);nlohmann::json page=nlohmann::json::array();for(size_t i=offset;i<matches.size()&&page.size()<(size_t)limit;++i)page.push_back(matches[i]);return {{"ok",true},{"notes",page},{"total",matches.size()},{"hasMore",offset+page.size()<matches.size()},{"limited",limited},{"skipped",skipped}};
        }
        if(action=="resolve"){
            auto link=args.value("link","");const auto special=link.find_first_of("#|");if(special!=std::string::npos)link.resize(special);if(link.empty())link=args.value("from","");const fs::path raw=Utf8ToWide(link);auto withExtension=raw;if(withExtension.extension().empty())withExtension+=L".md";
            std::vector<fs::path> direct;if(args.contains("from"))direct.push_back((fs::path(Utf8ToWide(args.value("from",""))).parent_path()/withExtension).lexically_normal());direct.push_back(withExtension.lexically_normal());
            for(const auto& candidate:direct){try{const auto path=ObsidianPath(root,WideToUtf8(candidate.generic_wstring()));if(fs::is_regular_file(path))return {{"ok",true},{"note",ObsidianNote(root,path)}};}catch(...){} }
            if(withExtension.has_parent_path())throw ObsidianError("not_found","Linked note was not found at that path");bool limited=false;auto files=ObsidianFiles(root,limited);std::vector<fs::path> found;for(const auto& path:files)if(ObsidianFold(path.filename().wstring())==ObsidianFold(withExtension.filename().wstring()))found.push_back(path);
            if(found.empty())throw ObsidianError("not_found","Linked note was not found");if(found.size()>1)throw ObsidianError("ambiguous","Several notes have this name. Use a vault-relative path.");return {{"ok",true},{"note",ObsidianNote(root,found[0])}};
        }
        const auto path=ObsidianPath(root,args.value("path",""));
        if(action=="read")return {{"ok",true},{"note",ObsidianNote(root,path)}};
        if(action=="open"){
            if(!fs::is_regular_file(path))throw ObsidianError("not_found","Save the note before opening it in Obsidian.");
            const auto uri=Utf8ToWide("obsidian://open?path="+UrlEncode(WideToUtf8(path.wstring())));
            if(reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr,L"open",uri.c_str(),nullptr,nullptr,SW_SHOWNORMAL))<=32)
                throw ObsidianError("app_unavailable","The desktop Obsidian app is not registered on this PC.");
            return {{"ok",true}};
        }
        if(action=="write-check")return {{"ok",true},{"needsApproval",ObsidianNeedsApproval(args,path)}};
        if(action=="delete"){
            if(args.value("source","user")!="user"||!args.value("confirmed",false))throw ObsidianError("approval","Confirm note deletion first");
            const auto expected=args.value("version","");if(expected.empty())throw ObsidianError("conflict","Reload the note before deleting it.");
            const auto trash=root/L".trash";if(ObsidianReparse(trash))throw ObsidianError("path","The trash folder must not be a link");fs::create_directories(trash);
            if(ObsidianReparse(trash)||fs::canonical(trash).parent_path()!=root)throw ObsidianError("path","The trash folder leaves the vault");
            HANDLE file=CreateFileW(path.c_str(),GENERIC_READ|DELETE,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
            if(file==INVALID_HANDLE_VALUE)throw ObsidianError("delete","Could not open the note for deletion. Close other editors and retry.");
            struct CloseNote{HANDLE h;~CloseNote(){CloseHandle(h);}} close{file};
            BY_HANDLE_FILE_INFORMATION info{};if(!GetFileInformationByHandle(file,&info)||(info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)||info.nFileSizeHigh||info.nFileSizeLow>1024*1024)throw ObsidianError("path","Unsupported note file");
            std::string bytes(info.nFileSizeLow,'\0');DWORD read=0;if(!ReadFile(file,bytes.data(),info.nFileSizeLow,&read,nullptr)||read!=info.nFileSizeLow)throw ObsidianError("read","Could not read the note");
            if(ObsidianHash(bytes)!=expected)throw ObsidianError("conflict","The note changed on disk. Reload it before deleting.");
            const auto destination=trash/(path.stem().wstring()+L"-"+Utf8ToWide(RandomHex(8))+L".md");
            const auto name=destination.wstring();
            std::vector<unsigned char> buffer(sizeof(FILE_RENAME_INFO)+(name.size()+1)*sizeof(wchar_t));auto rename=reinterpret_cast<FILE_RENAME_INFO*>(buffer.data());rename->ReplaceIfExists=FALSE;rename->RootDirectory=nullptr;rename->FileNameLength=(DWORD)(name.size()*sizeof(wchar_t));memcpy(rename->FileName,name.data(),rename->FileNameLength);
            if(!SetFileInformationByHandle(file,FileRenameInfo,rename,(DWORD)buffer.size()))throw ObsidianError("delete","Could not move the note to .trash");
            return {{"ok",true},{"path",args.value("path","")},{"trashPath",WideToUtf8(destination.lexically_relative(root).generic_wstring())}};
        }


        if(action=="write"){
            const auto source=args.value("source","user");if(source!="user"&&source!="agent")throw ObsidianError("access","Invalid note writer");if(source=="agent"&&ObsidianNeedsApproval(args,path)&&!args.value("approved",false))throw ObsidianError("approval","This note change requires approval");
            auto content=args.value("content","");if(content.size()>1024*1024||content.find('\0')!=std::string::npos||(!content.empty()&&!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,content.data(),(int)content.size(),nullptr,0)))throw ObsidianError("encoding","Use UTF-8 Markdown up to 1 MB");
            const bool exists=fs::exists(path);const auto previous=exists?ObsidianReadBytes(path):"",expected=args.value("version","");if(exists&&(args.value("create",false)||expected.empty()||ObsidianHash(previous)!=expected))throw ObsidianError("conflict","The note changed on disk. Reload it before saving.");if(!exists&&!args.value("create",false))throw ObsidianError("not_found","The note was removed. Create a new note explicitly.");
            if(content.rfind("\xef\xbb\xbf",0)==0)content.erase(0,3);if(previous.find("\r\n")!=std::string::npos){std::string adjusted;for(size_t i=0;i<content.size();++i){if(content[i]=='\n'&&(i==0||content[i-1]!='\r'))adjusted+='\r';adjusted+=content[i];}content=std::move(adjusted);}if(previous.rfind("\xef\xbb\xbf",0)==0)content="\xef\xbb\xbf"+content;
            if(content.size()>1024*1024)throw ObsidianError("too_large","Notes larger than 1 MB cannot be saved here");fs::create_directories(path.parent_path());const auto temporary=path.wstring()+L".dictator-"+Utf8ToWide(RandomHex(8))+L".tmp";HANDLE file=CreateFileW(temporary.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);if(file==INVALID_HANDLE_VALUE)throw ObsidianError("write","Could not save the note");DWORD written=0;const bool saved=WriteFile(file,content.data(),(DWORD)content.size(),&written,nullptr)&&written==content.size()&&FlushFileBuffers(file);CloseHandle(file);
            try{if(!saved)throw ObsidianError("write","Could not save the note");if(exists){if(!fs::exists(path)||ObsidianHash(ObsidianReadBytes(path))!=expected)throw ObsidianError("conflict","The note changed on disk. Reload it before saving.");}else if(fs::exists(path))throw ObsidianError("conflict","A note with that path already exists");if(!MoveFileExW(temporary.c_str(),path.c_str(),(exists?MOVEFILE_REPLACE_EXISTING:0)|MOVEFILE_WRITE_THROUGH))throw ObsidianError("write","Could not replace the note file");}catch(...){DeleteFileW(temporary.c_str());throw;}
            return {{"ok",true},{"note",ObsidianNote(root,path)}};
        }
        throw ObsidianError("action","Unknown Obsidian action");
    }catch(const ObsidianError& error){return {{"ok",false},{"code",error.code},{"error",error.what()}};}catch(const std::exception& error){return {{"ok",false},{"code","filesystem"},{"error",error.what()}};}
}
