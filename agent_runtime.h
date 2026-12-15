// Native CLI sessions and persistent command consoles. No provider secrets cross the WebView.
#include <memory>
#include <deque>
#include <set>
#include <condition_variable>
struct RuntimeJob {
    const DesktopProfileScope owner=RequestDesktopProfile();
    std::mutex mutex,writeMutex,queueMutex;
    std::condition_variable queueCv;std::deque<std::string> outgoing;size_t queuedBytes=0;
    HANDLE process=nullptr,processJob=nullptr,pseudoConsole=nullptr;
    uint64_t terminalBase=0,terminalEnd=0;
    std::string id,kind,status="starting",text,error,threadId,reasoningSummary;
    nlohmann::json args,approval=nullptr,usage=nlohmann::json::object(),trace=nlohmann::json::array(),generatedImages=nlohmann::json::array(),rateLimits=nullptr;
    std::set<std::string> generatingImages;
    HANDLE input=nullptr;
    std::atomic<bool> stop{false},finished{false};
    ULONGLONG began=GetTickCount64();
};
static std::mutex g_runtimeMutex;
static std::atomic<bool> g_runtimeShuttingDown{false};
static std::map<std::string,std::shared_ptr<RuntimeJob>> g_runtimeJobs;
static std::wstring g_codexExeTestOverride;
// Resolve the CLI from the registered desktop package, including after Store updates.
static std::wstring DesktopCodexExe(){
    constexpr auto family=L"OpenAI.Codex_2p2nqsd0c76g0";
    UINT32 count=0,length=0;
    if(GetPackagesByPackageFamily(family,&count,nullptr,&length,nullptr)!=ERROR_INSUFFICIENT_BUFFER)return {};
    std::vector<PWSTR> names(count);
    std::vector<wchar_t> buffer(length);
    if(GetPackagesByPackageFamily(family,&count,names.data(),&length,buffer.data())!=ERROR_SUCCESS)return {};
    for(UINT32 i=0;i<count;++i){
        UINT32 size=0;
        if(GetPackagePathByFullName(names[i],&size,nullptr)!=ERROR_INSUFFICIENT_BUFFER)continue;
        std::vector<wchar_t> path(size);
        if(GetPackagePathByFullName(names[i],&size,path.data())!=ERROR_SUCCESS)continue;
        const auto exe=fs::path(path.data())/L"app"/L"resources"/L"codex.exe";
        if(FileExistsW(exe.wstring()))return exe.wstring();
    }
    return {};
}
static std::wstring RuntimeCodexExe(){
    if(!g_codexExeTestOverride.empty())return g_codexExeTestOverride;
    const auto desktop=DesktopCodexExe();
    if(!desktop.empty())return desktop;
    auto installed=g_dataDir+L"\\codex-runtime\\package\\vendor\\x86_64-pc-windows-msvc\\bin\\codex.exe";if(FileExistsW(installed)&&FileExistsW(g_dataDir+L"\\codex-runtime\\installed.ok"))return installed;
    wchar_t found[32768]{};if(SearchPathW(nullptr,L"codex.exe",nullptr,32768,found,nullptr))return found;
    wchar_t profile[32768]{};GetEnvironmentVariableW(L"USERPROFILE",profile,32768);std::wstring base=profile;
    for(auto p:{base+L"\\.local\\bin\\codex.exe",base+L"\\AppData\\Roaming\\npm\\node_modules\\@openai\\codex\\node_modules\\@openai\\codex-win32-x64\\vendor\\x86_64-pc-windows-msvc\\bin\\codex.exe"})if(FileExistsW(p))return p;
    return L"";
}
static void RuntimeWrite(const std::shared_ptr<RuntimeJob>& job,const std::string& data){
    std::lock_guard<std::mutex> guard(job->writeMutex);if(!job->input)throw std::runtime_error("Session input is closed");
    size_t offset=0;while(offset<data.size()){DWORD written=0;if(!WriteFile(job->input,data.data()+offset,static_cast<DWORD>(std::min<size_t>(16384,data.size()-offset)),&written,nullptr)||!written)throw std::runtime_error("Could not send session input");offset+=written;}
}
static void RuntimeSend(const std::shared_ptr<RuntimeJob>& job,const std::string& data){
    std::lock_guard<std::mutex> guard(job->queueMutex);if(job->stop)throw std::runtime_error("Session input is closed");if(job->queuedBytes+data.size()>4*1024*1024)throw std::runtime_error("Runtime input queue is full");job->outgoing.push_back(data);job->queuedBytes+=data.size();job->queueCv.notify_one();
}
static void RuntimeStop(const std::shared_ptr<RuntimeJob>& job){
    job->stop=true;job->queueCv.notify_all();HANDLE process=nullptr,group=nullptr;{std::lock_guard<std::mutex> guard(job->mutex);if(job->process)DuplicateHandle(GetCurrentProcess(),job->process,GetCurrentProcess(),&process,0,FALSE,DUPLICATE_SAME_ACCESS);if(job->processJob)DuplicateHandle(GetCurrentProcess(),job->processJob,GetCurrentProcess(),&group,0,FALSE,DUPLICATE_SAME_ACCESS);}
    if(group){TerminateJobObject(group,125);CloseHandle(group);}else if(process)TerminateProcess(process,125);if(process)CloseHandle(process);
}
static void RuntimeSendJson(const std::shared_ptr<RuntimeJob>& job,const SubJson& data){RuntimeSend(job,data.dump()+"\n");}
static void RuntimeTrace(const std::shared_ptr<RuntimeJob>& job,const std::string& label){std::lock_guard<std::mutex> guard(job->mutex);job->trace.push_back(label.substr(0,2000));if(job->trace.size()>200)job->trace.erase(0);}
static std::string RuntimeTranscript(const SubJson& args){
    std::string text;for(const auto& message:args.value("messages",SubJson::array())){if(message.value("transportError",false)||message.value("model","")=="System")continue;auto role=message.value("role","user");text+="<message role=\""+role+"\">\n"+message.value("content","")+"\n</message>\n";}return text;
}
static void RuntimeInstallCodex(const std::shared_ptr<RuntimeJob>& job){
    if(!RuntimeCodexExe().empty())return;
    {std::lock_guard<std::mutex> guard(job->mutex);job->status="installing";}
    RuntimeTrace(job,"Installing the official Codex CLI…");
    auto dir=g_dataDir+L"\\codex-runtime";fs::create_directories(dir);SubPrivatePath(dir);
    auto path=dir+L"\\install.ps1";
    const std::string script=R"PS($ErrorActionPreference='Stop'
[Net.ServicePointManager]::SecurityProtocol=[Net.SecurityProtocolType]::Tls12
$latest=Invoke-RestMethod 'https://registry.npmjs.org/@openai/codex/latest'
$alias=[string]$latest.optionalDependencies.'@openai/codex-win32-x64'
if($alias -notmatch '^npm:@openai/codex@([0-9]+\.[0-9]+\.[0-9]+-win32-x64)$'){throw 'Official Windows x64 package metadata is unavailable'}
$meta=Invoke-RestMethod ('https://registry.npmjs.org/@openai/codex/'+[Uri]::EscapeDataString($Matches[1]))
$url=[uri]$meta.dist.tarball
if($url.Scheme -ne 'https' -or $url.Host -ne 'registry.npmjs.org'){throw 'Invalid official package URL'}
$archive=Join-Path $PSScriptRoot 'codex.tgz'
Invoke-WebRequest -UseBasicParsing -Uri $url.AbsoluteUri -OutFile $archive
$expected=[string]$meta.dist.integrity
if(-not $expected.StartsWith('sha512-')){throw 'Missing SHA512 package integrity'}
$stream=[IO.File]::OpenRead($archive)
try{$hash=[Security.Cryptography.SHA512]::Create();$actual=[Convert]::ToBase64String($hash.ComputeHash($stream))}finally{$stream.Dispose();if($hash){$hash.Dispose()}}
if($actual -ne $expected.Substring(7)){throw 'Codex package integrity verification failed'}
& (Join-Path $env:SystemRoot 'System32\tar.exe') -xzf $archive -C $PSScriptRoot
if($LASTEXITCODE -ne 0){throw 'Codex extraction failed'}
Remove-Item -LiteralPath $archive
$env:CODEX_HOME=Join-Path $PSScriptRoot 'profile'
New-Item -ItemType Directory -Force -Path $env:CODEX_HOME | Out-Null
& (Join-Path $PSScriptRoot 'package\vendor\x86_64-pc-windows-msvc\bin\codex.exe') --version
if($LASTEXITCODE -ne 0){throw 'Codex verification failed'}
[IO.File]::WriteAllText((Join-Path $PSScriptRoot 'installed.ok'),[string]$meta.version)
)PS";
    WriteTextFileUtf8Atomic(path,script);SubPrivatePath(path);wchar_t system[MAX_PATH];GetSystemDirectoryW(system,MAX_PATH);
    auto result=SubRunClaude({L"-NoProfile",L"-NonInteractive",L"-ExecutionPolicy",L"Bypass",L"-File",path},"",{},false,std::wstring(system)+L"\\WindowsPowerShell\\v1.0\\powershell.exe",false,&job->stop);DeleteFileW(path.c_str());
    if(!result.value("ok",false)||RuntimeCodexExe().empty())throw std::runtime_error("Codex CLI installation failed. Check network access to registry.npmjs.org and retry.");
}

