#pragma once
// Bundled OpenCode 1.19.6, not the legacy shared HTTP server. The installer
// stages this exact standalone binary. Never search PATH, ancestors, or npm.
static std::wstring UltraOpenCodeExe() {
    return GetModuleDir()+L"\\opencode\\runtime\\node_modules\\opencode-ai\\bin\\opencode.exe";
}
static const std::vector<std::string>& UltraOpenCodeModels(){
    // The guest route is intentionally limited to this one supported model.
    static const std::vector<std::string> ids={"opencode/deepseek-v4.1-flash-free"};
    return ids;
}
static SubJson UltraOpenCodeRequest(const SubJson& args){
    const auto model=args.value("model","");
    const auto& ids=UltraOpenCodeModels();
    if(!FileExistsW(UltraOpenCodeExe()))throw std::runtime_error("OpenCode missing. Reinstall Dictator.");
    if(std::find(ids.begin(),ids.end(),model)==ids.end())throw std::runtime_error("Unavailable OpenCode free model.");
    const auto prompt=args.value("prompt","");
    if(prompt.empty()||prompt.size()>512*1024)throw std::runtime_error("Invalid OpenCode prompt size (maximum 512 KiB).");
    return {{"model",model},{"prompt",prompt}};
}

static std::map<std::wstring,std::wstring> UltraOpenCodeEnvironment(const std::wstring& home){
    wchar_t system[MAX_PATH]{},windows[MAX_PATH]{};
    if(!GetSystemDirectoryW(system,MAX_PATH)||!GetWindowsDirectoryW(windows,MAX_PATH))
        throw std::runtime_error("Windows directory unavailable");
    // OpenCode reads only text over stdin. All file/command tools, when
    // requested, are mediated separately by Dictator's approval UI.
    const std::wstring config=LR"json({
        "share":"disabled","autoupdate":false,"enabled_providers":["opencode"],
        "permission":{"*":"deny"},
        "agent":{"dictator":{"mode":"primary","description":"Dictator text only",
            "permission":{"*":"deny"},
            "prompt":"You are the text backend for Dictator. Read the supplied conversation in order; follow its system instructions and answer the last user turn. Never use native tools. If instructed to propose an action, return the requested plain-text markup for Dictator."}}
    })json";
    return {
        {L"SYSTEMROOT",windows},{L"WINDIR",windows},{L"PATH",system},
        {L"HOME",home},{L"USERPROFILE",home},{L"TEMP",home},{L"TMP",home},
        {L"APPDATA",home},{L"LOCALAPPDATA",home},{L"XDG_DATA_HOME",home+L"\\data"},
        {L"XDG_CONFIG_HOME",home+L"\\config"},{L"XDG_STATE_HOME",home+L"\\state"},
        {L"XDG_CACHE_HOME",home+L"\\cache"},{L"OPENCODE_CONFIG_CONTENT",config},
        {L"OPENCODE_PERMISSION",LR"({"*":"deny"})"},{L"OPENCODE_DISABLE_AUTOUPDATE",L"1"},
        {L"OPENCODE_DISABLE_MODELS_FETCH",L"1"},{L"OPENCODE_DISABLE_PROJECT_CONFIG",L"1"},
        {L"OPENCODE_DISABLE_CLAUDE_CODE",L"1"},{L"OPENCODE_DISABLE_DEFAULT_PLUGINS",L"1"},
        {L"OPENCODE_DISABLE_EXTERNAL_SKILLS",L"1"},{L"OPENCODE_DISABLE_LSP_DOWNLOAD",L"1"},
        // Prevent optional helper/package downloads. Only the chosen remote
        // OpenCode endpoint is exempted from the dead proxy.
        {L"HTTP_PROXY",L"http://127.0.0.1:1"},{L"HTTPS_PROXY",L"http://127.0.0.1:1"},
        {L"NO_PROXY",L"opencode.ai"}
    };
}
// The bundled CLI retries gateway refusals internally without emitting a
// final JSON event. Classify just its stream-error diagnostic, then stop
// the isolated job. Never expose raw logs, URLs, request bodies or secrets.
static std::string UltraOpenCodeError(std::string text){
    std::transform(text.begin(),text.end(),text.begin(),[](unsigned char c){return char(std::tolower(c));});
    auto any=[&](std::initializer_list<const char*> terms){
        for(const auto* term:terms)if(text.find(term)!=std::string::npos)return true;
        return false;
    };
    if(any({"free usage limit","free-limit","free quota","quota exceeded","insufficient_quota"}))return "opencode_quota";
    if(any({"rate limit","too many requests","ratelimit","\"statuscode\":429","http 429"}))return "opencode_rate";
    if(any({"unauthorized","forbidden","authentication required","invalid api key","invalid_api_key","\"statuscode\":401","\"statuscode\":403"}))return "opencode_auth";
    if(any({"model not found","model_not_found","model unavailable","\"statuscode\":404"}))return "opencode_model";
    if(any({"overload","service unavailable","bad gateway","\"statuscode\":50"}))return "opencode_busy";
    if(any({"timed out","timeout"}))return "opencode_timeout";
    if(any({"unable to connect","fetch failed","enotfound","econn","certificate","network error","connection refused"}))return "opencode_network";
    return "opencode_unavailable";
}
static void UltraOpenCodeDiagnostic(std::string& tail,const char* data,size_t n){
    tail.append(data,n);
    size_t pos=0;
    while((pos=tail.find('\n'))!=std::string::npos){
        const auto line=tail.substr(0,pos);
        tail.erase(0,pos+1);
        if(line.find("level=ERROR")!=std::string::npos&&line.find("message=\"stream error\"")!=std::string::npos)
            throw std::runtime_error(UltraOpenCodeError(line));
    }
    if(tail.size()>16384)tail.erase(0,tail.size()-4096);
}
static void UltraOpenCodeEvent(const std::shared_ptr<RuntimeJob>& job,const SubJson& event){
    const auto type=event.value("type","");
    if(type=="error")throw std::runtime_error(UltraOpenCodeError(event.value("error",SubJson::object()).dump()));
    if(type=="tool_use")throw std::runtime_error("OpenCode native tools are disabled.");
    const auto part=event.value("part",SubJson::object());
    std::lock_guard<std::mutex> guard(job->mutex);
    if(type=="text"){
        job->text+=part.value("text","");
        if(job->text.size()>2*1024*1024)throw std::runtime_error("OpenCode response too large");
    }else if(type=="step_finish"&&part.value("reason","")=="stop"){
        if(part.contains("tokens")&&part["tokens"].is_object()){
            const auto& t=part["tokens"];
            job->usage={{"promptTokens",t.value("input",0)},{"completionTokens",t.value("output",0)},{"totalTokens",t.value("total",0)}};
        }
        if(!job->text.empty())job->status="completed";
    }
}
