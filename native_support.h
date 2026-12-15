// Included after the bridge and HTTP helpers in main.cpp.
static std::mutex g_workspaceMutex;

static std::string EmbeddedAsset(int id) {
    auto resource = FindResourceW(nullptr, MAKEINTRESOURCEW(id), RT_RCDATA);
    if (!resource) return "";
    auto data = LoadResource(nullptr, resource);
    return data ? std::string(static_cast<const char*>(LockResource(data)), SizeofResource(nullptr, resource)) : "";
}

static nlohmann::json WorkspaceInfo(const std::string& overrideRoot = "") {
    std::lock_guard<std::mutex> guard(g_workspaceMutex);
    std::wstring root = Utf8ToWide(overrideRoot);
    if(root.empty())root=Utf8ToWide(TrimAscii(ReadTextFileUtf8(DesktopProfileDirectory()+L"\\workspace.txt")));
    std::error_code ec;
    return {{"ok", true}, {"root", WideToUtf8(root)}, {"exists", !root.empty() && fs::is_directory(root, ec)}};
}

static nlohmann::json PickWorkspace(bool remember=true) {
    HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    IFileOpenDialog* dialog = nullptr;
    nlohmann::json result = {{"ok", false}, {"cancelled", true}};
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) {
        DWORD options = 0;
        dialog->GetOptions(&options);
        dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR);
        dialog->SetTitle(L"Dictator — рабочая папка");
        if (SUCCEEDED(dialog->Show(g_mainHwnd))) {
            IShellItem* item = nullptr;
            if (SUCCEEDED(dialog->GetResult(&item))) {
                PWSTR path = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                    if(!remember) {
                        result={{"ok",true},{"root",WideToUtf8(path)},{"exists",true}};
                    } else {
                    std::lock_guard<std::mutex> guard(g_workspaceMutex);
                    const auto directory=DesktopProfileDirectory();
                    std::error_code ec;
                    fs::create_directories(directory,ec);
                    if(!ec&&WriteTextFileUtf8Atomic(directory+L"\\workspace.txt",WideToUtf8(path))) {
                        result = {{"ok",true},{"root",WideToUtf8(path)},{"exists",true}};
                    } else {
                        result = {{"ok",false},{"error","Could not save this profile's workspace"}};
                    }
                    }
                    CoTaskMemFree(path);
                }
                item->Release();
            }
        }
        dialog->Release();
    } else result = {{"ok", false}, {"error", "Не удалось открыть выбор папки"}};
    if (SUCCEEDED(init)) CoUninitialize();
    return result;
}

static fs::path WorkspacePath(const fs::path& root, const std::string& raw,bool full=false) {
    fs::path relative = Utf8ToWide(raw.empty() ? "." : raw);
    if(full)return fs::weakly_canonical(root/relative);
    if (relative.is_absolute() || relative.has_root_name()) throw std::runtime_error("Use a relative workspace path");
    auto candidate = fs::weakly_canonical(root / relative);
    auto r = root.begin(), p = candidate.begin();
    for (; r != root.end(); ++r, ++p) {
        if (p == candidate.end() || _wcsicmp(r->c_str(), p->c_str()) != 0) throw std::runtime_error("Path leaves the workspace");
    }
    return candidate;
}