static SubJson RuntimeAuth(){std::lock_guard<std::mutex> guard(g_subscriptionMutex);auto vault=SubReadVault();auto grant=SubRefresh(vault,"openai");SubJson result={{"accessToken",grant.value("access","")},{"chatgptAccountId",grant.value("accountId","")}};return result;}
static std::string RuntimeLatestUser(const SubJson& args){auto messages=args.value("messages",SubJson::array());for(auto it=messages.rbegin();it!=messages.rend();++it)if(it->value("role","")=="user")return it->value("content","");return "";}
static void RuntimeClaudeHistory(const std::shared_ptr<RuntimeJob>& job,const std::wstring& directory,std::vector<std::wstring>& cli){
    auto messages=job->args.value("messages",SubJson::array());SubJson history=SubJson::array();for(const auto& m:messages)if(!m.value("content",std::string()).empty()&&!m.value("transportError",false)&&m.value("model","")!="System"&&(m.value("role","")=="user"||m.value("role","")=="assistant"))history.push_back(m);
    if(!history.empty()&&history.back().value("role","")=="user")history.erase(history.size()-1);
    if(history.empty())return;std::string transcript,parent,session=SubUuid();
    for(const auto& m:history){auto role=m.value("role","user"),uuid=SubUuid();SubJson message={{"role",role},{"content",m.value("content","")}};
        if(role=="assistant"){message["content"]=SubJson::array({{{"type","text"},{"text",m.value("content","")}}});message["type"]="message";message["id"]=uuid;message["model"]=job->args.value("model","sonnet");message["stop_reason"]="end_turn";message["usage"]={{"input_tokens",0},{"output_tokens",0}};}
        transcript+=SubJson({{"type",role},{"uuid",uuid},{"parentUuid",parent.empty()?SubJson(nullptr):SubJson(parent)},{"sessionId",session},{"isSidechain",false},{"cwd",job->args.value("root","")},{"message",message}}).dump()+"\n";parent=uuid;}
    auto path=directory+L"\\history.jsonl";WriteTextFileUtf8Atomic(path,transcript);SubPrivatePath(path);cli.insert(cli.end(),{L"--resume",path,L"--fork-session"});
}
static SubJson RuntimeCodexPolicy(const SubJson& args){auto access=args.value("access","ask");bool plan=args.value("mode","")=="Plan";return {{"approvalPolicy",plan?"on-request":access=="full"?"never":access=="auto"?"on-request":"untrusted"},{"sandbox",plan?"read-only":access=="full"?"danger-full-access":"workspace-write"}};}
static void RuntimeEvent(const std::shared_ptr<RuntimeJob>& job,const SubJson& event){
    const auto kind=job->kind;
    if(kind=="codex"){
        if(event.contains("id")&&!event.contains("method")){
            if(event["id"]==6){
                std::lock_guard<std::mutex> guard(job->mutex);
                if(event.contains("result")&&event["result"].is_object())job->rateLimits=event["result"];
                if(job->args.value("quotaOnly",false)){
                    job->status=job->rateLimits.is_object()?"completed":"error";
                    job->stop=true;
                }
                return;
            }
            if(event.contains("error"))throw std::runtime_error(event["error"].value("message","Codex request failed"));
            if(event["id"]==1){RuntimeSendJson(job,{{"method","initialized"}});auto auth=RuntimeAuth();auth["type"]="chatgptAuthTokens";RuntimeSendJson(job,{{"id",2},{"method","account/login/start"},{"params",auth}});}
            if(event["id"]==2){
                if(job->args.value("quotaOnly",false)){
                    RuntimeSendJson(job,{{"id",6},{"method","account/rateLimits/read"}});
                    return;
                }
                auto params=SubJson({{"model",job->args.value("model","")},{"cwd",job->args.value("root","")},{"approvalPolicy",RuntimeCodexPolicy(job->args)["approvalPolicy"]},{"sandbox",RuntimeCodexPolicy(job->args)["sandbox"]},{"developerInstructions",job->args.value("system","")},{"config",{{"mcp_servers",SubJson::object()}}}});auto session=job->args.value("sessionId","");if(!session.empty())params["threadId"]=session;RuntimeSendJson(job,{{"id",3},{"method",session.empty()?"thread/start":"thread/resume"},{"params",params}});}
            if(event["id"]==3){auto sessionId=event["result"]["thread"]["id"].get<std::string>();{std::lock_guard<std::mutex> guard(job->mutex);job->threadId=sessionId;}auto params=SubJson({{"threadId",job->threadId},{"input",SubJson::array({{{"type","text"},{"text",job->args.value("sessionId","").empty()?RuntimeTranscript(job->args):RuntimeLatestUser(job->args)}}})}});
                auto effort=SubReasoningEffort(job->args);
                if(!effort.empty())params["effort"]=effort;
                RuntimeSendJson(job,{{"id",4},{"method","turn/start"},{"params",params}});
            }
            return;
        }
        auto method=event.value("method","");auto p=event.value("params",SubJson::object());
        if(method=="account/rateLimits/updated" && p.is_object()){
            std::lock_guard<std::mutex> guard(job->mutex);
            job->rateLimits=p;
        }
        if(event.contains("id")){
            if(method=="account/chatgptAuthTokens/refresh"){{std::lock_guard<std::mutex> guard(g_subscriptionMutex);auto vault=SubReadVault();if(vault.contains("openai")){vault["openai"]["expires"]=0;SubWriteVault(vault);}}RuntimeSendJson(job,{{"id",event["id"]},{"result",RuntimeAuth()}});return;}
            if(method=="item/commandExecution/requestApproval"||method=="item/fileChange/requestApproval"){
                std::lock_guard<std::mutex> guard(job->mutex);job->approval={{"id",event["id"]},{"tool",method=="item/fileChange/requestApproval"?"file_change":"run_command"},{"input",p}};job->status="approval";return;
            }
            RuntimeSendJson(job,{{"id",event["id"]},{"error",{{"code",-32601},{"message","This host does not support this request"}}}});return;
        }
        if(method=="item/agentMessage/delta"){std::lock_guard<std::mutex> guard(job->mutex);if(job->text.size()<2*1024*1024)job->text+=p.value("delta","");}
        if(method=="item/started"||method=="item/completed"){
            const auto item=p.value("item",SubJson::object());
            if(item.value("type","")=="imageGeneration"){
                std::lock_guard<std::mutex> guard(job->mutex);
                const auto id=item.value("id","");
                if(method=="item/started")job->generatingImages.insert(id);
                else {
                    job->generatingImages.erase(id);
                    const auto path=item.find("savedPath");
                    if(path!=item.end()&&path->is_string()&&!path->get_ref<const std::string&>().empty()&&
                       job->generatedImages.size()<6&&std::find(job->generatedImages.begin(),job->generatedImages.end(),*path)==job->generatedImages.end())
                        job->generatedImages.push_back(*path);
                }
            }
        }
        if(method=="item/completed"){
            auto item=p.value("item",SubJson::object());
            if(item.value("type","")=="reasoning"&&item.contains("summary")&&item["summary"].is_array()){
                std::lock_guard<std::mutex> guard(job->mutex);
                for(const auto& part:item["summary"]){
                    if(!part.is_string())continue;
                    const auto& text=part.get_ref<const std::string&>();
                    if(text.empty()||job->reasoningSummary.size()+text.size()+2>16000)continue;
                    if(!job->reasoningSummary.empty())job->reasoningSummary+="\n\n";
                    job->reasoningSummary+=text;
                }
            }
        }
        if(method=="item/started"){auto item=p.value("item",SubJson::object());RuntimeTrace(job,item.value("type","item")+": "+item.value("command",std::string()));}
        if(method=="turn/completed"){auto turn=p.value("turn",SubJson::object());std::lock_guard<std::mutex> guard(job->mutex);job->status=turn.value("status","")=="completed"?"completed":"error";if(job->status=="error")job->error="Codex did not complete the turn. Check the account limit and model.";job->stop=true;}
        if(method=="thread/tokenUsage/updated"){
            const auto total=p.value("tokenUsage",SubJson::object()).value("total",SubJson::object());
            std::lock_guard<std::mutex> guard(job->mutex);
            job->usage={{"input_tokens",total.value("inputTokens",0LL)},{"output_tokens",total.value("outputTokens",0LL)}};
            if(total.contains("cachedInputTokens"))job->usage["cached_tokens"]=total["cachedInputTokens"];
        }
        if(method=="error"){
            RuntimeTrace(job,"error: "+p.dump().substr(0,1500));
            // Codex emits this notification for transient stream failures with
            // willRetry=true; the runtime retries on its own. Treating it as
            // fatal aborted real turns that would otherwise complete.
            if(p.value("willRetry",false))return;
            std::string message="Codex runtime error";
            if(p.contains("error")&&p["error"].is_object()&&p["error"].contains("message"))message=p["error"].value("message",message);
            else if(p.contains("error")&&p["error"].is_string())message=p["error"].get<std::string>();
            throw std::runtime_error(message);
        }
    }else if(kind=="claude"){
        auto type=event.value("type","");
        if(type=="control_response"&&event.value("response",SubJson::object()).value("subtype","")=="error")throw std::runtime_error("Claude Code initialization failed. Update its official CLI.");
        if(type=="control_response"&&event.value("response",SubJson::object()).value("request_id","")=="dictator-init")RuntimeSendJson(job,{{"type","user"},{"message",{{"role","user"},{"content",RuntimeLatestUser(job->args)}}}});
        if(type=="control_request"){
            auto request=event.value("request",SubJson::object());
            if(request.value("subtype","")=="can_use_tool"){std::lock_guard<std::mutex> guard(job->mutex);job->approval={{"id",event["request_id"]},{"tool",request.value("tool_name","tool")},{"input",request.value("input",SubJson::object())}};job->status="approval";}
            else RuntimeSendJson(job,{{"type","control_response"},{"response",{{"subtype","error"},{"request_id",event["request_id"]},{"error","Unsupported control request"}}}});
        }
        if(type=="assistant"){
            auto message=event.value("message",SubJson::object());for(const auto& part:message.value("content",SubJson::array())){auto t=part.value("type","");if(t=="text"){std::lock_guard<std::mutex> guard(job->mutex);if(job->text.size()<2*1024*1024)job->text+=part.value("text","")+"\n";}if(t=="tool_use")RuntimeTrace(job,part.value("name","tool"));}
        }
        if(type=="result"){std::lock_guard<std::mutex> guard(job->mutex);job->status=event.value("is_error",false)?"error":"completed";if(event.contains("result")&&event["result"].is_string())job->text=event["result"];if(job->status=="error")job->error="Claude Code did not complete the task. Check the login, limit and action log.";job->usage=event.value("usage",SubJson::object());job->stop=true;}
    }
}
static std::string RuntimeBase64(const std::string& value){DWORD length=0;CryptBinaryToStringA(reinterpret_cast<const BYTE*>(value.data()),(DWORD)value.size(),CRYPT_STRING_BASE64|CRYPT_STRING_NOCRLF,nullptr,&length);std::string result(length,0);CryptBinaryToStringA(reinterpret_cast<const BYTE*>(value.data()),(DWORD)value.size(),CRYPT_STRING_BASE64|CRYPT_STRING_NOCRLF,result.data(),&length);result.resize(length);return result;}
// A real Windows pseudoconsole: child programs receive console handles, not redirected stdin.
static void RuntimeTerminal(const std::shared_ptr<RuntimeJob>& job){
    using CreateFn=HRESULT(WINAPI*)(COORD,HANDLE,HANDLE,DWORD,HANDLE*);using CloseFn=void(WINAPI*)(HANDLE);
    auto kernel=GetModuleHandleW(L"kernel32.dll");auto create=reinterpret_cast<CreateFn>(GetProcAddress(kernel,"CreatePseudoConsole"));auto close=reinterpret_cast<CloseFn>(GetProcAddress(kernel,"ClosePseudoConsole"));
    HANDLE inputRead=nullptr,inputWrite=nullptr,outputRead=nullptr,outputWrite=nullptr,pty=nullptr,group=nullptr;PROCESS_INFORMATION pi{};LPPROC_THREAD_ATTRIBUTE_LIST attrs=nullptr;std::vector<BYTE> storage;std::thread reader,writer;
    try{
        if(!create||!close)throw std::runtime_error("Interactive PowerShell requires Windows 10 1809 or later");
        if(!CreatePipe(&inputRead,&inputWrite,nullptr,0)||!CreatePipe(&outputRead,&outputWrite,nullptr,0))throw std::runtime_error("Could not create terminal pipes");
        COORD size{static_cast<SHORT>(std::clamp(job->args.value("cols",100),20,500)),static_cast<SHORT>(std::clamp(job->args.value("rows",30),5,200))};
        if(FAILED(create(size,inputRead,outputWrite,0,&pty)))throw std::runtime_error("Could not create Windows pseudoconsole");
        SIZE_T bytes=0;InitializeProcThreadAttributeList(nullptr,1,0,&bytes);storage.resize(bytes);attrs=reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());if(!InitializeProcThreadAttributeList(attrs,1,0,&bytes)||!UpdateProcThreadAttribute(attrs,0,0x00020016,pty,sizeof(HANDLE),nullptr,nullptr))throw std::runtime_error("Could not attach the pseudoconsole");
        wchar_t system[MAX_PATH]{};GetSystemDirectoryW(system,MAX_PATH);std::wstring exe=std::wstring(system)+L"\\WindowsPowerShell\\v1.0\\powershell.exe";std::wstring line=SubQuote(exe)+L" -NoLogo -NoExit";if(job->args.value("noProfile",false))line+=L" -NoProfile";std::vector<wchar_t> command(line.begin(),line.end());command.push_back(0);
        STARTUPINFOEXW si{};si.StartupInfo.cb=sizeof(si);si.StartupInfo.dwFlags=STARTF_USESTDHANDLES;si.StartupInfo.hStdInput=nullptr;si.StartupInfo.hStdOutput=nullptr;si.StartupInfo.hStdError=nullptr;si.lpAttributeList=attrs;
        const auto root=Utf8ToWide(job->args.value("root",""));if(!CreateProcessW(exe.c_str(),command.data(),nullptr,nullptr,FALSE,EXTENDED_STARTUPINFO_PRESENT|CREATE_SUSPENDED,nullptr,root.c_str(),&si.StartupInfo,&pi))throw std::runtime_error("Could not launch interactive PowerShell");

        group=CreateJobObjectW(nullptr,nullptr);if(group){JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};limits.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;SetInformationJobObject(group,JobObjectExtendedLimitInformation,&limits,sizeof(limits));AssignProcessToJobObject(group,pi.hProcess);}
        {std::lock_guard<std::mutex> guard(job->mutex);job->process=pi.hProcess;job->processJob=group;job->pseudoConsole=pty;job->status="running";}
        {std::lock_guard<std::mutex> guard(job->writeMutex);job->input=inputWrite;inputWrite=nullptr;}
        reader=std::thread([job,outputRead](){char buffer[16384];DWORD got=0;while(ReadFile(outputRead,buffer,sizeof(buffer),&got,nullptr)&&got){std::lock_guard<std::mutex> lock(job->mutex);job->text.append(buffer,got);job->terminalEnd+=got;if(job->text.size()>2*1024*1024){auto removed=job->text.size()-1024*1024;job->text.erase(0,removed);job->terminalBase+=removed;}}});
        writer=std::thread([job](){try{for(;;){std::string value;{std::unique_lock<std::mutex> lock(job->queueMutex);job->queueCv.wait(lock,[&](){return job->stop||!job->outgoing.empty();});if(job->stop)break;value=std::move(job->outgoing.front());job->outgoing.pop_front();job->queuedBytes-=value.size();}RuntimeWrite(job,value);}}catch(...){job->stop=true;}});
        ResumeThread(pi.hThread);
        while(!job->stop&&WaitForSingleObject(pi.hProcess,50)==WAIT_TIMEOUT){if(!SubOwnerActive(job->owner))job->stop=true;}
        DWORD terminalExit=0;GetExitCodeProcess(pi.hProcess,&terminalExit);RuntimeTrace(job,"Terminal exit code: "+std::to_string(terminalExit));
        {std::lock_guard<std::mutex> guard(job->mutex);job->status=job->stop?"stopped":"completed";}
    }catch(const std::exception& e){std::lock_guard<std::mutex> guard(job->mutex);job->status="error";job->error=e.what();}
    job->stop=true;job->queueCv.notify_all();if(group)TerminateJobObject(group,125);else if(pi.hProcess)TerminateProcess(pi.hProcess,125);
    {std::lock_guard<std::mutex> guard(job->mutex);job->process=nullptr;job->processJob=nullptr;job->pseudoConsole=nullptr;}
    if(inputRead){CloseHandle(inputRead);inputRead=nullptr;}if(outputWrite){CloseHandle(outputWrite);outputWrite=nullptr;}
    // Keep draining output while ClosePseudoConsole flushes it, as required by ConPTY.
    if(pty&&close)close(pty);if(writer.joinable())writer.join();if(reader.joinable())reader.join();
    {std::lock_guard<std::mutex> guard(job->writeMutex);if(job->input)CloseHandle(job->input);job->input=nullptr;}
    if(attrs)DeleteProcThreadAttributeList(attrs);if(group)CloseHandle(group);if(pi.hThread)CloseHandle(pi.hThread);if(pi.hProcess)CloseHandle(pi.hProcess);for(auto h:{inputRead,inputWrite,outputRead,outputWrite})if(h)CloseHandle(h);job->finished=true;
}

