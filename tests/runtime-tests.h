static int RuntimeFixtureMain(int argc,char** argv){
    using J=nlohmann::json;bool codex=argc>1&&std::string(argv[1])=="app-server",claude=false;for(int i=1;i<argc;i++)if(std::string(argv[i])=="stream-json")claude=true;if(!codex&&!claude)return -1;
    auto emit=[](const J& j){std::cout<<j.dump()<<std::endl;};std::string line;bool approved=false;
    while(std::getline(std::cin,line)){
        auto j=J::parse(line,nullptr,false);if(!j.is_object())continue;
        if(codex){
            auto method=j.value("method","");
            if(method=="initialize"){assert(j["params"]["clientInfo"]["name"]=="dictator");assert(j["params"]["capabilities"]["experimentalApi"]==true);emit({{"id",j["id"]},{"result",J::object()}});}
            if(method=="account/login/start"){assert(j["params"]["type"]=="chatgptAuthTokens");assert(j["params"]["accessToken"]=="RUNTIME_ACCESS_FIXTURE");emit({{"id",j["id"]},{"result",{{"type","chatgptAuthTokens"}}}});}
            if(method=="account/rateLimits/read"){
                emit({{"id",j["id"]},{"result",{{"rateLimits",{{"primary",{{"usedPercent",27},{"windowDurationMins",300},{"resetsAt",1797076800}}},{"secondary",nullptr}}}}}});
                return 0;
            }
            if(method=="thread/start"){assert(j["params"]["approvalPolicy"]=="untrusted");assert(j["params"]["developerInstructions"]=="RUNTIME_SYSTEM_FIXTURE");assert(!j["params"].contains("baseInstructions"));emit({{"id",j["id"]},{"result",{{"thread",{{"id","runtime-thread-fixture"}}}}}});}
            if(method=="turn/start"){emit({{"id",j["id"]},{"result",{{"turn",{{"id","runtime-turn"}}}}}});emit({{"id","approval-fixture"},{"method","item/commandExecution/requestApproval"},{"params",{{"command","fixture write"},{"cwd","."}}}});}
            if(j.value("id",J())==J("approval-fixture")&&j.contains("result")){approved=j["result"]["decision"]=="accept";if(approved)WriteTextFileUtf8Atomic(L"runtime-codex.txt","APPROVED_CODEX_FIXTURE");emit({{"method","item/agentMessage/delta"},{"params",{{"delta",approved?"CODEX_APPROVED":"CODEX_DECLINED"}}}});emit({{"method","turn/completed"},{"params",{{"turn",{{"status","completed"}}}}}});return 0;}
        }else{
            if(j.value("type","")=="control_request"&&j.value("request_id","")=="dictator-catalog"){emit(J::parse(R"FIX({"type":"control_response","response":{"subtype":"success","request_id":"dictator-catalog","response":{"models":[{"value":"sonnet","resolvedModel":"claude-sonnet-5-5","description":"Sonnet 5.5 · Fixture"},{"value":"opus","resolvedModel":"claude-opus-5-5","description":"Opus 5.5 · Fixture"}]}}})FIX"));return 0;}
            if(j.value("type","")=="control_request"){assert(j["request"]["subtype"]=="initialize");emit({{"type","control_response"},{"response",{{"subtype","success"},{"request_id",j["request_id"]},{"response",J::object()}}}});}
            if(j.value("type","")=="user"){assert(j["message"]["content"].get<std::string>().find("RUNTIME_USER_FIXTURE")!=std::string::npos);emit({{"type","control_request"},{"request_id","claude-approval-fixture"},{"request",{{"subtype","can_use_tool"},{"tool_name","Write"},{"input",{{"file_path","runtime-claude.txt"},{"content","APPROVED_CLAUDE_FIXTURE"}}}}}});}
            if(j.value("type","")=="control_response"){approved=j["response"]["response"]["behavior"]=="allow";if(approved)WriteTextFileUtf8Atomic(L"runtime-claude.txt","APPROVED_CLAUDE_FIXTURE");emit({{"type","result"},{"is_error",false},{"result",approved?"CLAUDE_APPROVED":"CLAUDE_DECLINED"},{"usage",{{"input_tokens",5},{"output_tokens",3}}}});return 0;}
        }
    }return 0;
}
static nlohmann::json RuntimeAwait(const std::string& id,const std::function<bool(const nlohmann::json&)>& condition){
    auto began=GetTickCount64();nlohmann::json result;do{result=RuntimeEndpoint("poll","","id="+id);if(result.contains("dataBase64")){auto raw=Base64Decode(result["dataBase64"]);if(raw.find("\x1b[6n")!=std::string::npos)RuntimeEndpoint("write",SubJson({{"id",id},{"raw",true},{"text","\x1b[1;1R"}}).dump(),"");result["text"]=std::regex_replace(raw,std::regex("\x1b\\[[0-?]*[ -/]*[@-~]"),"");}if(condition(result))return result;Sleep(20);}while(GetTickCount64()-began<15000);std::cerr<<"Runtime timed out: "<<result.dump()<<std::endl;assert(false);return result;
}
static void RunRuntimeTests(){
    auto root=fs::path(g_dataDir)/L"runtime-fixture";fs::create_directories(root/L"sub");
    auto exe=GetModuleDir()+L"\\native-tests.exe";g_claudeExeTestOverride=exe;g_codexExeTestOverride=exe;
    auto vault=SubReadVault();vault["openai"]={{"access","RUNTIME_ACCESS_FIXTURE"},{"refresh","RUNTIME_REFRESH_FIXTURE"},{"accountId","runtime-account"},{"expires",SubNow()+3600000}};vault["anthropic"]={{"access","RUNTIME_CLAUDE_FIXTURE"},{"refresh","RUNTIME_CLAUDE_REFRESH"},{"expires",SubNow()+3600000}};SubWriteVault(vault);
    const auto quota=RuntimeEndpoint("quota","{}","");
    assert(quota["rateLimits"]["rateLimits"]["primary"]["usedPercent"]==27);
    assert(quota["rateLimits"]["rateLimits"]["primary"]["resetsAt"]==1797076800);
    std::cout << "PASS Codex subscription quota reads the account windows without starting a turn\n";
    for(auto kind:{"codex","claude"})for(bool allow:{false,true}){
        auto path=root/(std::string(kind)=="codex"?L"runtime-codex.txt":L"runtime-claude.txt");if(FileExistsW(path.wstring()))DeleteFileW(path.c_str());
        auto started=RuntimeEndpoint("start",SubJson({{"kind",kind},{"root",WideToUtf8(root.wstring())},{"model","runtime-fixture"},{"system","RUNTIME_SYSTEM_FIXTURE"},{"messages",SubJson::array({{{"role","user"},{"content","RUNTIME_USER_FIXTURE"}}})}}).dump(),"");assert(started["ok"]==true);auto id=started["id"].get<std::string>();
        auto pending=RuntimeAwait(id,[](const auto& result){return result.value("status","")=="approval"||result.value("status","")=="error";});assert(pending["status"]=="approval");assert(!FileExistsW(path.wstring()));assert(pending.dump().find("RUNTIME_ACCESS_FIXTURE")==std::string::npos);
        assert(RuntimeEndpoint("answer",SubJson({{"id",id},{"requestId","wrong-id"},{"allow",true}}).dump(),"")["ok"]==false);
        auto approved=RuntimeEndpoint("answer",SubJson({{"id",id},{"requestId",pending["approval"]["id"]},{"allow",allow}}).dump(),"");assert(approved["ok"]==true);
        auto finished=RuntimeAwait(id,[](const auto& result){return result.value("status","")=="completed"||result.value("status","")=="error";});assert(finished["status"]=="completed");assert(FileExistsW(path.wstring())==allow);
    }
    auto catalog=SubClaudeCatalog(vault["anthropic"]);assert(catalog["models"][0]=="claude-sonnet-5-5"&&catalog["names"]["claude-opus-5-5"]=="Opus 5.5");assert(catalog["aliases"]["sonnet"]=="claude-sonnet-5-5");
    assert(RuntimeCodexPolicy({{"access","ask"}})["approvalPolicy"]=="untrusted");assert(RuntimeCodexPolicy({{"access","auto"}})["approvalPolicy"]=="on-request");assert(RuntimeCodexPolicy({{"access","full"}})["sandbox"]=="danger-full-access");assert(RuntimeCodexPolicy({{"access","full"},{"mode","Plan"}})["sandbox"]=="read-only");
    std::cout<<"PASS versioned Claude catalog from CLI initialize and access policies including read-only Plan\n";
    auto outside=root.parent_path()/L"full-access29.txt";auto fullArgs=SubJson({{"tool","write_file"},{"root",WideToUtf8(root.wstring())},{"path",WideToUtf8(outside.wstring())},{"content","FULL_ACCESS_FIXTURE"}});assert(WorkspaceTool(fullArgs.dump())["ok"]==false);fullArgs["access"]="full";assert(WorkspaceTool(fullArgs.dump())["ok"]==true);assert(ReadTextFileUtf8(outside.wstring())=="FULL_ACCESS_FIXTURE");DeleteFileW(outside.c_str());std::cout<<"PASS Full access permits an explicit outside-workspace file while scoped access rejects it\n";
    auto terminal=RuntimeEndpoint("start",SubJson({{"kind","terminal"},{"noProfile",true},{"root",WideToUtf8(root.wstring())}}).dump(),"");assert(terminal["ok"]==true);auto id=terminal["id"].get<std::string>();RuntimeAwait(id,[](const auto& result){return result.value("status","")=="running";});
    assert(RuntimeEndpoint("write",SubJson({{"id",id},{"text","Write-Output TERMINAL_FIXTURE"}}).dump(),"")["ok"]==true);
    RuntimeAwait(id,[](const auto& result){return result.value("text","").find("TERMINAL_FIXTURE")!=std::string::npos;});
    RuntimeEndpoint("write",SubJson({{"id",id},{"text","cd sub"}}).dump(),"");RuntimeEndpoint("write",SubJson({{"id",id},{"text","Get-Location"}}).dump(),"");RuntimeAwait(id,[](const auto& result){return result.value("text","").find("\\sub")!=std::string::npos;});
    RuntimeEndpoint("write",SubJson({{"id",id},{"text","[Console]::WriteLine(\"IS_REDIRECTED=\"+[Console]::IsInputRedirected)"}}).dump(),"");RuntimeAwait(id,[](const auto& result){return result.value("text","").find("IS_REDIRECTED=False")!=std::string::npos;});
    RuntimeEndpoint("write",SubJson({{"id",id},{"text","$dictatorFixtureNumber=40"}}).dump(),"");RuntimeEndpoint("write",SubJson({{"id",id},{"text","[Console]::WriteLine(\"RESULT=\"+($dictatorFixtureNumber+2))"}}).dump(),"");RuntimeAwait(id,[](const auto& result){return result.value("text","").find("RESULT=42")!=std::string::npos;});
    RuntimeEndpoint("write",SubJson({{"id",id},{"text","[IO.File]::WriteAllText((Join-Path (Get-Location) 'unicode.txt'),'Привет мир',(New-Object Text.UTF8Encoding($false))); Get-Content -Encoding UTF8 unicode.txt"}}).dump(),"");RuntimeAwait(id,[](const auto& result){return result.value("text","").find("Привет мир")!=std::string::npos;});for(int retry=0;retry<100&&!FileExistsW((root/L"sub/unicode.txt").wstring());++retry)Sleep(20);assert(ReadTextFileUtf8((root/L"sub/unicode.txt").wstring())=="Привет мир");
    RuntimeEndpoint("write",SubJson({{"id",id},{"text","DictatorCommandThatDoesNotExist"}}).dump(),"");RuntimeEndpoint("write",SubJson({{"id",id},{"text","[Console]::WriteLine(\"RECOVERED=\"+(20+2))"}}).dump(),"");RuntimeAwait(id,[](const auto& result){return result.value("text","").find("RECOVERED=22")!=std::string::npos;});
    RuntimeEndpoint("write",SubJson({{"id",id},{"text","$answer210=Read-Host 'INTERACTIVE_INPUT_210'"}}).dump(),"");Sleep(250);RuntimeEndpoint("write",SubJson({{"id",id},{"raw",true},{"text","привет210\r"}}).dump(),"");RuntimeEndpoint("write",SubJson({{"id",id},{"text","[Console]::WriteLine(\"READ_VALUE=\"+$answer210)"}}).dump(),"");RuntimeAwait(id,[](const auto& result){return result.value("text","").find("READ_VALUE=привет210")!=std::string::npos;});
    assert(RuntimeEndpoint("resize",SubJson({{"id",id},{"cols",85},{"rows",24}}).dump(),"")["ok"]==true);
    RuntimeEndpoint("write",SubJson({{"id",id},{"text","Start-Sleep -Seconds 30"}}).dump(),"");Sleep(400);RuntimeEndpoint("write",SubJson({{"id",id},{"raw",true},{"text","\x03"}}).dump(),"");Sleep(250);RuntimeEndpoint("write",SubJson({{"id",id},{"text","[Console]::WriteLine(\"AFTER_INTERRUPT=\"+(21*2))"}}).dump(),"");RuntimeAwait(id,[](const auto& result){return result.value("text","").find("AFTER_INTERRUPT=42")!=std::string::npos;});
    {
        auto fixtureProfile=CurrentDesktopProfile();
        fixtureProfile.name=L"workspace-test-"+Utf8ToWide(RandomHex(8));
        DesktopProfileBinding fixtureBinding(fixtureProfile);
        assert(WorkspaceInfo("")["exists"]==false);
        fs::create_directories(DesktopProfileDirectory());
        assert(WriteTextFileUtf8Atomic(DesktopProfileDirectory()+L"\\workspace.txt",WideToUtf8(root.wstring())));
        assert(WorkspaceInfo("")["exists"]==true);
    }
    std::cout<<"PASS ConPTY console handles, Read-Host Unicode input, resize, Ctrl+C recovery and optional profile workspace\n";
    RuntimeEndpoint("stop",SubJson({{"id",id}}).dump(),"");RuntimeAwait(id,[](const auto& result){return result.value("status","")=="stopped";});
    assert(RuntimeEndpoint("start",R"({"kind":"terminal","root":"Z:\\dictator-not-a-directory"})","")["ok"]==false);
    std::string full;for(int line=0;line<650;line++)full+="LINE_"+std::to_string(line)+"\n";full+="LAST_LINE_650";WriteTextFileUtf8Atomic((root/L"full.txt").wstring(),full);
    auto read=WorkspaceTool(SubJson({{"tool","read_file"},{"root",WideToUtf8(root.wstring())},{"path","full.txt"},{"raw",true}}).dump());assert(read["content"]==full);
    WriteTextFileUtf8Atomic((root/L"binary.bin").wstring(),std::string("a\0b",3));assert(WorkspaceTool(SubJson({{"tool","read_file"},{"root",WideToUtf8(root.wstring())},{"path","binary.bin"},{"raw",true}}).dump())["ok"]==false);
    RuntimeStopAll();std::cout<<"PASS lossless long text read, binary edit rejection and runtime shutdown\n";
    g_claudeExeTestOverride.clear();g_codexExeTestOverride.clear();
    std::cout<<"PASS official CLI protocol handshakes, private auth, command/write approval and denial, no token exposure\n";
    std::cout<<"PASS persistent PowerShell execution, variables, Unicode files, error recovery, cwd and process-tree stop; invalid runtime roots rejected\n";
}