static nlohmann::json RunWorkspaceCommand(const fs::path& root, const std::string& command) {
    if (command.empty()) throw std::runtime_error("Empty command");
    SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    HANDLE readPipe = nullptr, writePipe = nullptr;
    if (!CreatePipe(&readPipe, &writePipe, &security, 0)) throw std::runtime_error("CreatePipe failed");
    SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0);
    const auto script=std::wstring(L"[Console]::OutputEncoding=New-Object Text.UTF8Encoding($false);$OutputEncoding=[Console]::OutputEncoding; & { ")+Utf8ToWide(command)+L" }";
    DWORD size=0;CryptBinaryToStringW(reinterpret_cast<const BYTE*>(script.data()),(DWORD)(script.size()*sizeof(wchar_t)),CRYPT_STRING_BASE64|CRYPT_STRING_NOCRLF,nullptr,&size);std::wstring encoded(size,0);CryptBinaryToStringW(reinterpret_cast<const BYTE*>(script.data()),(DWORD)(script.size()*sizeof(wchar_t)),CRYPT_STRING_BASE64|CRYPT_STRING_NOCRLF,encoded.data(),&size);encoded.resize(size);
    wchar_t system[MAX_PATH]{};GetSystemDirectoryW(system,MAX_PATH);std::wstring line=L"\""+std::wstring(system)+L"\\WindowsPowerShell\\v1.0\\powershell.exe\" -NoLogo -NoProfile -NonInteractive -EncodedCommand "+encoded;
    std::vector<wchar_t> args(line.begin(), line.end()); args.push_back(0);
    STARTUPINFOW startup{}; startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW; startup.wShowWindow = SW_HIDE;
    startup.hStdOutput = writePipe; startup.hStdError = writePipe; startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    PROCESS_INFORMATION process{};
    BOOL started = CreateProcessW(nullptr, args.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, root.c_str(), &startup, &process);
    CloseHandle(writePipe);
    if (!started) { CloseHandle(readPipe); throw std::runtime_error("Failed to start command"); }
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{}; limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits)); AssignProcessToJobObject(job, process.hProcess);
    }
    std::string output; bool timedOut = false; auto began = GetTickCount64();
    for (;;) {
        DWORD available = 0;
        while (PeekNamedPipe(readPipe, nullptr, 0, nullptr, &available, nullptr) && available) {
            char buffer[4096]; DWORD got = 0;
            if (!ReadFile(readPipe, buffer, std::min<DWORD>(sizeof(buffer), available), &got, nullptr) || !got) break;
            if (output.size() < 100000) output.append(buffer, std::min<size_t>(got, 100000 - output.size()));
        }
        if (WaitForSingleObject(process.hProcess, 20) == WAIT_OBJECT_0) {
            if (!PeekNamedPipe(readPipe, nullptr, 0, nullptr, &available, nullptr) || !available) break;
        }
        if (GetTickCount64() - began > 60000) { timedOut = true; TerminateProcess(process.hProcess, 124); break; }
    }
    DWORD code = 1; GetExitCodeProcess(process.hProcess, &code);
    if (job) CloseHandle(job);
    CloseHandle(process.hThread); CloseHandle(process.hProcess); CloseHandle(readPipe);
    return {{"ok", code == 0 && !timedOut}, {"exitCode", timedOut ? 124 : static_cast<int>(code)}, {"output", output}, {"timedOut", timedOut}};
}