#include "opencode_cli.h"
static void RuntimeProcess(const std::shared_ptr<RuntimeJob>& job){
    DesktopProfileBinding binding(job->owner);
    if(!SubOwnerActive(job->owner)){
        std::lock_guard<std::mutex> guard(job->mutex);
        job->status="stopped";job->stop=true;job->finished=true;return;
    }
    if(job->kind=="terminal"){RuntimeTerminal(job);return;}
    HANDLE read=nullptr,write=nullptr,in=nullptr,errRead=nullptr,errWrite=nullptr,jobHandle=nullptr,inputWrite=nullptr;PROCESS_INFORMATION pi{};std::thread writer;
    auto privateDir=DesktopProfileDirectory()+L"\\sessions\\"+Utf8ToWide(job->id);
    try{
        const bool openCode=job->kind=="opencode-cli";
        const auto root=openCode?privateDir+L"\\work":Utf8ToWide(job->args.value("root",""));
        if(!openCode&&(root.empty()||!fs::is_directory(root)))throw std::runtime_error("Choose an existing working folder before starting Agent or Terminal");
        fs::create_directories(privateDir);SubPrivatePath(privateDir);
        std::wstring exe;std::vector<std::wstring> args;std::map<std::wstring,std::wstring> overrides;
        if(openCode){
            fs::create_directories(root);
            exe=UltraOpenCodeExe();
            args={L"run",L"--print-logs",L"--log-level",L"ERROR",L"--format",L"json",L"--agent",L"dictator",L"--model",Utf8ToWide(job->args.at("model").get<std::string>()),L"--title",L"UltraCode"};
            overrides=UltraOpenCodeEnvironment(privateDir);
        }else if(job->kind=="codex"){
            if(job->args.value("quotaOnly",false)){
                if(RuntimeCodexExe().empty())throw std::runtime_error("Codex CLI is unavailable");
            }else RuntimeInstallCodex(job);
            exe=RuntimeCodexExe();args={L"app-server",L"--listen",L"stdio://"};auto home=DesktopProfileDirectory()+L"\\codex-home";fs::create_directories(home);SubPrivatePath(home);overrides[L"CODEX_HOME"]=home;overrides[L"OPENAI_API_KEY"]=L"";overrides[L"OPENAI_BASE_URL"]=L"";}
        else if(job->kind=="claude"){
            if(SubClaudeExe().empty())throw std::runtime_error("Connect Claude Code in subscriptions to install its official runtime first");
            exe=SubClaudeExe();SubJson grant;{std::lock_guard<std::mutex> guard(g_subscriptionMutex);auto vault=SubReadVault();grant=SubRefresh(vault,"anthropic");}
            auto system=privateDir+L"\\system.txt";WriteTextFileUtf8Atomic(system,job->args.value("system",""));SubPrivatePath(system);
            args={L"--print",L"--input-format",L"stream-json",L"--output-format",L"stream-json",L"--verbose",L"--permission-prompt-tool",L"stdio",L"--permission-mode",job->args.value("mode","")=="Plan"?L"plan":job->args.value("access","ask")=="full"?L"bypassPermissions":job->args.value("access","ask")=="auto"?L"acceptEdits":L"manual",L"--model",Utf8ToWide(job->args.value("model","sonnet")),L"--append-system-prompt-file",system,L"--strict-mcp-config",L"--setting-sources",L"",L"--no-session-persistence"};
            SubClaudeEffort(args,job->args);
            RuntimeClaudeHistory(job,privateDir,args);
            overrides={{L"CLAUDE_CODE_USE_BEDROCK",L""},{L"CLAUDE_CODE_USE_VERTEX",L""},{L"CLAUDE_CODE_USE_FOUNDRY",L""},{L"ANTHROPIC_PROFILE",L""},{L"ANTHROPIC_ORGANIZATION_ID",L""},{L"ANTHROPIC_FEDERATION_RULE_ID",L""},{L"CLAUDE_CODE_OAUTH_TOKEN",Utf8ToWide(grant.value("access",""))},{L"ANTHROPIC_API_KEY",L""},{L"ANTHROPIC_AUTH_TOKEN",L""},{L"ANTHROPIC_BASE_URL",L""},{L"CLAUDECODE",L""},{L"CLAUDE_CONFIG_DIR",DesktopProfileDirectory()+L"\\claude-runtime"}};
        }else if(job->kind=="terminal"){wchar_t system[MAX_PATH];GetSystemDirectoryW(system,MAX_PATH);exe=std::wstring(system)+L"\\WindowsPowerShell\\v1.0\\powershell.exe";auto script=privateDir+L"\\terminal.ps1";WriteTextFileUtf8Atomic(script,R"PS([Console]::InputEncoding = New-Object Text.UTF8Encoding($false)
[Console]::OutputEncoding = New-Object Text.UTF8Encoding($false)
$OutputEncoding = [Console]::OutputEncoding
$ErrorActionPreference = 'Continue'
[Console]::WriteLine('Windows PowerShell ' + $PSVersionTable.PSVersion.ToString())
[Console]::WriteLine('PS ' + (Get-Location).Path + '>')
while ($null -ne ($dictatorLine = [Console]::ReadLine())) {
    try {
        $dictatorCommand = [Text.Encoding]::UTF8.GetString([Convert]::FromBase64String($dictatorLine))
        [Console]::WriteLine('PS ' + (Get-Location).Path + '> ' + $dictatorCommand)
        . ([ScriptBlock]::Create($dictatorCommand)) 2>&1 | Out-String -Stream -Width 240 | ForEach-Object { [Console]::WriteLine($_) }
    } catch { [Console]::WriteLine($_.ToString()) }
    [Console]::WriteLine('PS ' + (Get-Location).Path + '>')
}
)PS");args={L"-NoLogo",L"-NoProfile",L"-NonInteractive",L"-ExecutionPolicy",L"Bypass",L"-File",script};}
        else throw std::runtime_error("Unsupported runtime");
        if(job->stop)throw std::runtime_error("Agent stopped");
        SECURITY_ATTRIBUTES sa{sizeof(sa),nullptr,TRUE};
        if(!CreatePipe(&read,&write,&sa,0)||!CreatePipe(&in,&inputWrite,&sa,0)||!CreatePipe(&errRead,&errWrite,&sa,0))throw std::runtime_error("Cannot create runtime pipes");
        for(auto handle:{read,inputWrite,errRead})SetHandleInformation(handle,HANDLE_FLAG_INHERIT,0);
        std::map<std::wstring,std::wstring> env;auto block=openCode?nullptr:GetEnvironmentStringsW();for(auto p=block;p&&*p;p+=wcslen(p)+1){std::wstring entry=p;auto eq=entry.find('=',entry[0]==L'='?1:0);if(eq!=std::wstring::npos)env[entry.substr(0,eq)]=entry.substr(eq+1);}if(block)FreeEnvironmentStringsW(block);
        for(const auto* name:{L"DEBUG",L"RUST_LOG",L"CLAUDE_CODE_DEBUG",L"CLAUDE_CODE_DEBUG_LOGS_DIR"})overrides[name]=L"";
        for(const auto& pair:overrides){for(auto it=env.begin();it!=env.end();){if(_wcsicmp(it->first.c_str(),pair.first.c_str())==0)it=env.erase(it);else++it;}if(!pair.second.empty())env[pair.first]=pair.second;}
        std::wstring environment;for(const auto& pair:env){environment+=pair.first+L"="+pair.second;environment.push_back(0);}environment.push_back(0);
        std::wstring command=SubQuote(exe);for(const auto& arg:args)command+=L" "+SubQuote(arg);std::vector<wchar_t> line(command.begin(),command.end());line.push_back(0);
        STARTUPINFOW si{};si.cb=sizeof(si);si.dwFlags=STARTF_USESTDHANDLES|STARTF_USESHOWWINDOW;si.wShowWindow=SW_HIDE;si.hStdInput=in;si.hStdOutput=write;si.hStdError=errWrite;
        bool created=CreateProcessW(exe.c_str(),line.data(),nullptr,nullptr,TRUE,CREATE_NO_WINDOW|CREATE_UNICODE_ENVIRONMENT,environment.data(),root.c_str(),&si,&pi)!=FALSE;SecureZeroMemory(environment.data(),environment.size()*sizeof(wchar_t));
        CloseHandle(in);in=nullptr;CloseHandle(write);write=nullptr;CloseHandle(errWrite);errWrite=nullptr;if(!created){CloseHandle(inputWrite);inputWrite=nullptr;throw std::runtime_error("Could not launch the official runtime");}
        jobHandle=CreateJobObjectW(nullptr,nullptr);if(jobHandle){JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};limits.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;SetInformationJobObject(jobHandle,JobObjectExtendedLimitInformation,&limits,sizeof(limits));AssignProcessToJobObject(jobHandle,pi.hProcess);}
        {std::lock_guard<std::mutex> guard(job->writeMutex);job->input=inputWrite;inputWrite=nullptr;}
        {std::lock_guard<std::mutex> guard(job->mutex);job->process=pi.hProcess;job->processJob=jobHandle;}
        if(openCode)RuntimeSend(job,job->args.at("prompt").get<std::string>());
        else if(job->kind=="codex")RuntimeSendJson(job,{{"id",1},{"method","initialize"},{"params",{{"clientInfo",{{"name","dictator"},{"title","Dictator"},{"version","2.12.9"}}},{"capabilities",{{"experimentalApi",true}}}}}});
        else if(job->kind=="claude")RuntimeSendJson(job,{{"type","control_request"},{"request_id","dictator-init"},{"request",{{"subtype","initialize"},{"hooks",SubJson::object()}}}});

        writer=std::thread([job](){try{for(;;){std::string data;{std::unique_lock<std::mutex> lock(job->queueMutex);job->queueCv.wait(lock,[&](){return job->stop||!job->outgoing.empty();});if(job->stop)break;data=std::move(job->outgoing.front());job->outgoing.pop_front();job->queuedBytes-=data.size();}RuntimeWrite(job,data);if(job->kind=="opencode-cli"){
                std::lock_guard<std::mutex> guard(job->writeMutex);
                CloseHandle(job->input);job->input=nullptr;break;
            }}}catch(const std::exception& e){if(!job->stop){std::lock_guard<std::mutex> guard(job->mutex);job->status="error";job->error=e.what();job->stop=true;}}});
        {std::lock_guard<std::mutex> guard(job->mutex);job->status="running";}
        std::string pending,openCodeDiagnostic;bool exited=false;
        auto openCodeLastOutput=job->began;
        while(!job->stop){
            if(!SubOwnerActive(job->owner)){job->stop=true;break;}
            for(auto pipe:{read,errRead}){DWORD available=0;while(PeekNamedPipe(pipe,nullptr,0,nullptr,&available,nullptr)&&available){char bytes[8192];DWORD got=0;if(!ReadFile(pipe,bytes,std::min<DWORD>(sizeof(bytes),available),&got,nullptr)||!got)break;
                if(pipe==errRead){if(openCode)UltraOpenCodeDiagnostic(openCodeDiagnostic,bytes,got);else if(job->kind=="terminal"){std::lock_guard<std::mutex> guard(job->mutex);job->text.append(bytes,got);}continue;}
                if(job->kind=="terminal"){std::lock_guard<std::mutex> guard(job->mutex);job->text.append(bytes,got);if(job->text.size()>2*1024*1024)job->text.erase(0,job->text.size()-1024*1024);}
                else {if(openCode)openCodeLastOutput=GetTickCount64();pending.append(bytes,got);if(pending.size()>4*1024*1024)throw std::runtime_error("Runtime message too large");size_t pos;while((pos=pending.find('\n'))!=std::string::npos){auto raw=pending.substr(0,pos);pending.erase(0,pos+1);auto event=SubJson::parse(raw,nullptr,false);if(event.is_object()){if(openCode)UltraOpenCodeEvent(job,event);else RuntimeEvent(job,event);}}}
            }}
            if(WaitForSingleObject(pi.hProcess,30)==WAIT_OBJECT_0){if(exited)break;exited=true;}
            if(openCode){
                auto now=GetTickCount64();
                if(now-openCodeLastOutput>60000||now-job->began>180000)throw std::runtime_error("opencode_timeout");
            }
            if(job->kind!="terminal"&&GetTickCount64()-job->began>(job->args.value("quotaOnly",false)?12000:1800000))throw std::runtime_error("Agent runtime timed out");
        }
        if(openCode&&exited&&!job->stop){
            if(!openCodeDiagnostic.empty())UltraOpenCodeDiagnostic(openCodeDiagnostic,"\n",1);
            if(!pending.empty()){
                const auto last=SubJson::parse(pending,nullptr,false);
                if(last.is_object())UltraOpenCodeEvent(job,last);
            }
        }
        {std::lock_guard<std::mutex> guard(job->mutex);if(job->kind=="terminal"&&!job->stop)job->status="completed";if(job->status!="completed"&&job->status!="error"){job->status=job->stop?"stopped":"error";if(!job->stop)job->error=openCode?"opencode_unavailable":"Runtime exited before completing the request. Reconnect the provider or update its CLI.";}job->approval=nullptr;}
    }catch(const std::exception& e){std::lock_guard<std::mutex> guard(job->mutex);job->status=job->stop?"stopped":"error";job->error=e.what();job->approval=nullptr;}
    job->stop=true;job->queueCv.notify_all();
    {std::lock_guard<std::mutex> guard(job->mutex);job->process=nullptr;job->processJob=nullptr;}
    if(jobHandle){TerminateJobObject(jobHandle,125);CloseHandle(jobHandle);jobHandle=nullptr;}else if(pi.hProcess&&WaitForSingleObject(pi.hProcess,0)!=WAIT_OBJECT_0)TerminateProcess(pi.hProcess,125);
    if(writer.joinable())writer.join();
    {std::lock_guard<std::mutex> guard(job->writeMutex);if(job->input)CloseHandle(job->input);job->input=nullptr;}
    if(jobHandle)CloseHandle(jobHandle);if(pi.hProcess){if(WaitForSingleObject(pi.hProcess,0)!=WAIT_OBJECT_0)TerminateProcess(pi.hProcess,125);CloseHandle(pi.hProcess);}if(pi.hThread)CloseHandle(pi.hThread);for(auto handle:{read,write,in,errRead,errWrite,inputWrite})if(handle)CloseHandle(handle);
    std::error_code ec;fs::remove_all(privateDir,ec);{std::lock_guard<std::mutex> guard(job->mutex);job->args=SubJson::object();}job->finished=true;
}
static SubJson RuntimeEndpoint(const std::string& action,const std::string& body,const std::string& query){
    try{
        if(!SubOwnerActive(RequestDesktopProfile()))throw std::runtime_error("Profile changed");
        auto args=body.empty()?SubJson::object():SubJson::parse(body);
        if(action=="status")return {{"ok",true},{"codexInstalled",!RuntimeCodexExe().empty()},{"claudeInstalled",!SubClaudeExe().empty()},
            {"openCodeFreeModels",FileExistsW(UltraOpenCodeExe())?SubJson(UltraOpenCodeModels()):SubJson::array()}};
        if(action=="quota"){
            if(RuntimeCodexExe().empty()||g_runtimeShuttingDown)return {{"ok",true},{"rateLimits",nullptr}};
            auto job=std::make_shared<RuntimeJob>();
            job->id=RandomHex(20);
            job->kind="codex";
            fs::create_directories(DesktopProfileDirectory());
            job->args={{"quotaOnly",true},{"root",WideToUtf8(DesktopProfileDirectory())}};
            RuntimeProcess(job);
            if(!SubOwnerActive(job->owner))throw std::runtime_error("Profile changed");
            return {{"ok",true},{"rateLimits",job->rateLimits}};
        }
        if(action=="start"){
            auto access=args.value("access","ask");if(access!="ask"&&access!="auto"&&access!="full")throw std::runtime_error("Invalid access policy");auto job=std::make_shared<RuntimeJob>();job->id=RandomHex(20);job->kind=args.value("kind","");job->args=args;
            if(job->kind=="opencode-cli")job->args=UltraOpenCodeRequest(args);
            else {auto info=WorkspaceInfo(args.value("root",""));if(!info.value("exists",false))throw std::runtime_error("Choose a working folder first");job->args["root"]=info["root"];}
            {std::lock_guard<std::mutex> guard(g_runtimeMutex);if(g_runtimeShuttingDown)throw std::runtime_error("Application is closing");if(g_runtimeJobs.size()>=16){for(auto it=g_runtimeJobs.begin();it!=g_runtimeJobs.end();){auto held=it->second;std::lock_guard<std::mutex> lock(held->mutex);if(it->second->status=="completed"||it->second->status=="error"||it->second->status=="stopped")it=g_runtimeJobs.erase(it);else++it;}if(g_runtimeJobs.size()>=16)throw std::runtime_error("Close an existing runtime tab first");}g_runtimeJobs[job->id]=job;}
            std::thread([job](){RuntimeProcess(job);}).detach();return {{"ok",true},{"id",job->id}};
        }
        auto id=args.value("id",QueryParam(query,"id"));std::shared_ptr<RuntimeJob> job;{std::lock_guard<std::mutex> guard(g_runtimeMutex);auto it=g_runtimeJobs.find(id);if(it==g_runtimeJobs.end()||!SubOwnerActive(it->second->owner))throw std::runtime_error("Session not found");job=it->second;}
        if(action=="poll"){std::lock_guard<std::mutex> guard(job->mutex);SubJson result={{"ok",true},{"id",id},{"status",job->status},{"text",job->text},{"error",job->error},{"approval",job->approval},{"usage",job->usage},{"sessionId",job->threadId},{"trace",job->trace},{"reasoningSummary",job->reasoningSummary},{"generatedImages",job->generatedImages},{"imagePending",!job->generatingImages.empty()},{"rateLimits",job->rateLimits}};if(job->kind=="terminal"){auto offsetText=QueryParam(query,"offset");uint64_t offset=job->terminalBase;try{if(!offsetText.empty())offset=std::stoull(offsetText);}catch(...){}const auto requested=offset;offset=std::clamp(offset,job->terminalBase,job->terminalEnd);auto data=job->text.substr(static_cast<size_t>(offset-job->terminalBase));result["dataBase64"]=RuntimeBase64(data);result["offset"]=job->terminalEnd;result["reset"]=offsetText.empty()||requested<job->terminalBase;result["finished"]=job->finished.load();result.erase("text");}return result;}
        if(action=="resize"){using ResizeFn=HRESULT(WINAPI*)(HANDLE,COORD);auto resize=reinterpret_cast<ResizeFn>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"),"ResizePseudoConsole"));std::lock_guard<std::mutex> lock(job->mutex);if(job->kind!="terminal"||!job->pseudoConsole||!resize)throw std::runtime_error("Terminal is not ready");COORD size{static_cast<SHORT>(std::clamp(args.value("cols",100),20,500)),static_cast<SHORT>(std::clamp(args.value("rows",30),5,200))};if(FAILED(resize(job->pseudoConsole,size)))throw std::runtime_error("Could not resize terminal");return {{"ok",true}};}
        if(action=="stop"){RuntimeStop(job);return {{"ok",true}};}
        if(action=="write"){if(job->kind!="terminal")throw std::runtime_error("Only terminal sessions accept raw input");{std::lock_guard<std::mutex> guard(job->mutex);if(job->status!="running"&&job->status!="starting")throw std::runtime_error("Terminal is not ready");}auto input=args.contains("bytesBase64")?Base64Decode(args.value("bytesBase64","")):args.value("text","");if(input.size()>65536)throw std::runtime_error("Input too large");RuntimeSend(job,input+(args.value("raw",false)?"":"\r"));return {{"ok",true}};}
        if(action=="answer"){
            SubJson approval;{std::lock_guard<std::mutex> guard(job->mutex);approval=job->approval;if(approval.is_null()||approval["id"]!=args["requestId"])throw std::runtime_error("Approval is no longer pending");}
            bool allow=args.value("allow",false)&&job->args.value("mode","")!="Plan";
            if(job->kind=="codex")RuntimeSendJson(job,{{"id",approval["id"]},{"result",{{"decision",allow?"accept":"decline"}}}});
            else RuntimeSendJson(job,{{"type","control_response"},{"response",{{"subtype","success"},{"request_id",approval["id"]},{"response",allow?SubJson({{"behavior","allow"},{"updatedInput",approval["input"]}}):SubJson({{"behavior","deny"},{"message","User declined this action"}})}}}});
            {std::lock_guard<std::mutex> guard(job->mutex);job->approval=nullptr;job->status="running";}return {{"ok",true}};
        }
        throw std::runtime_error("Unknown runtime action");
    }catch(const std::exception& e){return {{"ok",false},{"error",e.what()}};}
}

static void RuntimeStopAll(){g_runtimeShuttingDown=true;std::vector<std::shared_ptr<RuntimeJob>> jobs;{std::lock_guard<std::mutex> guard(g_runtimeMutex);for(const auto& item:g_runtimeJobs)jobs.push_back(item.second);}for(const auto& job:jobs)RuntimeStop(job);auto began=GetTickCount64();for(;;){bool finished=true;for(const auto& job:jobs)if(!job->finished)finished=false;if(finished||GetTickCount64()-began>5000)break;Sleep(20);}}
