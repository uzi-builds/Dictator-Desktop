static void RunSubscriptionTests() {
    // These are synthetic claims only. Firebase, not this parser, validates attestation.
    const std::string proof="e30."+Base64UrlEncode(R"({"exp":1800})")+".fixture";
    assert(SiteAppCheckUsable(proof,1700));
    assert(!SiteAppCheckUsable(proof,1770) && !SiteAppCheckUsable(proof,1801));
    assert(!SiteAppCheckUsable("",1700) && !SiteAppCheckUsable(proof+"\r\nFake: Header",1700));
    bool blockedMissingAttestation=false;
    try{(void)SiteVerify("synthetic-refresh","google","");}
    catch(const std::runtime_error& error){blockedMissingAttestation=std::string(error.what())=="appcheck_expired";}
    assert(blockedMissingAttestation);
    std::cout << "PASS website attestation is required, bounded and header-safe\n";

    auto privateRoot=fs::path(g_dataDir)/L"subscription-fixture";fs::create_directories(privateRoot);g_dataDir=privateRoot.wstring();
    std::string lastForm;int exchanges=0,refreshes=0,synchronized=0,deleted=0;
    g_subscriptionTransport=[&](const std::string& url,const std::string& method,const std::string& headers,const std::string& body,std::string& output){
        if(url.find("/oauth/token")!=std::string::npos) {
            lastForm=body;
            if(body.find("authorization_code")!=std::string::npos)++exchanges;else ++refreshes;
            auto claims=Base64UrlEncode(R"({"email":"fixture@example.test","https://api.openai.com/auth":{"chatgpt_account_id":"fixture-account"}})");
            output=SubJson({{"access_token","FIXTURE_ACCESS_SECRET"},{"refresh_token","FIXTURE_REFRESH_SECRET"},{"expires_in",3600},{"id_token","e30."+claims+".test"}}).dump();return 200;
        }
        if(url.find("/models?")!=std::string::npos){assert(headers.find("FIXTURE_ACCESS_SECRET")!=std::string::npos);output=R"({"models":[{"slug":"gpt-fixture-subscription"}]})";return 200;}
        if(url.find("/responses")!=std::string::npos){auto request=SubJson::parse(body);assert(request["store"]==false&&request["stream"]==true);assert(request["instructions"]=="SYSTEM_TEST");output="data: {\"type\":\"response.output_text.delta\",\"delta\":\"DIRECT_REPLY\"}\n\ndata: {\"type\":\"response.completed\",\"response\":{\"usage\":{\"input_tokens\":4,\"output_tokens\":3,\"total_tokens\":7}}}\n\n";return 200;}
        if(url.find("/auth/")!=std::string::npos){if(method=="DELETE")++deleted;else{auto credential=SubJson::parse(body);assert(method=="PUT"&&credential["type"]=="oauth"&&!credential.value("access","").empty());++synchronized;}output="true";return 200;}
        output="{}";return 200;
    };
    assert(SubParseModels(SubJson::parse(R"({"models":[{"slug":"openai/gpt-fixture"},{"id":"chatgpt/o-fixture"},{"slug":"codex-auto-review"},{"slug":"hidden-fixture","visibility":"hide"},"codex-fixture"]})"))==SubJson({"gpt-fixture","o-fixture","codex-fixture"}));
    assert(SubParseModels(SubJson::parse(R"({"data":{"models":{"openai/gpt-dict":{},"chatgpt/gpt-dict":{},"o-fixture":{"id":"o-fixture"}}}})"))==SubJson({"gpt-dict","o-fixture"}));
    std::cout << "PASS catalog envelopes, prefixes, deduplication and service model filtering\n";
    {
        SubJson levels=SubJson::object();
        SubParseModels(SubJson::parse(R"({"models":[{"slug":"openai/gpt-fixture","supported_reasoning_levels":[{"effort":"low"},{"effort":"max"}]},{"slug":"gpt-off","supportedReasoningEfforts":[]}]})"),&levels);
        assert(levels["gpt-fixture"]==SubJson({"low","max"})&&levels["gpt-off"].empty());
        assert(SubReasoningEffort(SubJson({{"reasoning","max"}}))=="max");
        assert(SubReasoningEffort(SubJson({{"reasoning","extra"}}))=="xhigh");
        assert(SubReasoningEffort(SubJson({{"reasoning","--invalid"}})).empty());
        std::vector<std::wstring> cli;SubClaudeEffort(cli,SubJson({{"reasoning","xhigh"}}));
        assert(cli.size()==2&&cli[0]==L"--effort"&&cli[1]==L"xhigh");
    }
    g_claudeForceMissingTest=true;int installs=0;g_claudeInstallerTest=[&](){++installs;assert(g_claudeLoginState["status"]=="installing");g_claudeForceMissingTest=false;};SubEnsureClaude();assert(installs==1);
    g_claudeForceMissingTest=true;g_claudeInstallerTest=[](){throw std::runtime_error("FIXTURE_INSTALL_FAILURE");};bool failed=false;try{SubEnsureClaude();}catch(...){failed=true;}assert(failed);g_claudeForceMissingTest=false;g_claudeInstallerTest=nullptr;
    std::cout << "PASS missing Claude installation progress and installer failure seam\n";
    assert(g_subscriptionCallbackPort==1455);
    // Choose a free test port, leaving any interactive login on 1455 untouched.
    SOCKET reserve=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);sockaddr_in address{};address.sin_family=AF_INET;address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);bind(reserve,reinterpret_cast<sockaddr*>(&address),sizeof(address));int size=sizeof(address);getsockname(reserve,reinterpret_cast<sockaddr*>(&address),&size);g_subscriptionCallbackPort=ntohs(address.sin_port);closesocket(reserve);
    auto started=SubStartOpenAI();auto url=started["url"].get<std::string>();auto query=url.substr(url.find('?')+1);auto state=QueryParam(query,"state");
    assert(QueryParam(query,"code_challenge_method")=="S256");assert(QueryParam(query,"originator")=="dictator");assert(url.find("opencode")==std::string::npos);
    std::string response;auto callback="http://127.0.0.1:"+std::to_string(g_subscriptionCallbackPort)+"/auth/callback?";
    assert(HttpText(callback+"state=invalid&code=fake","GET","","",response)==400);assert(exchanges==0);
    assert(HttpText(callback+"state="+UrlEncode(state)+"&code=AUTH_CODE_FIXTURE","GET","","",response)==200);assert(response.find("Вход выполнен")!=std::string::npos);assert(exchanges==1);assert(lastForm.find("code_verifier=")!=std::string::npos);
    auto vault=SubReadVault();assert(vault["openai"]["access"]=="FIXTURE_ACCESS_SECRET");assert(vault["openai"]["accountId"]=="fixture-account");
    auto encrypted=ReadTextFileUtf8(SubVaultPath());assert(encrypted.find("FIXTURE_ACCESS_SECRET")==std::string::npos);auto status=SubStatus().dump();assert(status.find("FIXTURE_ACCESS_SECRET")==std::string::npos&&status.find("FIXTURE_REFRESH_SECRET")==std::string::npos);
    std::cout << "PASS Dictator callback, PKCE, state rejection, code exchange and DPAPI vault\n";
    assert(SubEndpoint("models","","provider=openai")["models"][0]=="gpt-fixture-subscription");
    auto reply=SubEndpoint("request",R"({"provider":"openai","model":"gpt-fixture-subscription","system":"SYSTEM_TEST","messages":[{"role":"user","content":"hello"}]})","");assert(reply["ok"]==true&&reply["text"]=="DIRECT_REPLY");assert(reply["usage"]["totalTokens"]==7);
    vault["openai"]["expires"]=0;SubWriteVault(vault);assert(SubStatus()["providers"]["openai"]["connected"]==true);assert(refreshes>=1);
    std::cout << "PASS direct ChatGPT models, Responses stream decoding and refresh-token rotation\n";
    g_claudeCredentialsTestOverride=(privateRoot/L"claude-credentials.json").wstring();WriteTextFileUtf8Atomic(g_claudeCredentialsTestOverride,SubJson({{"claudeAiOauth",{{"accessToken","CLAUDE_FIXTURE_SECRET"},{"refreshToken","CLAUDE_FIXTURE_REFRESH"},{"expiresAt",SubNow()+3600000},{"subscriptionType","max"}}}}).dump());
    assert(SubImportClaude()["connected"]==true);assert(SubReadVault()["anthropic"]["access"]=="CLAUDE_FIXTURE_SECRET");
    g_claudeExeTestOverride=GetModuleDir()+L"\\native-tests.exe";
    auto claude=SubEndpoint("request",R"({"provider":"anthropic","model":"sonnet","system":"SYSTEM_EXACT\n  indentation","messages":[{"role":"user","content":"OLD_RULE"},{"role":"assistant","content":"OLD_ANSWER"},{"role":"user","content":"LATEST_EXACT\n  user text"}]})","");assert(claude["ok"]==true&&claude["text"]=="CLAUDE_FIXTURE_REPLY");
    vault=SubReadVault();vault["anthropic"]["expires"]=0;SubWriteVault(vault);assert(SubStatus()["providers"]["anthropic"]["connected"]==true);
    assert(SubEndpoint("disconnect",R"({"provider":"openai"})","")["ok"]==true);assert(!SubReadVault().contains("openai"));assert(SubReadVault().contains("anthropic"));
    assert(synchronized>=2&&deleted==1);
    auto corrupted=ReadTextFileUtf8(SubVaultPath());WriteTextFileUtf8Atomic(SubVaultPath(),"corrupted");assert(SubEndpoint("status","","")["ok"]==false);WriteTextFileUtf8Atomic(SubVaultPath(),corrupted);
    g_claudeExeTestOverride.clear();g_claudeCredentialsTestOverride.clear();g_subscriptionTransport=nullptr;
    std::cout << "PASS Claude import, isolated CLI invocation, refresh, disconnect and corrupt-vault handling\n";
}