static nlohmann::json WorkspaceTool(const std::string& body) {
    using json = nlohmann::json;
    try {
        auto args = json::parse(body);
        auto info = WorkspaceInfo(args.value("root", ""));
        if (!info.value("exists", false)) throw std::runtime_error("Choose a workspace folder first");
        fs::path root = fs::canonical(Utf8ToWide(info["root"].get<std::string>()));
        std::string tool = args.value("tool", "");const bool full=args.value("access","")=="full";
        if (tool == "run_command") return RunWorkspaceCommand(WorkspacePath(root, args.value("cwd", "."),full), args.value("cmd", args.value("command", "")));
        fs::path path = WorkspacePath(root, args.value("path", "."),full);
        if (tool == "list_dir") {
            json entries = json::array();
            for (const auto& entry : fs::directory_iterator(path)) {
                if (entries.size() >= 500) break;
                entries.push_back({{"name", WideToUtf8(entry.path().filename().wstring())}, {"directory", entry.is_directory()}});
            }
            return {{"ok", true}, {"entries", entries}};
        }
        if (tool == "read_file") {
            if (fs::file_size(path) > 1024 * 1024) throw std::runtime_error("File exceeds 1 MB");
            auto content=ReadTextFileUtf8(path.wstring());
            if(args.value("raw",false)){if(content.find('\0')!=std::string::npos)throw std::runtime_error("Binary files cannot be edited here");if(!content.empty()&&!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,content.data(),static_cast<int>(content.size()),nullptr,0))throw std::runtime_error("File is not UTF-8. Open it in an external editor.");return {{"ok",true},{"content",content}};}
            int offset=std::max(1,args.value("offset",1)), limit=std::clamp(args.value("limit",500),1,2000);
            std::istringstream input(content);std::string line,selected;int number=0;
            while(std::getline(input,line)) { ++number; if(number<offset)continue;if(number>=offset+limit)break;selected+=line+"\n"; }
            return {{"ok", true}, {"content", selected}, {"offset",offset}};
        }
        if (tool == "write_file" || tool == "edit_file") {
            std::string content = args.value("content", "");
            if (tool == "edit_file") {
                content = ReadTextFileUtf8(path.wstring());
                std::string oldText = args.value("old_string", args.value("old_text", args.value("old", "")));
                std::string newText = args.value("new_string", args.value("new_text", args.value("new", "")));
                size_t pos = content.find(oldText);
                if (oldText.empty() || pos == std::string::npos) throw std::runtime_error("Text not found");
                if (!args.value("replace_all",false) && content.find(oldText, pos + oldText.size()) != std::string::npos) throw std::runtime_error("Text occurs more than once; use a larger fragment or replace_all");
                do { content.replace(pos, oldText.size(), newText);pos=content.find(oldText,pos+newText.size()); } while(args.value("replace_all",false)&&pos!=std::string::npos);
            }
            if (content.size() > 1024 * 1024) throw std::runtime_error("Content exceeds 1 MB");
            fs::create_directories(path.parent_path());
            if (!WriteTextFileUtf8Atomic(path.wstring(), content)) throw std::runtime_error("Could not save file");
            return {{"ok", true}};
        }
        if (tool == "search_files") {
            std::string query = args.value("query", args.value("pattern", ""));
            if (query.empty()) throw std::runtime_error("Empty search query");
            json hits = json::array(); size_t visited = 0;
            for (auto it = fs::recursive_directory_iterator(path, fs::directory_options::skip_permission_denied); it != fs::recursive_directory_iterator(); ++it) {
                if (++visited > 10000 || hits.size() >= 100) break;
                if (it->is_symlink()) { it.disable_recursion_pending(); continue; }
                auto name = it->path().filename().wstring();
                if (it->is_directory()) { if (name == L".git" || name == L"node_modules") it.disable_recursion_pending(); continue; }
                WorkspacePath(root, WideToUtf8(fs::relative(it->path(), root).wstring()));
                if (it->file_size() > 1024 * 1024) continue;
                auto content = ReadTextFileUtf8(it->path().wstring()); if (content.find('\0') != std::string::npos) continue;
                std::istringstream lines(content); std::string line; int number = 0;
                while (std::getline(lines, line)) { ++number; if (line.find(query) != std::string::npos) { hits.push_back({{"path", WideToUtf8(fs::relative(it->path(), root).wstring())}, {"line", number}, {"text", line.substr(0, 400)}}); if (hits.size() >= 100) break; } }
            }
            return {{"ok", true}, {"matches", hits}};
        }
        throw std::runtime_error("Unknown tool");
    } catch (const std::exception& e) { return {{"ok", false}, {"error", e.what()}}; }
}

static std::string AgentsStatusJson() {
    using json = nlohmann::json;
    json oc = json::parse(OpenCodeStatusJson());
    oc["runtime"] = FileExistsW(g_openCodeDir + L"\\runtime\\node_modules\\opencode-ai\\bin\\opencode.exe");
    oc["installed"] = oc["runtime"];
    oc["installing"] = g_openCodeStarting.load() && !oc["runtime"].get<bool>();
    return json({{"ok", true}, {"opencode", oc}}).dump();
}
