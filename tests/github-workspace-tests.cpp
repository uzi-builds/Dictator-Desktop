// Standalone Windows fixture. It never uses an actual checkout, browser or Git process.
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#include <cassert>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <regex>
#include <sstream>
#include <string>
#include "../deps/json/json.hpp"
namespace fs=std::filesystem;
static std::string TrimAscii(std::string v) {
    while(!v.empty()&&std::isspace(static_cast<unsigned char>(v.front())))v.erase(v.begin());
    while(!v.empty()&&std::isspace(static_cast<unsigned char>(v.back())))v.pop_back();
    return v;
}
static std::string WideToUtf8(const std::wstring& value) {
    if(value.empty())return {};
    const int size=WideCharToMultiByte(CP_UTF8,0,value.data(),static_cast<int>(value.size()),nullptr,0,nullptr,nullptr);
    std::string out(size,0);
    WideCharToMultiByte(CP_UTF8,0,value.data(),static_cast<int>(value.size()),out.data(),size,nullptr,nullptr);
    return out;
}
static std::wstring Utf8ToWide(const std::string& value) {
    if(value.empty())return {};
    const int size=MultiByteToWideChar(CP_UTF8,0,value.data(),static_cast<int>(value.size()),nullptr,0);
    std::wstring out(size,0);
    MultiByteToWideChar(CP_UTF8,0,value.data(),static_cast<int>(value.size()),out.data(),size);
    return out;
}
static fs::path selected;
static std::wstring opened;
static unsigned picks=0;
static bool profileValid=true,profileChangesAtPicker=false;
static int RequestDesktopProfile(){return 1;}
static bool ProfileSessionValid(int){return profileValid;}
static nlohmann::json PickWorkspace(bool remember){
    assert(!remember);
    ++picks;
    if(profileChangesAtPicker)profileValid=false;
    if(selected.empty())return {{"ok",false},{"cancelled",true}};
    return {{"ok",true},{"root",WideToUtf8(selected.wstring())}};
}
static HINSTANCE TestOpen(HWND,const wchar_t* verb,const wchar_t* url,const wchar_t*,const wchar_t*,int) {
    assert(std::wstring(verb)==L"open");
    opened=url;
    return reinterpret_cast<HINSTANCE>(42);
}
#define ShellExecuteW TestOpen
#include "../github_workspace.h"
#undef ShellExecuteW
int wmain(int argc,wchar_t** argv){
    assert(argc==2);
    const fs::path work=argv[1];
    selected=work/L"fixture checkout";
    fs::create_directories(selected/L".git");
    const auto write=[](const fs::path& file,const std::string& text){
        std::ofstream out(file,std::ios::binary|std::ios::trunc);
        out << text;
        assert(out.good());
    };
    write(selected/L".git"/L"HEAD","ref: refs/heads/main\n");
    const auto cfg=selected/L".git"/L"config";
    const std::string wanted="https://github.com/example-owner/demo.repo";
    const std::string body=R"({"url":"https://github.com/Example-Owner/Demo.Repo.git"})";
    write(cfg,"[core]\n\trepositoryformatversion = 0\n[remote \"origin\"]\n\turl = https://github.com/Example-Owner/Demo.Repo.git\n");
    auto result=GitHubProjectEndpoint("pick",body);
    assert(result.at("url")==wanted);
    assert(result.at("root")==WideToUtf8(selected.wstring()));
    assert(picks==1&&opened.empty());
    write(cfg,"[remote \"origin\"]\nurl = git@github.com:Example-Owner/demo.repo.git\n");
    assert(GitHubProjectEndpoint("pick",body).at("ok")==true);
    write(cfg,"[remote \"origin\"]\nurl = \"ssh://git@github.com/Example-Owner/demo.repo.git\"\n");
    assert(GitHubProjectEndpoint("pick",body).at("ok")==true);
    write(cfg,"[remote \"origin\"]\nurl = https://github.com/example-owner/other.git\n");
    assert(GitHubProjectEndpoint("pick",body).at("error")=="github_origin_mismatch");
    write(cfg,"[remote \"origin\"]\nurl = https://synthetic-user:synthetic-secret@github.com/example-owner/demo.repo.git\n");
    result=GitHubProjectEndpoint("pick",body);
    assert(result.at("error")=="github_origin_unverified");
    assert(result.dump().find("synthetic-secret")==std::string::npos);
    write(cfg,"[include]\npath=../ignore-fixture\n");
    assert(GitHubProjectEndpoint("pick",body).at("error")=="github_origin_unverified");
    write(cfg,std::string(65537,'x'));
    assert(GitHubProjectEndpoint("pick",body).at("error")=="github_origin_unverified");
    fs::create_directory(work/L"linked");
    write(work/L"linked"/L".git","gitdir: ../fixture checkout/.git\n");
    selected=work/L"linked";
    assert(GitHubProjectEndpoint("pick",body).at("error")=="github_checkout_required");
    selected.clear();
    assert(GitHubProjectEndpoint("pick",body).at("cancelled")==true);
    const auto pickCount=picks;
    assert(GitHubProjectEndpoint("pick",R"({"url":"https://github.example/example-owner/demo.repo"})").at("error")=="github_invalid_url");
    assert(GitHubProjectEndpoint("open",R"({"url":"https://github.com/example-owner/demo.repo/issues"})").at("error")=="github_invalid_url");
    assert(GitHubProjectEndpoint("open",R"({"url":"https://github.com/example-owner/%2e%2e"})").at("error")=="github_invalid_url");
    assert(picks==pickCount&&opened.empty());
    assert(GitHubProjectEndpoint("open",body).at("ok")==true&&opened==Utf8ToWide(wanted));
    profileChangesAtPicker=true;
    selected=work/L"fixture checkout";
    assert(GitHubProjectEndpoint("pick",body).at("error")=="profile_changed");
    assert(GitHubProjectEndpoint("open",body).at("error")=="profile_changed");
    assert(opened==Utf8ToWide(wanted));
    std::cout<<"PASS native GitHub checkout: canonical HTTPS and SSH origins, local-only picker, changed profile, no default-folder write, and exact browser URL.\n";
}
