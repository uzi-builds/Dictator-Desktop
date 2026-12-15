#define WIN32_LEAN_AND_MEAN
#define NOMINMAX

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <wrl.h>
#include <appmodel.h>
#include <winhttp.h>
#include <winreg.h>
#include <wincrypt.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <objbase.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
namespace fs = std::filesystem;
#include <mutex>
#include <random>
#include <regex>
#include "deps/json/json.hpp"
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "resource.h"
#include "WebView2.h"

#ifdef _MSC_VER
#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "advapi32.lib")
#endif

static const wchar_t* APP_TITLE = L"Dictator";
// Startup and recovery can run before a profile or the web UI is available.
static const wchar_t* ShellMessage(const wchar_t* ru,const wchar_t* en) {
    return PRIMARYLANGID(GetUserDefaultUILanguage())==LANG_RUSSIAN?ru:en;
}
static const wchar_t* WND_CLASS = L"DictatorNativeWindowClass";

static std::string g_embeddedHtml;
static std::wstring g_dataDir;
static std::wstring g_statePath;
static std::string g_statePathUtf8;
static std::mutex g_stateMutex;
static std::atomic<bool> g_running{ true };
static std::atomic<bool> g_openCodeStarting{ false };
static std::atomic<bool> g_openCodeWeStarted{ false };
static std::atomic<bool> g_antigravityStarting{ false };
static std::atomic<bool> g_antigravityWeStarted{ false };
static int g_serverPort = 0;
static HWND g_mainHwnd = nullptr;
static const UINT WM_APP_DRAG_WINDOW = WM_APP + 11;
static const UINT WM_APP_RECOVER_VIEW = WM_APP + 12;
static const UINT WM_APP_PROFILE_CHANGED = WM_APP + 13;
static const UINT WM_APP_UPDATE_PROGRESS = WM_APP + 14;
static const UINT WM_APP_UPDATE_HANDOFF = WM_APP + 15;
static const UINT WM_APP_SITE_ATTEST = WM_APP + 16;
static const UINT_PTR SITE_ATTEST_TIMER = 76;
static const UINT_PTR UPDATE_HANDOFF_TIMER = 75;
static const UINT_PTR VIEW_PROBE_TIMER = 42;
static unsigned g_viewGeneration = 0;
static unsigned g_viewProbe = 0;
static bool g_probePending = false;
static ULONGLONG g_probeDeadline = 0;
static const UINT_PTR VIEW_WAKE_TIMER = 43;
static bool g_repaintAfterWake = false;

static ULONGLONG g_lastInactive = 0;
static bool g_windowDragging = false;
static POINT g_windowDragStartPoint = { 0, 0 };
static RECT g_windowDragStartRect = { 0, 0, 0, 0 };

static std::wstring g_openCodeDir;
static std::wstring g_openCodeProjectDir;
static std::wstring g_antigravityDir;
static std::wstring g_antigravityProjectDir;

static ICoreWebView2Controller* g_webviewController = nullptr;
static ICoreWebView2* g_webview = nullptr;
static ICoreWebView2Environment* g_webviewEnvironment = nullptr;

static void EnableDarkTitleBar(HWND hwnd);

static std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return "";
    int len = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string out(len, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &out[0], len, nullptr, nullptr);
    return out;
}

static std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return L"";
    int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring out(len, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &out[0], len);
    return out;
}

static std::string JsonEscape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 16);
    for (unsigned char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out += (char)c;
                }
        }
    }
    return out;
}

static std::string ExtractJsonString(const std::string& json, const std::string& key) {
    std::string needle = "\"" + key + "\"";
    size_t pos = json.find(needle);
    if (pos == std::string::npos) return "";
    pos = json.find(':', pos + needle.size());
    if (pos == std::string::npos) return "";
    pos++;
    while (pos < json.size() && std::isspace((unsigned char)json[pos])) pos++;
    if (pos >= json.size() || json[pos] != '"') return "";
    pos++;
    std::string out;
    while (pos < json.size()) {
        char c = json[pos++];
        if (c == '"') break;
        if (c == '\\' && pos < json.size()) {
            char esc = json[pos++];
            switch (esc) {
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'u': {
                    if (pos + 4 <= json.size()) {
                        unsigned code = 0;
                        bool valid = true;
                        for (int k = 0; k < 4; k++) {
                            char h = json[pos + k];
                            code <<= 4;
                            if (h >= '0' && h <= '9') code |= (unsigned)(h - '0');
                            else if (h >= 'a' && h <= 'f') code |= (unsigned)(h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') code |= (unsigned)(h - 'A' + 10);
                            else { valid = false; break; }
                        }
                        if (valid) {
                            pos += 4;
                            if (code < 0x80) out += (char)code;
                            else if (code < 0x800) {
                                out += (char)(0xC0 | (code >> 6));
                                out += (char)(0x80 | (code & 0x3F));
                            } else {
                                out += (char)(0xE0 | (code >> 12));
                                out += (char)(0x80 | ((code >> 6) & 0x3F));
                                out += (char)(0x80 | (code & 0x3F));
                            }
                        }
                    }
                    break;
                }
                default: out += esc; break;
            }
        } else {
            out += c;
        }
    }
    return out;
}

static int ExtractJsonInt(const std::string& json, const std::string& key) {
    std::string needle = "\"" + key + "\"";
    size_t pos = json.find(needle);
    if (pos == std::string::npos) return -1;
    pos = json.find(':', pos + needle.size());
    if (pos == std::string::npos) return -1;
    pos++;
    while (pos < json.size() && std::isspace((unsigned char)json[pos])) pos++;
    bool negative = false;
    if (pos < json.size() && json[pos] == '-') { negative = true; pos++; }
    int value = 0;
    bool any = false;
    while (pos < json.size() && std::isdigit((unsigned char)json[pos])) {
        value = value * 10 + (json[pos] - '0');
        pos++;
        any = true;
    }
    if (!any) return -1;
    return negative ? -value : value;
}

static std::wstring GetModuleDir() {
    wchar_t path[MAX_PATH] = { 0 };
    DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (n == 0) return L".";
    std::wstring p(path, n);
    size_t slash = p.find_last_of(L"\\/");
    return slash == std::wstring::npos ? L"." : p.substr(0, slash);
}

static bool FileExistsW(const std::wstring& path) {
    DWORD attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

static std::string ReadTextFileUtf8(const std::wstring& path) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) return "";
    std::ostringstream ss;
    ss << ifs.rdbuf();
    return ss.str();
}

static std::string TrimAscii(std::string s) {
    while (!s.empty() && std::isspace((unsigned char)s.front())) s.erase(s.begin());
    while (!s.empty() && std::isspace((unsigned char)s.back())) s.pop_back();
    return s;
}

static void InitBridgePaths(const wchar_t* subDir, const wchar_t* markerScript, std::wstring& outDir, std::wstring& outProjectDir) {
    std::wstring base = GetModuleDir();
    for (int depth = 0; depth < 4; depth++) {
        std::wstring candidate = base + L"\\" + subDir;
        if (FileExistsW(candidate + L"\\" + markerScript)) {
            outDir = candidate;
            outProjectDir = base;
            return;
        }
        size_t pos = base.find_last_of(L"\\/");
        if (pos == std::wstring::npos) break;
        base = base.substr(0, pos);
    }
}

static void InitOpenCodePaths() {
    InitBridgePaths(L"opencode", L"start-opencode.ps1", g_openCodeDir, g_openCodeProjectDir);
}

static void InitAntigravityPaths() {
    InitBridgePaths(L"antigravity", L"start-antigravity.ps1", g_antigravityDir, g_antigravityProjectDir);
}

static void InitStoragePaths() {
    wchar_t appData[MAX_PATH] = { 0 };
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, appData))) {
        g_dataDir = std::wstring(appData) + L"\\Dictator";
    } else {
        g_dataDir = L".\\DictatorData";
    }
    CreateDirectoryW(g_dataDir.c_str(), nullptr);
    g_statePath = g_dataDir + L"\\state.json";
    g_statePathUtf8 = WideToUtf8(g_statePath);
}

static bool LoadEmbeddedHtml() {
    HRSRC hRes = FindResourceW(nullptr, MAKEINTRESOURCEW(IDR_HTML_INDEX), RT_RCDATA);
    if (!hRes) return false;
    HGLOBAL hData = LoadResource(nullptr, hRes);
    if (!hData) return false;
    DWORD sz = SizeofResource(nullptr, hRes);
    const char* ptr = (const char*)LockResource(hData);
    if (!ptr || sz == 0) return false;
    g_embeddedHtml.assign(ptr, sz);
    return true;
}

// ---------------------------------------------------------------------------
// OpenCode plugin registry / installation
// ---------------------------------------------------------------------------
static int ReadBridgePort(const std::wstring& dir, int defaultPort);
static bool CheckBridgeHealth(int port, std::string& version);
static bool RunPowerShellScript(const std::wstring& scriptPath, bool waitForExit, DWORD waitMs);
static void StartOpenCodeAsync();

static bool WriteTextFileUtf8Atomic(const std::wstring& path, const std::string& content) {
    std::wstring tmpPath = path + L".tmp";
    {
        std::ofstream ofs(tmpPath, std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) return false;
        if (!content.empty()) ofs.write(content.data(), (std::streamsize)content.size());
        if (!ofs.good()) return false;
    }
    return MoveFileExW(tmpPath.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
}

static std::wstring PluginConfigPath() {
    std::wstring root = !g_openCodeProjectDir.empty() ? g_openCodeProjectDir : GetModuleDir();
    std::wstring json = root + L"\\opencode.json";
    if (FileExistsW(json)) return json;
    std::wstring jsonc = root + L"\\opencode.jsonc";
    if (FileExistsW(jsonc)) return jsonc;
    return json;
}

static size_t JsonSkipWs(const std::string& s, size_t i) {
    while (i < s.size() && std::isspace((unsigned char)s[i])) i++;
    return i;
}

static size_t JsonStringEnd(const std::string& s, size_t quote) {
    if (quote >= s.size() || s[quote] != '"') return std::string::npos;
    for (size_t i = quote + 1; i < s.size(); i++) {
        if (s[i] == '\\') { i++; continue; }
        if (s[i] == '"') return i;
    }
    return std::string::npos;
}

static size_t JsonKeyArrayPos(const std::string& json, const std::string& key) {
    std::string needle = "\"" + key + "\"";
    size_t pos = 0;
    while ((pos = json.find(needle, pos)) != std::string::npos) {
        size_t after = pos + needle.size();
        size_t i = JsonSkipWs(json, after);
        if (i >= json.size() || json[i] != ':') { pos = after; continue; }
        i = JsonSkipWs(json, i + 1);
        if (i >= json.size() || json[i] != '[') { pos = after; continue; }
        return i;
    }
    return std::string::npos;
}

static size_t JsonArrayEnd(const std::string& json, size_t open) {
    if (open >= json.size() || json[open] != '[') return std::string::npos;
    int depth = 0;
    bool inStr = false;
    for (size_t i = open; i < json.size(); i++) {
        char c = json[i];
        if (inStr) {
            if (c == '\\') { i++; continue; }
            if (c == '"') inStr = false;
            continue;
        }
        if (c == '"') { inStr = true; continue; }
        if (c == '[') depth++;
        else if (c == ']') {
            depth--;
            if (depth == 0) return i;
        }
    }
    return std::string::npos;
}

static std::vector<std::string> JsonArrayStrings(const std::string& json, size_t open, size_t end) {
    std::vector<std::string> out;
    size_t i = open + 1;
    while (i < end) {
        i = JsonSkipWs(json, i);
        if (i >= end) break;
        if (json[i] == '"') {
            size_t close = JsonStringEnd(json, i);
            if (close == std::string::npos || close > end) break;
            out.push_back(json.substr(i, close - i + 1));
            i = close + 1;
        } else {
            i++;
        }
    }
    return out;
}

static bool JsonArrayContains(const std::vector<std::string>& rawStrings, const std::string& value) {
    std::string quoted = "\"" + JsonEscape(value) + "\"";
    for (const auto& entry : rawStrings) {
        if (entry == quoted) return true;
    }
    return false;
}

static bool SetConfigPluginArray(std::string& json, const std::string& key, const std::string& spec, bool add) {
    size_t open = JsonKeyArrayPos(json, key);
    if (open == std::string::npos) {
        if (!add) return false;
        size_t brace = json.find('{');
        if (brace == std::string::npos) {
            json = "{\n}\n";
            brace = 1;
        }
        std::string insert = "\n  \"" + key + "\": [\"" + JsonEscape(spec) + "\"],";
        json.insert(brace + 1, insert);
        return true;
    }
    size_t end = JsonArrayEnd(json, open);
    if (end == std::string::npos) return false;
    std::vector<std::string> entries = JsonArrayStrings(json, open, end);
    std::string quoted = "\"" + JsonEscape(spec) + "\"";
    bool has = false;
    std::vector<std::string> next;
    for (const auto& entry : entries) {
        if (entry == quoted) { has = true; if (!add) continue; }
        next.push_back(entry);
    }
    if (add && !has) next.push_back(quoted);
    if (add && has) return false;
    if (!add && has == false) return false;
    std::string rebuilt = "[";
    for (size_t i = 0; i < next.size(); i++) {
        if (i) rebuilt += ", ";
        rebuilt += next[i];
    }
    rebuilt += "]";
    json.replace(open, end - open + 1, rebuilt);
    return true;
}

static std::mutex g_pluginMutex;
// Parse JSONC while retaining structured plugin options and unrelated settings.
static nlohmann::json ParseOpenCodeConfig(std::string text) {
    bool quoted=false, escaped=false, line=false, block=false;
    for(size_t i=0;i<text.size();++i) {
        char c=text[i], next=i+1<text.size()?text[i+1]:0;
        if(line) { if(c=='\n') line=false; else text[i]=' '; continue; }
        if(block) { if(c=='*'&&next=='/') {text[i]=text[i+1]=' ';++i;block=false;} else if(c!='\n') text[i]=' ';continue; }
        if(quoted) {if(escaped)escaped=false;else if(c=='\\')escaped=true;else if(c=='"')quoted=false;continue;}
        if(c=='"') {quoted=true;continue;}
        if(c=='/'&&(next=='/'||next=='*')) {line=next=='/';block=next=='*';text[i]=text[i+1]=' ';++i;}
    }
    quoted=false;escaped=false;
    for(size_t i=0;i<text.size();++i) {
        char c=text[i];
        if(quoted) {if(escaped)escaped=false;else if(c=='\\')escaped=true;else if(c=='"')quoted=false;continue;}
        if(c=='"') {quoted=true;continue;}
        if(c==',') {size_t j=i+1;while(j<text.size()&&std::isspace((unsigned char)text[j]))++j;if(j<text.size()&&(text[j]==']'||text[j]=='}'))text[i]=' ';}
    }
    auto config=nlohmann::json::parse(text);
    if(!config.is_object()) throw std::runtime_error("OpenCode config must be an object");
    return config;
}
static std::string PluginEntrySpec(const nlohmann::json& entry) {
    if(entry.is_string()) return entry.get<std::string>();
    if(entry.is_object()) return entry.value("package", "");
    return "";
}
static bool UpdateOpenCodePluginConfig(const std::string& spec, bool add, std::string& err) {
    try {
        auto path=PluginConfigPath();auto text=ReadTextFileUtf8(path);
        auto config=TrimAscii(text).empty()?nlohmann::json::object():ParseOpenCodeConfig(text);
        nlohmann::json entries=nlohmann::json::array();bool found=false;
        // Bundled OpenCode 1.19.x uses singular 'plugin'. Migrate plural configs.
        for(const auto* key:{"plugin","plugins"}) if(config.contains(key)) {
            if(!config[key].is_array()) throw std::runtime_error("Plugin setting must be an array");
            for(const auto& entry:config[key]) {
                auto value=PluginEntrySpec(entry);if(value==spec) {found=true;if(!add)continue;}
                if(std::find(entries.begin(),entries.end(),entry)==entries.end()) entries.push_back(entry);
            }
        }
        if(add&&!found)entries.push_back(spec);
        if(!add&&!found){err="Плагин не найден в конфиге";return false;}
        config.erase("plugins");config["plugin"]=entries;
        if(!text.empty()&&!WriteTextFileUtf8Atomic(path+L".bak",text)) throw std::runtime_error("Cannot back up OpenCode config");
        if(!WriteTextFileUtf8Atomic(path,config.dump(2)+"\n")) throw std::runtime_error("Cannot save OpenCode config");
        return true;
    }catch(const std::exception& e){err=e.what();return false;}
}

static std::string PluginSpecError(const std::string& raw) {
    std::string spec = TrimAscii(raw);
    if (spec.empty()) return "Пустой spec плагина";
    if (spec.size() > 220) return "Слишком длинный spec";
    for (unsigned char c : spec) {
        if (c < 0x20 || c == '"' || c == '\'' || c == '\\' || c == ';' || c == '&' || c == '|' ||
            c == '<' || c == '>' || c == '`' || c == '$' || c == '(' || c == ')') {
            return "Недопустимые символы в spec";
        }
    }
    if (spec.rfind("https://github.com/", 0) == 0 || spec.rfind("http://github.com/", 0) == 0 ||
        spec.rfind("https://www.github.com/", 0) == 0 || spec.rfind("github.com/", 0) == 0) {
        size_t p = spec.find("github.com/");
        std::string rest = spec.substr(p + 11);
        size_t cut = rest.find_first_of("?#");
        if (cut != std::string::npos) rest = rest.substr(0, cut);
        std::vector<std::string> parts;
        std::string part;
        for (char c : rest) {
            if (c == '/') { if (!part.empty()) parts.push_back(part); part.clear(); }
            else part += c;
        }
        if (!part.empty()) parts.push_back(part);
        if (parts.size() != 2 || !std::regex_match(parts[0] + "/" + parts[1], std::regex(R"(^[a-zA-Z0-9_.-]+/[a-zA-Z0-9_.-]+$)"))) return "Ссылка GitHub должна содержать owner/repo";
        std::string repo = parts[1];
        if (repo.size() > 4 && repo.substr(repo.size() - 4) == ".git") repo = repo.substr(0, repo.size() - 4);
        // Rebuild outside the loop below via caller; store normalized in-place is
        // not possible here, so this function returns a marker handled by caller.
        return "URL:" + parts[0] + "/" + repo;
    }
    if (spec.rfind("github:", 0) == 0) {
        std::string rest = spec.substr(7);
        if (!std::regex_match(rest, std::regex(R"(^[a-zA-Z0-9_.-]+/[a-zA-Z0-9_.-]+(#[a-zA-Z0-9_./-]+)?$)"))) return "github: укажите owner/repo[#ref]";
        return "";
    }
    if (spec.find("://") != std::string::npos) return "Поддерживается только GitHub URL или npm-пакет";
    if (!std::regex_match(spec, std::regex(R"(^(@[a-zA-Z0-9._-]+/)?[a-zA-Z0-9][a-zA-Z0-9._-]*(@[a-zA-Z0-9._~^*+-]+)?$)"))) return "Некорректное имя npm-пакета";
    if (spec.find("..") != std::string::npos) return "Недопустимый путь в spec";
    return "";
}

static std::string NormalizePluginSpec(const std::string& raw) {
    std::string spec = TrimAscii(raw);
    std::string err = PluginSpecError(spec);
    if (err.rfind("URL:", 0) == 0) return "github:" + err.substr(4);
    return spec;
}

static std::string RunOpenCodePluginCli(const std::string& spec, bool& ok) {
    ok = false;
    std::wstring exe = g_openCodeDir + L"\\runtime\\node_modules\\opencode-ai\\bin\\opencode.exe";
    if (!FileExistsW(exe)) return "opencode.exe не найден: " + WideToUtf8(exe);

    wchar_t tempBase[MAX_PATH] = { 0 };
    GetTempPathW(MAX_PATH, tempBase);
    std::wstring dir = std::wstring(tempBase) + L"DictatorPlugin_" + std::to_wstring(GetTickCount64());
    CreateDirectoryW(dir.c_str(), nullptr);
    std::wstring scriptPath = dir + L"\\install.ps1";
    std::wstring resultPath = dir + L"\\result.json";
    std::wstring logPath = dir + L"\\install.log";
    std::wstring outPath = dir + L"\\stdout.log";
    std::wstring errPath = dir + L"\\stderr.log";
    std::wstring xdgConfig = g_openCodeDir + L"\\data\\config";
    std::wstring xdgData = g_openCodeDir + L"\\data\\share";
    std::wstring xdgCache = g_openCodeDir + L"\\data\\cache";
    std::wstring xdgState = g_openCodeDir + L"\\data\\state";

    auto ps = [](const std::wstring& s) {
        std::wstring out = L"'";
        for (wchar_t c : s) {
            if (c == L'\'') out += L"''";
            else out += c;
        }
        out += L"'";
        return out;
    };

    std::wstring ps1;
    ps1 += L"$ErrorActionPreference = 'Continue'\n";
    ps1 += L"$env:XDG_CONFIG_HOME = " + ps(xdgConfig) + L"\n";
    ps1 += L"$env:XDG_DATA_HOME = " + ps(xdgData) + L"\n";
    ps1 += L"$env:XDG_CACHE_HOME = " + ps(xdgCache) + L"\n";
    ps1 += L"$env:XDG_STATE_HOME = " + ps(xdgState) + L"\n";
    ps1 += L"$env:OPENCODE_DISABLE_UPDATE = '1'\n";
    ps1 += L"$env:OPENCODE_DB = " + ps(xdgData + L"\\opencode\\opencode.db") + L"\n";
    ps1 += L"New-Item -ItemType Directory -Force -Path @($env:XDG_CONFIG_HOME, $env:XDG_DATA_HOME, $env:XDG_CACHE_HOME, $env:XDG_STATE_HOME) | Out-Null\n";
    ps1 += L"$code = -1\n";
    ps1 += L"$log = ''\n";
    ps1 += L"try {\n";
    ps1 += L"  $proc = Start-Process -FilePath " + ps(exe) + L" -ArgumentList @('plugin', " + ps(Utf8ToWide(spec)) + L", '--force') -WorkingDirectory " + ps(dir) + L" -WindowStyle Hidden -Wait -PassThru -RedirectStandardOutput " + ps(outPath) + L" -RedirectStandardError " + ps(errPath) + L"\n";
    ps1 += L"  $code = $proc.ExitCode\n";
    ps1 += L"} catch { $log = $_.Exception.Message; $code = -1 }\n";
    ps1 += L"$out = ''; $err = ''\n";
    ps1 += L"if (Test-Path -LiteralPath " + ps(outPath) + L") { $out = Get-Content -LiteralPath " + ps(outPath) + L" -Raw -Encoding UTF8 -ErrorAction SilentlyContinue }\n";
    ps1 += L"if (Test-Path -LiteralPath " + ps(errPath) + L") { $err = Get-Content -LiteralPath " + ps(errPath) + L" -Raw -Encoding UTF8 -ErrorAction SilentlyContinue }\n";
    ps1 += L"$log = [string]$log + [string]$out + [string]$err\n";
    ps1 += L"if ($log) { $esc = [char]27; $log = $log -replace ($esc + '\\[[0-9;?]*[A-Za-z]'), ''; $log = $log -replace ([char]13), '' }\n";
    ps1 += L"if ($log -and $log.Length -gt 12000) { $log = $log.Substring(0, 12000) }\n";
    ps1 += L"@{ ok = ($code -eq 0); exitCode = $code; log = [string]$log } | ConvertTo-Json -Compress | Set-Content -LiteralPath " + ps(resultPath) + L" -Encoding UTF8\n";

    {
        std::ofstream ofs(scriptPath, std::ios::binary | std::ios::trunc);
        std::string utf8 = WideToUtf8(ps1);
        if (ofs.is_open()) ofs.write(utf8.data(), (std::streamsize)utf8.size());
    }

    bool started = RunPowerShellScript(scriptPath, true, 180000);
    std::string result = started ? ReadTextFileUtf8(resultPath) : "";
    ok = result.find("\"ok\":true") != std::string::npos;
    std::string log = ExtractJsonString(result, "log");
    if (!started && log.empty()) log = "Не удалось запустить установщик OpenCode";
    std::error_code ec;
    fs::remove_all(dir, ec);
    return log;
}

static std::vector<std::string> ReadConfigPluginSpecs() {
    std::vector<std::string> out;
    auto text=ReadTextFileUtf8(PluginConfigPath()); if(TrimAscii(text).empty())return out;
    auto config=ParseOpenCodeConfig(text);
    for(const auto* key:{"plugin","plugins"}) if(config.contains(key)&&config[key].is_array()) for(const auto& entry:config[key]) {
        auto spec=PluginEntrySpec(entry);if(!spec.empty()&&std::find(out.begin(),out.end(),spec)==out.end())out.push_back(spec);
    }
    return out;
}

static std::string PluginStatusJson() {
    std::lock_guard<std::mutex> guard(g_pluginMutex);
    try {
    std::vector<std::string> specs = ReadConfigPluginSpecs();
    std::wstring path = PluginConfigPath();
    std::ostringstream j;
    j << "{\"ok\":true,\"configPath\":\"" << JsonEscape(WideToUtf8(path)) << "\",\"plugins\":[";
    for (size_t i = 0; i < specs.size(); i++) {
        if (i) j << ",";
        j << "{\"spec\":\"" << JsonEscape(specs[i]) << "\",\"enabled\":true}";
    }
    j << "]}";
    return j.str();
    } catch (const std::exception& e) { return nlohmann::json({{"ok",false},{"error",e.what()}}).dump(); }
}

static std::string InstallPluginJson(const std::string& rawSpec, bool uninstall) {
    std::lock_guard<std::mutex> guard(g_pluginMutex);
    try {
    std::string spec = NormalizePluginSpec(rawSpec);
    std::string err = PluginSpecError(rawSpec);
    if (!err.empty() && err.rfind("URL:", 0) != 0) {
        return "{\"ok\":false,\"error\":\"" + JsonEscape(err) + "\"}";
    }
    if (spec.empty()) return "{\"ok\":false,\"error\":\"Пустой spec плагина\"}";

    if (uninstall) {
        std::string cfgErr;
        bool ok = UpdateOpenCodePluginConfig(spec, false, cfgErr);
        if (!ok) {
            return "{\"ok\":false,\"spec\":\"" + JsonEscape(spec) + "\",\"error\":\"" +
                JsonEscape(cfgErr.empty() ? "Не удалось обновить конфиг" : cfgErr) + "\"}";
        }
        std::string version;
        if (CheckBridgeHealth(ReadBridgePort(g_openCodeDir,4096),version)) {
            RunPowerShellScript(g_openCodeDir+L"\\stop-opencode.ps1",true,15000); StartOpenCodeAsync();
        }
        return "{\"ok\":true,\"spec\":\"" + JsonEscape(spec) + "\",\"uninstalled\":true,\"configPath\":\"" +
            JsonEscape(WideToUtf8(PluginConfigPath())) + "\"}";
    }

    auto originalConfig = ReadTextFileUtf8(PluginConfigPath());
    if (!TrimAscii(originalConfig).empty()) ParseOpenCodeConfig(originalConfig);
    bool cliOk = false;
    std::string log = RunOpenCodePluginCli(spec, cliOk);
    if (!cliOk) {
        WriteTextFileUtf8Atomic(PluginConfigPath(), originalConfig);
        return "{\"ok\":false,\"spec\":\"" + JsonEscape(spec) + "\",\"error\":\"OpenCode CLI не установил плагин\"," +
            "\"log\":\"" + JsonEscape(log) + "\"}";
    }
    std::string cfgErr;
    if (!UpdateOpenCodePluginConfig(spec, true, cfgErr)) {
        return "{\"ok\":false,\"spec\":\"" + JsonEscape(spec) + "\",\"error\":\"" +
            JsonEscape(cfgErr.empty() ? "Не удалось обновить opencode.json" : cfgErr) + "\",\"log\":\"" + JsonEscape(log) + "\"}";
    }

    bool restarted = false;
    int port = ReadBridgePort(g_openCodeDir, 4096);
    std::string version;
    if (!g_openCodeDir.empty() && CheckBridgeHealth(port, version)) {
        RunPowerShellScript(g_openCodeDir + L"\\stop-opencode.ps1", true, 15000);
        g_openCodeWeStarted = false;
        StartOpenCodeAsync();
        restarted = true;
    }

    std::vector<std::string> installedSpecs = ReadConfigPluginSpecs();
    std::ostringstream j;
    j << "{\"ok\":true,\"spec\":\"" << JsonEscape(spec) << "\""
      << ",\"configPath\":\"" << JsonEscape(WideToUtf8(PluginConfigPath())) << "\""
      << ",\"log\":\"" << JsonEscape(log) << "\""
      << ",\"restarted\":" << (restarted ? "true" : "false")
      << ",\"plugins\":[";
    for (size_t i = 0; i < installedSpecs.size(); i++) {
        if (i) j << ",";
        j << "{\"spec\":\"" << JsonEscape(installedSpecs[i]) << "\",\"enabled\":true}";
    }
    j << "]}";
    return j.str();
    } catch (const std::exception& e) { return nlohmann::json({{"ok",false},{"error",e.what()}}).dump(); }
}

static std::string QueryOpenRouterKey(const std::string& secret) {
    if (secret.empty()) return "{\"ok\":false,\"error\":\"Empty key\"}";

    HINTERNET hSession = WinHttpOpen(L"Dictator/0.1.4", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) return "{\"ok\":false,\"error\":\"WinHttpOpen failed\"}";

    HINTERNET hConnect = WinHttpConnect(hSession, L"openrouter.ai", INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!hConnect) {
        WinHttpCloseHandle(hSession);
        return "{\"ok\":false,\"error\":\"WinHttpConnect failed\"}";
    }

    HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"GET", L"/api/v1/key", nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (!hRequest) {
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return "{\"ok\":false,\"error\":\"WinHttpOpenRequest failed\"}";
    }

    std::wstring authHeader = L"Authorization: Bearer " + Utf8ToWide(secret) + L"\r\n";
    WinHttpAddRequestHeaders(hRequest, authHeader.c_str(), (DWORD)-1L, WINHTTP_ADDREQ_FLAG_ADD);

    std::string resultJson = "{\"ok\":false,\"error\":\"Request failed\"}";
    if (WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(hRequest, nullptr)) {
        DWORD statusCode = 0;
        DWORD statusSize = sizeof(statusCode);
        WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX);

        std::string body;
        DWORD bytesAvail = 0;
        while (WinHttpQueryDataAvailable(hRequest, &bytesAvail) && bytesAvail > 0) {
            std::string chunk(bytesAvail, '\0');
            DWORD bytesRead = 0;
            if (WinHttpReadData(hRequest, &chunk[0], bytesAvail, &bytesRead) && bytesRead > 0) {
                chunk.resize(bytesRead);
                body += chunk;
            } else {
                break;
            }
        }
        if (statusCode >= 200 && statusCode < 300 && !body.empty()) {
            if (body.find("\"data\"") != std::string::npos) {
                size_t p = body.find("\"data\"");
                size_t brace = body.find('{', p);
                if (brace != std::string::npos) {
                    std::string inner = body.substr(brace);
                    while (!inner.empty() && std::isspace((unsigned char)inner.back())) inner.pop_back();
                    if (!inner.empty() && inner.back() == '}') inner.pop_back();
                    while (!inner.empty() && std::isspace((unsigned char)inner.back())) inner.pop_back();
                    if (!inner.empty() && inner.back() == '}') {
                        resultJson = "{\"ok\":true,\"data\":" + inner + "}";
                    } else {
                        resultJson = "{\"ok\":true,\"data\":" + body + "}";
                    }
                }
            } else {
                resultJson = "{\"ok\":true,\"data\":" + body + "}";
            }
        } else {
            resultJson = "{\"ok\":false,\"error\":\"HTTP " + std::to_string(statusCode) + "\"}";
        }
    }

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return resultJson;
}

static std::string QueryResponseHeader(HINTERNET hRequest, LPCWSTR name) {
    DWORD size = 0;
    WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_CUSTOM, name, WINHTTP_NO_OUTPUT_BUFFER, &size, WINHTTP_NO_HEADER_INDEX);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || size == 0) return "";
    std::wstring buf(size / sizeof(wchar_t) + 1, L'\0');
    if (!WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_CUSTOM, name, &buf[0], &size, WINHTTP_NO_HEADER_INDEX)) return "";
    size_t len = buf.find(L'\0');
    if (len != std::wstring::npos) buf.resize(len);
    return WideToUtf8(buf);
}

// OpenRouter/Google блокируют прямое подключение с этого IP (403 Access
// denied by security policy), но работают через системный прокси. WinHTTP не
// читает настройки WinINET, поэтому берём прокси из реестра, если явный не задан.
static std::wstring ReadWinInetProxy() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
                      L"Software\\Microsoft\\Windows\\CurrentVersion\\Internet Settings",
                      0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return L"";
    }
    DWORD enabled = 0;
    DWORD type = 0;
    DWORD cb = sizeof(enabled);
    RegQueryValueExW(hKey, L"ProxyEnable", nullptr, &type,
                     reinterpret_cast<LPBYTE>(&enabled), &cb);
    std::wstring raw;
    if (enabled) {
        wchar_t buf[2048] = {0};
        cb = sizeof(buf) - sizeof(wchar_t);
        if (RegQueryValueExW(hKey, L"ProxyServer", nullptr, &type,
                             reinterpret_cast<LPBYTE>(buf), &cb) == ERROR_SUCCESS) {
            raw = buf;
        }
    }
    RegCloseKey(hKey);
    if (raw.empty()) return L"";
    // Значение бывает "host:port" или "http=host:port;https=host:port".
    if (raw.find(L'=') == std::wstring::npos) return raw;

    std::wstring httpsProxy, httpProxy;
    std::wstringstream ss(raw);
    std::wstring entry;
    while (std::getline(ss, entry, L';')) {
        const auto eq = entry.find(L'=');
        if (eq == std::wstring::npos) continue;
        const std::wstring scheme = entry.substr(0, eq);
        const std::wstring value = entry.substr(eq + 1);
        if (_wcsicmp(scheme.c_str(), L"https") == 0) httpsProxy = value;
        else if (_wcsicmp(scheme.c_str(), L"http") == 0) httpProxy = value;
    }
    return !httpsProxy.empty() ? httpsProxy : httpProxy;
}

static bool LegacyBridgePort(int port) {
    return port > 0 && (port == 4096 || port == 4196 ||
                         port == ReadBridgePort(g_openCodeDir,4096) ||
                         port == ReadBridgePort(g_antigravityDir,4196));
}

static std::string ProxyHttpRequest(const std::string& urlUtf8, const std::string& methodUtf8, const std::string& headersUtf8, const std::string& bodyUtf8, const std::string& proxyUtf8, int timeoutOverrideMs = 0, bool followRedirects = true, bool protectDesktopProfile = false) {
    std::wstring wUrl = Utf8ToWide(urlUtf8);
    URL_COMPONENTS uc = { 0 };
    uc.dwStructSize = sizeof(uc);
    wchar_t hostBuf[256] = { 0 };
    wchar_t pathBuf[2048] = { 0 };
    uc.lpszHostName = hostBuf;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = pathBuf;
    uc.dwUrlPathLength = 2048;

    if (!WinHttpCrackUrl(wUrl.c_str(), (DWORD)wUrl.size(), 0, &uc)) {
        return "{\"status\":0,\"error\":\"Invalid URL\"}";
    }

    if (protectDesktopProfile && LegacyBridgePort(uc.nPort))
        return R"({"status":403,"error":"legacy_bridge_disabled"})";
    if (protectDesktopProfile) followRedirects = false;
    std::wstring wProxy = Utf8ToWide(proxyUtf8);
    const bool loopback=_wcsicmp(uc.lpszHostName,L"localhost")==0||wcsncmp(uc.lpszHostName,L"127.",4)==0||_wcsicmp(uc.lpszHostName,L"::1")==0||_wcsicmp(uc.lpszHostName,L"[::1]")==0;
    if(loopback)wProxy.clear();else if (wProxy.empty()) wProxy = ReadWinInetProxy();
    if (protectDesktopProfile && !wProxy.empty()) {
        // WinHTTP also accepts protocol-specific proxy lists. Check every
        // explicitly supplied port before forwarding credentials across it.
        static const std::wregex portSuffix(L":([0-9]{1,5})(?=[; \\t/]|$)");
        for (auto it=std::wsregex_iterator(wProxy.begin(),wProxy.end(),portSuffix);
             it!=std::wsregex_iterator();++it) {
            if (LegacyBridgePort(std::stoi((*it)[1].str())))
                return R"({"status":403,"error":"legacy_bridge_disabled"})";
        }
    }
    DWORD accessType = wProxy.empty() ? WINHTTP_ACCESS_TYPE_NO_PROXY : WINHTTP_ACCESS_TYPE_NAMED_PROXY;
    LPCWSTR proxyName = wProxy.empty() ? WINHTTP_NO_PROXY_NAME : wProxy.c_str();
    HINTERNET hSession = WinHttpOpen(
        L"Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36",
        accessType, proxyName, WINHTTP_NO_PROXY_BYPASS, 0
    );
    if (!hSession) return "{\"status\":0,\"error\":\"WinHttpOpen failed\"}";

    DWORD timeoutMs = timeoutOverrideMs > 0 ? (DWORD)timeoutOverrideMs : 120000;
    DWORD connectTimeout = timeoutOverrideMs > 0 ? (DWORD)timeoutOverrideMs : 15000;
    WinHttpSetTimeouts(hSession, connectTimeout, connectTimeout, connectTimeout, timeoutMs);

    HINTERNET hConnect = WinHttpConnect(hSession, uc.lpszHostName, uc.nPort, 0);
    if (!hConnect) {
        WinHttpCloseHandle(hSession);
        return "{\"status\":0,\"error\":\"WinHttpConnect failed\"}";
    }

    std::wstring wMethod = Utf8ToWide(methodUtf8.empty() ? "POST" : methodUtf8);
    DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET hRequest = WinHttpOpenRequest(hConnect, wMethod.c_str(), uc.lpszUrlPath, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!hRequest) {
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return "{\"status\":0,\"error\":\"WinHttpOpenRequest failed\"}";
    }

    if (!followRedirects) {
        DWORD policy=WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        if(!WinHttpSetOption(hRequest,WINHTTP_OPTION_REDIRECT_POLICY,&policy,sizeof(policy))) {
            WinHttpCloseHandle(hRequest); WinHttpCloseHandle(hConnect); WinHttpCloseHandle(hSession);
            return "{}";
        }
    }
    if (!headersUtf8.empty()) {
        std::wstring wHeaders = Utf8ToWide(headersUtf8);
        WinHttpAddRequestHeaders(hRequest, wHeaders.c_str(), (DWORD)-1L, WINHTTP_ADDREQ_FLAG_ADD);
    }

    BOOL sent = WinHttpSendRequest(
        hRequest,
        WINHTTP_NO_ADDITIONAL_HEADERS, 0,
        bodyUtf8.empty() ? WINHTTP_NO_REQUEST_DATA : (LPVOID)bodyUtf8.data(),
        (DWORD)bodyUtf8.size(),
        (DWORD)bodyUtf8.size(),
        0
    );

    std::string out = "{\"status\":0,\"error\":\"Network request failed\"}";
    if (sent && WinHttpReceiveResponse(hRequest, nullptr)) {
        DWORD statusCode = 0;
        DWORD statusSize = sizeof(statusCode);
        WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX);

        std::string respBody;
        DWORD bytesAvail = 0;
        while (WinHttpQueryDataAvailable(hRequest, &bytesAvail) && bytesAvail > 0) {
            std::string chunk(bytesAvail, '\0');
            DWORD bytesRead = 0;
            if (WinHttpReadData(hRequest, &chunk[0], bytesAvail, &bytesRead) && bytesRead > 0) {
                chunk.resize(bytesRead);
                respBody += chunk;
            } else {
                break;
            }
        }
        std::string retryAfter = QueryResponseHeader(hRequest, L"Retry-After");
        std::string rateReset = QueryResponseHeader(hRequest, L"X-RateLimit-Reset");
        std::string rateResetAfter = QueryResponseHeader(hRequest, L"X-RateLimit-Reset-After");
        std::string rateRemaining = QueryResponseHeader(hRequest, L"X-RateLimit-Remaining");
        out = "{\"status\":" + std::to_string(statusCode) + ",\"body\":\"" + JsonEscape(respBody) + "\"";
        if (!retryAfter.empty()) out += ",\"retryAfter\":\"" + JsonEscape(retryAfter) + "\"";
        if (!rateReset.empty()) out += ",\"rateLimitReset\":\"" + JsonEscape(rateReset) + "\"";
        if (!rateResetAfter.empty()) out += ",\"rateLimitResetAfter\":\"" + JsonEscape(rateResetAfter) + "\"";
        if (!rateRemaining.empty()) out += ",\"rateLimitRemaining\":\"" + JsonEscape(rateRemaining) + "\"";
        nlohmann::json quotaHeaders=nlohmann::json::object();
        for(const auto* name:{
            L"retry-after",L"x-ratelimit-limit",L"x-ratelimit-remaining",L"x-ratelimit-reset",
            L"x-ratelimit-limit-requests",L"x-ratelimit-remaining-requests",L"x-ratelimit-reset-requests",
            L"x-ratelimit-limit-tokens",L"x-ratelimit-remaining-tokens",L"x-ratelimit-reset-tokens",
            L"anthropic-ratelimit-requests-limit",L"anthropic-ratelimit-requests-remaining",L"anthropic-ratelimit-requests-reset",
            L"anthropic-ratelimit-tokens-limit",L"anthropic-ratelimit-tokens-remaining",L"anthropic-ratelimit-tokens-reset",
            L"anthropic-ratelimit-input-tokens-limit",L"anthropic-ratelimit-input-tokens-remaining",L"anthropic-ratelimit-input-tokens-reset",
            L"anthropic-ratelimit-output-tokens-limit",L"anthropic-ratelimit-output-tokens-remaining",L"anthropic-ratelimit-output-tokens-reset",
            L"x-codex-primary-used-percent",L"x-codex-primary-window-minutes",L"x-codex-primary-reset-at",L"x-codex-primary-reset-after-seconds",
            L"x-codex-secondary-used-percent",L"x-codex-secondary-window-minutes",L"x-codex-secondary-reset-at",L"x-codex-secondary-reset-after-seconds"}){
            auto value=QueryResponseHeader(hRequest,name);
            if(!value.empty())quotaHeaders[WideToUtf8(name)]=std::move(value);
        }
        if(!quotaHeaders.empty())out+=",\"headers\":"+quotaHeaders.dump(-1,' ',false,nlohmann::json::error_handler_t::replace);
        out += "}";
    }

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return out;
}

// ---------------------------------------------------------------------------
// OAuth helpers: GitHub Device Flow and Google OAuth (desktop/loopback).
// ---------------------------------------------------------------------------
static long long NowMs() {
    return (long long)std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

static std::string UrlEncode(const std::string& s) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size() + 16);
    for (unsigned char c : s) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
            out += (char)c;
        } else {
            out += '%';
            out += hex[c >> 4];
            out += hex[c & 15];
        }
    }
    return out;
}

static std::string UrlDecode(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); i++) {
        char c = s[i];
        if (c == '+') {
            out += ' ';
        } else if (c == '%' && i + 2 < s.size()) {
            auto hexVal = [](char h) -> int {
                if (h >= '0' && h <= '9') return h - '0';
                if (h >= 'a' && h <= 'f') return h - 'a' + 10;
                if (h >= 'A' && h <= 'F') return h - 'A' + 10;
                return -1;
            };
            int hi = hexVal(s[i + 1]);
            int lo = hexVal(s[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out += (char)((hi << 4) | lo);
                i += 2;
            } else {
                out += c;
            }
        } else {
            out += c;
        }
    }
    return out;
}

static std::string QueryParam(const std::string& query, const std::string& name) {
    size_t pos = 0;
    while (pos <= query.size()) {
        size_t amp = query.find('&', pos);
        std::string pair = query.substr(pos, amp == std::string::npos ? std::string::npos : amp - pos);
        size_t eq = pair.find('=');
        if (eq != std::string::npos && pair.substr(0, eq) == name) {
            return UrlDecode(pair.substr(eq + 1));
        }
        if (amp == std::string::npos) break;
        pos = amp + 1;
    }
    return "";
}

static std::string RandomHex(size_t bytes) {
    std::vector<unsigned char> buf(bytes, 0);
    bool filled = false;
    HCRYPTPROV prov = 0;
    if (CryptAcquireContextW(&prov, nullptr, nullptr, PROV_RSA_FULL,
                             CRYPT_VERIFYCONTEXT | CRYPT_SILENT)) {
        filled = CryptGenRandom(prov, (DWORD)buf.size(), buf.data()) != FALSE;
        CryptReleaseContext(prov, 0);
    }
    if (!filled) {
        std::random_device rd;
        for (size_t i = 0; i < buf.size(); i++) buf[i] = (unsigned char)(rd() & 0xFF);
    }
    static const char* hex = "0123456789abcdef";
    std::string out;
    out.reserve(bytes * 2);
    for (unsigned char c : buf) {
        out += hex[c >> 4];
        out += hex[c & 15];
    }
    return out;
}

static std::string Sha256Raw(const std::string& data) {
    std::string out;
    HCRYPTPROV prov = 0;
    if (!CryptAcquireContextW(&prov, nullptr, nullptr, PROV_RSA_AES,
                              CRYPT_VERIFYCONTEXT | CRYPT_SILENT)) {
        return out;
    }
    HCRYPTHASH hash = 0;
    if (CryptCreateHash(prov, CALG_SHA_256, 0, 0, &hash)) {
        if (CryptHashData(hash, (const BYTE*)data.data(), (DWORD)data.size(), 0)) {
            BYTE digest[32] = { 0 };
            DWORD len = sizeof(digest);
            if (CryptGetHashParam(hash, HP_HASHVAL, digest, &len, 0)) {
                out.assign((const char*)digest, len);
            }
        }
        CryptDestroyHash(hash);
    }
    CryptReleaseContext(prov, 0);
    return out;
}

static std::string Base64UrlEncode(const std::string& in) {
    static const char* tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    int val = 0, valb = -6;
    for (unsigned char c : in) {
        val = (val << 8) + c;
        valb += 8;
        while (valb >= 0) {
            out.push_back(tbl[(val >> valb) & 0x3F]);
            valb -= 6;
        }
    }
    if (valb > -6) out.push_back(tbl[((val << 8) >> (valb + 8)) & 0x3F]);
    while (out.size() % 4) out.push_back('=');
    for (char& c : out) {
        if (c == '+') c = '-';
        else if (c == '/') c = '_';
    }
    while (!out.empty() && out.back() == '=') out.pop_back();
    return out;
}

static std::string HtmlEscape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 16);
    for (char c : s) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&#39;"; break;
            default: out += c; break;
        }
    }
    return out;
}

static int HttpText(const std::string& url, const std::string& method,
                    const std::string& headers, const std::string& body,
                    std::string& out, int timeoutMs = 25000, nlohmann::json* responseHeaders=nullptr) {
    std::string res = ProxyHttpRequest(url, method, headers, body, "", timeoutMs);
    int status = ExtractJsonInt(res, "status");
    out = ExtractJsonString(res, "body");
    if (out.empty() && status == 0) out = ExtractJsonString(res, "error");
    if(responseHeaders){
        const auto response=nlohmann::json::parse(res,nullptr,false);
        *responseHeaders=response.is_object()?response.value("headers",nlohmann::json::object()):nlohmann::json::object();
    }
    return status;
}

static int ReadBridgePort(const std::wstring& dir, int defaultPort) {
    if (dir.empty()) return 0;
    std::string raw = TrimAscii(ReadTextFileUtf8(dir + L"\\data\\server.port"));
    if (raw.empty()) return defaultPort;
    int port = std::atoi(raw.c_str());
    return (port > 0 && port < 65536) ? port : defaultPort;
}

static int ReadOpenCodePort() {
    return ReadBridgePort(g_openCodeDir, 4096);
}

static int ReadAntigravityPort() {
    return ReadBridgePort(g_antigravityDir, 4196);
}

static bool CheckBridgeHealth(int port, std::string& version) {
    if (port <= 0) return false;
    std::string url = "http://127.0.0.1:" + std::to_string(port) + "/global/health";
    std::string res = ProxyHttpRequest(url, "GET", "", "", "", 1500);
    if (ExtractJsonInt(res, "status") != 200) return false;
    std::string body = ExtractJsonString(res, "body");
    if (body.find("\"healthy\":true") == std::string::npos) return false;
    version = ExtractJsonString(body, "version");
    return true;
}

static bool RunPowerShellScript(const std::wstring& scriptPath, bool waitForExit, DWORD waitMs = 90000) {
    if (!FileExistsW(scriptPath)) return false;
    std::wstring cmd = L"powershell.exe -NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File \"" + scriptPath + L"\"";
    std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
    cmdBuf.push_back(0);

    STARTUPINFOW si;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi;
    ZeroMemory(&pi, sizeof(pi));

    std::wstring cwd = !g_openCodeProjectDir.empty() ? g_openCodeProjectDir
        : (!g_antigravityProjectDir.empty() ? g_antigravityProjectDir : GetModuleDir());
    BOOL ok = CreateProcessW(nullptr, cmdBuf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, cwd.c_str(), &si, &pi);
    if (!ok) return false;

    bool success = true;
    if (waitForExit) {
        DWORD wait = WaitForSingleObject(pi.hProcess, waitMs);
        DWORD code = 1;
        if (wait != WAIT_OBJECT_0) { TerminateProcess(pi.hProcess, 124); success = false; }
        else { GetExitCodeProcess(pi.hProcess, &code); success = code == 0; }
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return success;
}

static std::string BridgeStatusJson(const std::wstring& dir, const std::wstring& projectDir, const wchar_t* startScript, int defaultPort, bool starting) {
    bool installed = !dir.empty() && FileExistsW(dir + L"\\" + startScript);
    int port = ReadBridgePort(dir, defaultPort);
    std::string version;
    bool running = installed && CheckBridgeHealth(port, version);
    std::string state = running ? "running" : (starting ? "starting" : "stopped");
    std::string url = port > 0 ? ("http://127.0.0.1:" + std::to_string(port)) : "";
    std::ostringstream j;
    j << "{"
      << "\"installed\":" << (installed ? "true" : "false")
      << ",\"running\":" << (running ? "true" : "false")
      << ",\"starting\":" << (starting ? "true" : "false")
      << ",\"status\":\"" << state << "\""
      << ",\"port\":" << port
      << ",\"url\":\"" << JsonEscape(url) << "\""
      << ",\"version\":\"" << JsonEscape(version) << "\""
      << ",\"dir\":\"" << JsonEscape(WideToUtf8(dir)) << "\""
      << ",\"projectDir\":\"" << JsonEscape(WideToUtf8(projectDir)) << "\""
      << "}";
    return j.str();
}

static std::string OpenCodeStatusJson() {
    return BridgeStatusJson(g_openCodeDir, g_openCodeProjectDir, L"start-opencode.ps1", 4096, g_openCodeStarting);
}

static std::string AntigravityStatusJson() {
    return BridgeStatusJson(g_antigravityDir, g_antigravityProjectDir, L"start-antigravity.ps1", 4196, g_antigravityStarting);
}

static void StartBridgeAsync(const std::wstring& dir, const wchar_t* startScript, int defaultPort, std::atomic<bool>& startingFlag, std::atomic<bool>& weStartedFlag) {
    if (dir.empty()) return;
    if (startingFlag.exchange(true)) return;
    std::wstring script = dir + L"\\" + startScript;
    std::thread([dir, script, defaultPort, &startingFlag, &weStartedFlag]() {
        int port = ReadBridgePort(dir, defaultPort);
        std::string version;
        if (CheckBridgeHealth(port, version)) {
            startingFlag = false;
            return;
        }
        weStartedFlag = true;
        RunPowerShellScript(script, true, 90000);
        startingFlag = false;
    }).detach();
}

static void StartOpenCodeAsync() {
    StartBridgeAsync(g_openCodeDir, L"start-opencode.ps1", 4096, g_openCodeStarting, g_openCodeWeStarted);
}

static void StartAntigravityAsync() {
    StartBridgeAsync(g_antigravityDir, L"start-antigravity.ps1", 4196, g_antigravityStarting, g_antigravityWeStarted);
}

static void StopOpenCodeForExit() {
    if (!g_openCodeWeStarted || g_openCodeDir.empty()) return;
    RunPowerShellScript(g_openCodeDir + L"\\stop-opencode.ps1", false);
}

static void StopAntigravityForExit() {
    if (!g_antigravityWeStarted || g_antigravityDir.empty()) return;
    RunPowerShellScript(g_antigravityDir + L"\\stop-antigravity.ps1", false);
}

static std::string Base64Decode(const std::string& in) {
    static const int T[256] = {
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,62,-1,-1,-1,63,52,53,54,55,56,57,58,59,60,61,-1,-1,-1,-1,-1,-1,
        -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,-1,-1,-1,-1,-1,
        -1,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1
    };
    std::string out;
    int val = 0, valb = -8;
    for (unsigned char c : in) {
        if (T[c] == -1) continue;
        val = (val << 6) + T[c];
        valb += 6;
        if (valb >= 0) {
            out.push_back((char)((val >> valb) & 0xFF));
            valb -= 8;
        }
    }
    return out;
}

static std::string HandleSaveBinaryDialog(const std::string& filenameUtf8, const std::string& b64) {
    wchar_t fileBuf[MAX_PATH] = { 0 };
    std::wstring wName = Utf8ToWide(filenameUtf8.empty() ? "archive.zip" : filenameUtf8);
    wcsncpy_s(fileBuf, MAX_PATH, wName.c_str(), _TRUNCATE);

    OPENFILENAMEW ofn = { 0 };
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_mainHwnd;
    ofn.lpstrFilter = L"ZIP Archive (*.zip)\0*.zip\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrDefExt = L"zip";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;

    if (!GetSaveFileNameW(&ofn)) return "{\"ok\":false,\"cancelled\":true}";
    std::string raw = Base64Decode(b64);
    std::ofstream ofs(fileBuf, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) return "{\"ok\":false,\"error\":\"Cannot write file\"}";
    ofs.write(raw.data(), (std::streamsize)raw.size());
    ofs.close();
    return "{\"ok\":true,\"path\":\"" + JsonEscape(WideToUtf8(fileBuf)) + "\"}";
}

static std::string HandleExportDialog(const std::string& filenameUtf8, const std::string& contentUtf8) {
    wchar_t fileBuf[MAX_PATH] = { 0 };
    std::wstring wName = Utf8ToWide(filenameUtf8.empty() ? "chat.md" : filenameUtf8);
    wcsncpy_s(fileBuf, MAX_PATH, wName.c_str(), _TRUNCATE);

    OPENFILENAMEW ofn = { 0 };
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_mainHwnd;
    ofn.lpstrFilter = L"Markdown (*.md)\0*.md\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrDefExt = L"md";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;

    if (!GetSaveFileNameW(&ofn)) {
        return "{\"ok\":false,\"cancelled\":true}";
    }

    std::ofstream ofs(fileBuf, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) {
        return "{\"ok\":false,\"error\":\"Cannot open file for writing\"}";
    }
    ofs.write(contentUtf8.data(), (std::streamsize)contentUtf8.size());
    ofs.close();
    return "{\"ok\":true,\"path\":\"" + JsonEscape(WideToUtf8(fileBuf)) + "\"}";
}

static bool DesktopResponseProfileStale();
static void SendHttpResponse(SOCKET client, const char* status, const char* contentType, const std::string& body) {
    const bool profileStale = DesktopResponseProfileStale();
    if (profileStale) {
        status="409 Conflict";contentType="application/json";
    }
    static const std::string stale = R"({"ok":false,"error":"profile_changed"})";
    const auto& payload = profileStale ? stale : body;
    std::ostringstream hdr;
    hdr << "HTTP/1.1 " << status << "\r\n"
        << "Content-Type: " << contentType << "\r\n"
        << "Content-Length: " << payload.size() << "\r\n"
        << "Cache-Control: no-store\r\n"
        << "X-Frame-Options: SAMEORIGIN\r\n"
        << "X-Content-Type-Options: nosniff\r\n"
        << "Referrer-Policy: no-referrer\r\n"
        << "Content-Security-Policy: script-src 'self' 'unsafe-inline'; object-src 'none'; base-uri 'none'; frame-ancestors 'self'\r\n"
        << "Cross-Origin-Resource-Policy: same-origin\r\n"
        << "Connection: close\r\n\r\n";
    std::string h = hdr.str();
    send(client, h.data(), (int)h.size(), 0);
    size_t sent = 0;
    while (sent < payload.size()) {
        int n = send(client, payload.data() + sent, (int)(payload.size() - sent), 0);
        if (n <= 0) break;
        sent += (size_t)n;
    }
}

#include "desktop_profile_security.h"
#include "native_support.h"
#include "github_workspace.h"
#include "chat_images.h"
#include "obsidian_support.h"
#include "subscriptions.h"
#include "agent_runtime.h"
#include "ollama_support.h"
#include "site_account.h"
#include "update.h"
#include "local_action.h"

// A fixed capability, not a command, model tool, URL handler or shell.
static std::string ConfirmDesktopApp(const DesktopProfileScope& profile, HWND owner, const std::string& body) {
    static std::mutex dialog;
    std::unique_lock<std::mutex> one(dialog, std::try_to_lock);
    if (!one || body.size()>80 || !owner || !IsWindow(owner) || !ProfileSessionValid(profile)) return "unavailable";
    const auto request=nlohmann::json::parse(body,nullptr,false);
    if (!request.is_object() || request.size()!=2 || !request.contains("app") || !request.contains("lang") ||
        (request.at("lang")!="ru" && request.at("lang")!="en")) return "invalid";
    const auto& id=request.at("app");
    const bool en=request.at("lang")=="en";
    const wchar_t* exe=nullptr;
    const wchar_t* label=nullptr;
    if(id=="browser") label=en?L"the built-in browser panel":L"панель встроенного браузера";
    else if(id=="notepad"){exe=L"notepad.exe";label=en?L"Notepad":L"Блокнот";}
    else if(id=="calculator"){exe=L"calc.exe";label=en?L"Calculator":L"Калькулятор";}
    else if(id=="explorer"){exe=L"explorer.exe";label=en?L"File Explorer":L"Проводник";}
    else if(id=="settings")label=en?L"Windows Settings":L"параметры Windows";
    else if(id=="bluetooth")label=en?L"Bluetooth settings":L"параметры Bluetooth";
    else return "invalid";

    std::wstring question=en?L"Open ":L"Открыть ";
    question+=label;
    question+=en?L"?\n\nOnly this action will be allowed. No file, website or chat text will be passed."
                :L"?\n\nРазрешение только на этот запуск. Файлы, адреса сайтов и текст чата не передаются.";
    if(MessageBoxW(owner,question.c_str(),L"Dictator · UltraCode",MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2)!=IDYES)
        return "cancelled";
    if(!IsWindow(owner) || !ProfileSessionValid(profile)) return "unavailable";
    if(id=="settings" || id=="bluetooth"){
        // Fixed Windows Settings pages only. No settings mutation or device pairing.
        const wchar_t* page=id=="settings"?L"ms-settings:":L"ms-settings:bluetooth";
        return reinterpret_cast<INT_PTR>(ShellExecuteW(owner,L"open",page,nullptr,nullptr,SW_SHOWNORMAL))>32?"started":"unavailable";
    }
    if(!exe)return "panel";
    wchar_t root[MAX_PATH]{};
    const UINT n=id=="explorer"?GetSystemWindowsDirectoryW(root,MAX_PATH):GetSystemDirectoryW(root,MAX_PATH);
    if(!n || n>=MAX_PATH)return "unavailable";
    const std::wstring absolute=std::wstring(root)+L"\\"+exe;
    STARTUPINFOW start{};start.cb=sizeof(start);
    PROCESS_INFORMATION process{};
    if(!CreateProcessW(absolute.c_str(),nullptr,nullptr,nullptr,FALSE,0,nullptr,root,&start,&process))return "unavailable";
    CloseHandle(process.hThread);CloseHandle(process.hProcess);
    return "started";
}

static void HandleClientSocket(SOCKET client) {
    std::string raw;
    char buf[8192];
    size_t headerEnd = std::string::npos;
    constexpr size_t maxHeader = 32 * 1024;
    constexpr size_t maxBody = 256ull * 1024 * 1024;
    DWORD idleTimeout = 5000;
    setsockopt(client,SOL_SOCKET,SO_RCVTIMEO,reinterpret_cast<const char*>(&idleTimeout),sizeof(idleTimeout));

    // Do not receive or allocate the full body before checking the request's authority.
    const auto headerDeadline = GetTickCount64() + 5000;
    while (headerEnd == std::string::npos && GetTickCount64() < headerDeadline) {
        int n = recv(client,buf,sizeof(buf),0);
        if (n<=0) break;
        raw.append(buf,n);
        headerEnd = raw.find("\r\n\r\n");
        if ((headerEnd == std::string::npos ? raw.size() : headerEnd) > maxHeader) {
            SendHttpResponse(client,"431 Request Header Fields Too Large","application/json",R"({"ok":false,"error":"header_limit"})");
            closesocket(client);
            return;
        }
    }
    if (headerEnd == std::string::npos || GetTickCount64() >= headerDeadline) {
        closesocket(client);
        return;
    }

    // Browsers must not be able to invoke local filesystem tools from another site.
    auto requestHeader = [&](const std::string& name) {
        std::istringstream headers(raw.substr(0, headerEnd)); std::string line;
        while (std::getline(headers, line)) {
            size_t colon=line.find(':'); if(colon==std::string::npos)continue;
            std::string key=line.substr(0,colon);
            std::transform(key.begin(),key.end(),key.begin(),[](unsigned char c){return (char)std::tolower(c);});
            if(key==name)return TrimAscii(line.substr(colon+1));
        }
        return std::string();
    };
    const std::string expectedHost="127.0.0.1:"+std::to_string(g_serverPort);
    const std::string origin=requestHeader("origin"), host=requestHeader("host");
    if(host!=expectedHost || (!origin.empty() && origin!="http://"+expectedHost)) {
        SendHttpResponse(client,"403 Forbidden","application/json","{\"ok\":false,\"error\":\"Foreign origin rejected\"}");
        closesocket(client);return;
    }
    std::string reqLineEnd = raw.substr(0, raw.find("\r\n"));
    std::istringstream iss(reqLineEnd);
    std::string method, path;
    iss >> method >> path;
    std::string query;
    size_t qPos = path.find('?');
    if (qPos != std::string::npos) {
        query = path.substr(qPos + 1);
        path = path.substr(0, qPos);
    }
    const bool oauthCallback = method == "POST" && path == "/api/auth/site/callback";
    const bool githubProject = method == "POST" && (path == "/api/project/github/pick" || path == "/api/project/github/open");
    if (path.rfind("/api/", 0) == 0 && !oauthCallback &&
        !DesktopCapabilityMatches(requestHeader("x-dictator-desktop"))) {
        SendHttpResponse(client,"403 Forbidden","application/json","{\"ok\":false,\"error\":\"desktop_authorization_required\"}");
        closesocket(client);
        return;
    }
    const auto profile = CurrentDesktopProfile();
    const DesktopProfileBinding profileBinding(profile);
    const bool scopedRoute = path.rfind("/api/",0)==0 &&
        path.rfind("/api/auth/site/",0)!=0 && path.rfind("/api/window",0)!=0 &&
        path!="/api/info" && path!="/api/agents/status" &&
        path!="/api/opencode/status" && path!="/api/antigravity/status" &&
        path!="/api/plugins/status";
    if (scopedRoute && requestHeader("x-dictator-profile") != profile.Version()) {
        SendHttpResponse(client,"409 Conflict","application/json",R"({"ok":false,"error":"profile_changed"})");
        closesocket(client);
        return;
    }
    if(scopedRoute && !ProfileSessionValid(profile)){
        SendHttpResponse(client,"401 Unauthorized","application/json",R"({"ok":false,"error":"session_expired"})");
        closesocket(client);return;
    }
    t_desktopResponseScoped = scopedRoute;
    const auto lengthText = requestHeader("content-length");
    if (!requestHeader("transfer-encoding").empty() ||
        lengthText.find_first_not_of("0123456789") != std::string::npos) {
        SendHttpResponse(client,"400 Bad Request","application/json",R"({"ok":false,"error":"invalid_request_framing"})");
        closesocket(client);return;
    }
    size_t contentLength = 0;
    const size_t bodyLimit = oauthCallback ? 26000 : (githubProject ? 2048 : maxBody);
    for (const char digit : lengthText) {
        const auto value=static_cast<size_t>(digit-'0');
        if (contentLength > (bodyLimit-value)/10) {
            SendHttpResponse(client,"413 Content Too Large","application/json",R"({"ok":false,"error":"body_limit"})");
            closesocket(client);return;
        }
        contentLength=contentLength*10+value;
    }
    std::string body=raw.substr(headerEnd+4,contentLength);
    const auto bodyDeadline=GetTickCount64()+30000;
    while(body.size()<contentLength && GetTickCount64()<bodyDeadline) {
        int n=recv(client,buf,static_cast<int>(std::min(sizeof(buf),contentLength-body.size())),0);
        if(n<=0)break;
        body.append(buf,n);
    }
    if(body.size()!=contentLength || GetTickCount64()>=bodyDeadline) {
        SendHttpResponse(client,"400 Bad Request","application/json",R"({"ok":false,"error":"incomplete_request"})");
        closesocket(client);return;
    }
    if(scopedRoute && !ProfileSessionValid(profile)){
        SendHttpResponse(client,"409 Conflict","application/json",R"({"ok":false,"error":"profile_changed"})");
        closesocket(client);return;
    }
    if(method=="GET"&&path=="/oauth/site/callback") {
        SendHttpResponse(client,"200 OK","text/html; charset=utf-8",SITE_CALLBACK_HTML);
    } else if(method=="GET"&&path=="/oauth/site/callback.js") {
        SendHttpResponse(client,"200 OK","application/javascript; charset=utf-8",SITE_CALLBACK_JS);
    } else if(path.rfind("/api/auth/site/",0)==0) {
        const auto action=path.substr(15);
        const bool allowed=action=="status"?method=="GET":method=="POST";
        if(!allowed)SendHttpResponse(client,"405 Method Not Allowed","application/json","{}");
        else SendHttpResponse(client,"200 OK","application/json; charset=utf-8",
            SiteEndpoint(action,body,query).dump(-1,' ',false,nlohmann::json::error_handler_t::replace));
    } else if(method=="GET"&&(path=="/"||path=="/index.html"||path.rfind("/projects/",0)==0||path.rfind("/chats/",0)==0)) {
        SendHttpResponse(client, "200 OK", "text/html; charset=utf-8", g_embeddedHtml);
    } else if (method == "GET" && path.rfind("/assets/",0)==0) {
        int id=0; const char* type="application/javascript; charset=utf-8";
        if(path=="/assets/tailwind.css"){id=IDR_TAILWIND;type="text/css; charset=utf-8";}
        else if(path=="/assets/fflate.js")id=IDR_FFLATE;
        else if(path=="/assets/file-support.js")id=IDR_FILE_SUPPORT;
        else if(path=="/assets/pdf.min.mjs")id=IDR_PDF;
        else if(path=="/assets/pdf.worker.min.mjs")id=IDR_PDF_WORKER;
        else if(path=="/assets/desktop-features.js")id=IDR_DESKTOP_FEATURES;
        else if(path=="/assets/plugin-catalog.js")id=IDR_PLUGIN_CATALOG;
        else if(path=="/assets/workbench.js")id=IDR_WORKBENCH;
        else if(path=="/assets/obsidian.js")id=IDR_OBSIDIAN;
        else if(path=="/assets/xterm.js")id=IDR_XTERM;
        else if(path=="/assets/xterm-fit.js")id=IDR_XTERM_FIT;
        else if(path=="/assets/xterm.css"){id=IDR_XTERM_CSS;type="text/css; charset=utf-8";}
        else if(path=="/assets/splash.html"){id=IDR_SPLASH;type="text/html; charset=utf-8";}
        else if(path=="/assets/obsidian-prism.html"){id=IDR_PRISM;type="text/html; charset=utf-8";}
        else if(path=="/assets/ultracode.html"){id=IDR_ULTRACODE;type="text/html; charset=utf-8";}
        SendHttpResponse(client,id?"200 OK":"404 Not Found",type,id?EmbeddedAsset(id):"");
    } else if (path.rfind("/api/subscriptions/",0)==0 && (method=="GET"||method=="POST")) {
        auto action=path.substr(std::string("/api/subscriptions/").size());
        if(method=="GET" && action!="status" && action!="models") SendHttpResponse(client,"405 Method Not Allowed","application/json","{\"ok\":false}");
        else SendHttpResponse(client,"200 OK","application/json; charset=utf-8",SubEndpoint(action,body,query).dump(-1,' ',false,nlohmann::json::error_handler_t::replace));
    } else if(method=="POST"&&path=="/api/ollama/start"){
        SendHttpResponse(client,"200 OK","application/json",OllamaStart(body).dump());
    } else if(path.rfind("/api/runtime/",0)==0 && (method=="GET"||method=="POST")){
        auto action=path.substr(std::string("/api/runtime/").size());
        if(method=="GET"&&action!="poll"&&action!="status")SendHttpResponse(client,"405 Method Not Allowed","application/json","{}");
        else SendHttpResponse(client,"200 OK","application/json",RuntimeEndpoint(action,body,query).dump(-1,' ',false,nlohmann::json::error_handler_t::replace));
    } else if (method == "POST" && path == "/api/entity/open") {
        try {
            auto args=nlohmann::json::parse(body);auto folder=Utf8ToWide(args.value("path",""));
            if(folder.empty()||!fs::is_directory(folder))throw std::runtime_error("Рабочая папка не выбрана или не существует.");
            auto target=args.value("target","explorer");HINSTANCE opened=nullptr;
            if(target=="explorer")opened=ShellExecuteW(nullptr,L"open",folder.c_str(),nullptr,nullptr,SW_SHOWNORMAL);
            else if(target=="ide") {auto uri=L"vscode://file/"+folder;opened=ShellExecuteW(nullptr,L"open",uri.c_str(),nullptr,nullptr,SW_SHOWNORMAL);}
            else throw std::runtime_error("Unknown open target");
            if(reinterpret_cast<INT_PTR>(opened)<=32)throw std::runtime_error("Не удалось открыть приложение. Проверьте установку IDE.");
            SendHttpResponse(client,"200 OK","application/json","{\"ok\":true}");
        }catch(const std::exception& e){SendHttpResponse(client,"200 OK","application/json",nlohmann::json({{"ok",false},{"error",e.what()}}).dump());}
    } else if (method=="POST" && path=="/api/desktop/local-action/drives") {
        // Discovery only, after the normal desktop capability and current-profile checks.
        // Never open a volume or request a label, path, serial number or grant here.
        nlohmann::json result={{"ok",false},{"error","invalid_request"}};
        if(query.empty() && body.size()<=64 && nlohmann::json::parse(body,nullptr,false)==nlohmann::json::object()){
            const DWORD mask=GetLogicalDrives();
            auto drives=nlohmann::json::array();
            for(unsigned i=0;i<26;++i){
                if(!(mask&(DWORD(1)<<i)))continue;
                const wchar_t root[]={wchar_t(L'A'+i),L':',L'\\',0};
                if(GetDriveTypeW(root)==DRIVE_FIXED)drives.push_back(std::string(1,char('A'+i))+":");
            }
            result={{"ok",mask!=0},{"drives",drives}};
        }
        SendHttpResponse(client,"200 OK","application/json; charset=utf-8",result.dump());
    } else if (method=="POST" && (path=="/api/desktop/local-action/prepare" || path=="/api/desktop/local-action/decide" || path=="/api/desktop/local-action/routine")) {
        auto result=LocalAction::Error("invalid_request");
        try {result=LocalAction::Request(profile,path=="/api/desktop/local-action/prepare",body,path=="/api/desktop/local-action/routine");} catch(...) {}
        SendHttpResponse(client,"200 OK","application/json; charset=utf-8",result.dump());
    } else if (method=="POST" && path=="/api/desktop/confirm-app") {
        std::string status="unavailable";
        try {status=ConfirmDesktopApp(profile,g_mainHwnd,body);} catch(...) {}
        SendHttpResponse(client,"200 OK","application/json",nlohmann::json{{"status",status}}.dump());
    } else if (method == "GET" && path == "/api/agents/status") {
        SendHttpResponse(client,"200 OK","application/json",R"({"ok":true,"opencode":{"disabled":true,"running":false}})");
    } else if (method == "GET" && (path == "/api/opencode/status" || path == "/api/antigravity/status")) {
        SendHttpResponse(client,"200 OK","application/json",R"({"ok":true,"disabled":true,"running":false})");
    } else if (method == "GET" && path == "/api/plugins/status") {
        SendHttpResponse(client,"200 OK","application/json",R"({"ok":true,"disabled":true,"plugins":[]})");
    } else if (path.rfind("/api/opencode/",0)==0 || path.rfind("/api/antigravity/",0)==0 ||
               path.rfind("/api/plugins/",0)==0 || path=="/api/agents/install-opencode") {
        SendHttpResponse(client,"403 Forbidden","application/json",R"({"ok":false,"error":"legacy_bridge_disabled"})");
    } else if(path.rfind("/api/obsidian/",0)==0&&(method=="GET"||method=="POST")){
        const auto action=path.substr(std::string("/api/obsidian/").size());if(method=="GET"&&action!="status")SendHttpResponse(client,"405 Method Not Allowed","application/json","{\"ok\":false}");
        else SendHttpResponse(client,"200 OK","application/json; charset=utf-8",ObsidianEndpoint(action,body,query).dump(-1,' ',false,nlohmann::json::error_handler_t::replace));
    } else if (method == "POST" && (path == "/api/chat-images/read" || path == "/api/chat-images/store")) {
        const auto image=requestHeader("x-dictator-image")=="1" && requestHeader("x-dictator-profile")==profile.Version()
            ? (path=="/api/chat-images/store" ? StoreChatImage(body) : ReadChatImage(body))
            : ImageFailure("403 Forbidden","permission");
        SendHttpResponse(client,image.status,image.type,image.body);
    } else if (method == "GET" && path == "/api/ws/info") {
        SendHttpResponse(client,"200 OK","application/json; charset=utf-8",WorkspaceInfo(QueryParam(query,"root")).dump());
    } else if (method == "POST" && path == "/api/ws/pick") {
        SendHttpResponse(client,"200 OK","application/json; charset=utf-8",PickWorkspace(QueryParam(query,"remember")!="0").dump());
    } else if (githubProject) {
        SendHttpResponse(client,"200 OK","application/json; charset=utf-8",
            GitHubProjectEndpoint(path=="/api/project/github/pick"?"pick":"open",body).dump());
    } else if (method == "POST" && path == "/api/ws/tool") {
        SendHttpResponse(client,"200 OK","application/json; charset=utf-8",WorkspaceTool(body).dump(-1,' ',false,nlohmann::json::error_handler_t::replace));
    } else if ((method=="GET"&&path=="/api/update/check")||(method=="POST"&&path=="/api/update/install")) {
        SendHttpResponse(client,"200 OK","application/json",Updates::Endpoint(method=="POST",body).dump());
    } else if (method == "GET" && path == "/api/info") {
        std::string info = "{\"isDesktop\":true,\"engine\":\"C++ Win32 + WebView2\",\"version\":\"" DICTATOR_VERSION "\",\"storagePath\":\"" + JsonEscape(WideToUtf8(profile.Directory())) + "\""
            ",\"legacyBridgesDisabled\":true}";
        SendHttpResponse(client, "200 OK", "application/json; charset=utf-8", info);
    } else if (method == "GET" && path == "/api/state") {
        const auto state = ReadDesktopProfileState(profile);
        if (state.empty()) {
            SendHttpResponse(client,"409 Conflict","application/json","{\"ok\":false,\"error\":\"profile_unavailable\"}");
        } else {
            const auto response = nlohmann::json{{"ok",true},{"profileVersion",profile.Version()},
                {"data",nlohmann::json::parse(state)},{"legacyPreserved",FileExistsW(g_statePath)}};
            SendHttpResponse(client,"200 OK","application/json; charset=utf-8",response.dump());
        }
    } else if (method == "POST" && path == "/api/state") {
        const auto version = requestHeader("x-dictator-profile");
        const bool ok = version == profile.Version() && WriteDesktopProfileState(profile,body);
        SendHttpResponse(client, ok ? "200 OK" : "409 Conflict", "application/json; charset=utf-8",
                         ok ? "{\"ok\":true}" : "{\"ok\":false,\"error\":\"profile_changed_or_unavailable\"}");
    } else if (method == "POST" && path == "/api/proxy") {
        std::string url = ExtractJsonString(body, "url");
        std::string mth = ExtractJsonString(body, "method");
        std::string hdrs = ExtractJsonString(body, "headersText");
        std::string bdy = ExtractJsonString(body, "bodyText");
        std::string prx = ExtractJsonString(body, "proxyUrl");
        int timeout = 120000;
        bool followRedirects=true;
        try {
            auto request=nlohmann::json::parse(body);
            timeout=std::clamp(request.value("timeoutMs",120000),1000,300000);
            followRedirects=request.value("followRedirects",true);
        } catch(...) {}
        std::string res = ProxyHttpRequest(url, mth, hdrs, bdy, prx, timeout, followRedirects, true);
        SendHttpResponse(client, "200 OK", "application/json; charset=utf-8", res);
    } else if (method == "POST" && path == "/api/transcribe") {
        // Локальный прокси для Cloudflare Whisper: браузерный CORS этот API
        // не разрешает, поэтому аудио уходит на Cloudflare через WinHTTP.
        std::string account = ExtractJsonString(body, "account");
        std::string token = ExtractJsonString(body, "token");
        std::string language = ExtractJsonString(body, "language");
        std::string audioB64 = ExtractJsonString(body, "audioBase64");
        bool bad = account.empty() || token.empty() || audioB64.empty()
            || account.find_first_of("\r\n") != std::string::npos
            || token.find_first_of("\r\n") != std::string::npos;
        if (!bad) {
            for (char ch : account) {
                if (!std::isxdigit((unsigned char)ch)) { bad = true; break; }
            }
        }
        std::string lang;
        for (char ch : language) {
            if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '-') lang += (char)std::tolower((unsigned char)ch);
        }
        if (lang.empty() || lang.size() > 8) lang = "ru";
        std::string audio = Base64Decode(audioB64);
        if (bad || audio.empty()) {
            SendHttpResponse(client, "200 OK", "application/json; charset=utf-8",
                             "{\"status\":0,\"error\":\"Invalid transcription request\"}");
        } else {
            std::string url = "https://api.cloudflare.com/client/v4/accounts/" + account +
                "/ai/run/@cf/openai/whisper-large-v3-turbo?language=" + lang +
                "&task=transcribe&vad_filter=true";
            std::string hdrs = "Authorization: Bearer " + token + "\r\nContent-Type: audio/wav\r\n";
            std::string res = ProxyHttpRequest(url, "POST", hdrs, audio, "", 90000);
            SendHttpResponse(client, "200 OK", "application/json; charset=utf-8", res);
        }
    } else if (method == "GET" && path == "/api/plugins/status") {
        SendHttpResponse(client, "200 OK", "application/json; charset=utf-8", PluginStatusJson());
    } else if (method == "POST" && path == "/api/plugins/install") {
        std::string spec = ExtractJsonString(body, "spec");
        std::string res = InstallPluginJson(spec, false);
        SendHttpResponse(client, "200 OK", "application/json; charset=utf-8", res);
    } else if (method == "POST" && path == "/api/plugins/uninstall") {
        std::string spec = ExtractJsonString(body, "spec");
        std::string res = InstallPluginJson(spec, true);
        SendHttpResponse(client, "200 OK", "application/json; charset=utf-8", res);
    } else if (method == "POST" && path == "/api/openrouter-key") {
        std::string sec = ExtractJsonString(body, "secret");
        std::string res = QueryOpenRouterKey(sec);
        SendHttpResponse(client, "200 OK", "application/json; charset=utf-8", res);
    } else if (method == "POST" && path == "/api/save-zip") {
        std::string fn = ExtractJsonString(body, "filename");
        std::string b64 = ExtractJsonString(body, "base64");
        std::string res = HandleSaveBinaryDialog(fn, b64);
        SendHttpResponse(client, "200 OK", "application/json; charset=utf-8", res);
    } else if (method == "POST" && path == "/api/export") {
        std::string fn = ExtractJsonString(body, "filename");
        std::string cnt = ExtractJsonString(body, "content");
        std::string res = HandleExportDialog(fn, cnt);
        SendHttpResponse(client, "200 OK", "application/json; charset=utf-8", res);
    } else if (method == "POST" && path == "/api/window") {
        // Кнопки собственного заголовка из web-интерфейса.
        std::string action = ExtractJsonString(body, "action");
        bool ok = g_mainHwnd != nullptr;
        if (ok) {
            if (action == "minimize") ShowWindow(g_mainHwnd, SW_MINIMIZE);
            else if (action == "maximize") ShowWindow(g_mainHwnd, IsZoomed(g_mainHwnd) ? SW_RESTORE : SW_MAXIMIZE);
            else if (action == "close") PostMessageW(g_mainHwnd, WM_CLOSE, 0, 0);
            else if (action == "drag") PostMessageW(g_mainHwnd, WM_APP_DRAG_WINDOW, 0, 0);
            else if (action == "notopmost") {
                SetWindowPos(g_mainHwnd, HWND_NOTOPMOST, 0, 0, 0, 0,
                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            }
        }
        std::string res = std::string("{\"ok\":") + (ok ? "true" : "false") +
            ",\"maximized\":" + ((ok && IsZoomed(g_mainHwnd)) ? "true" : "false") + "}";
        SendHttpResponse(client, "200 OK", "application/json; charset=utf-8", res);
    } else if (method == "GET" && path == "/api/window/state") {
        bool maximized = g_mainHwnd && IsZoomed(g_mainHwnd);
        SendHttpResponse(client, "200 OK", "application/json; charset=utf-8",
                         std::string("{\"ok\":true,\"maximized\":") + (maximized ? "true" : "false") + "}");
    } else if (method == "POST" && path == "/api/open-folder") {
        std::error_code ec;
        fs::create_directories(profile.Directory(),ec);
        if(!ec) ShellExecuteW(nullptr,L"open",profile.Directory().c_str(),nullptr,nullptr,SW_SHOWNORMAL);
        SendHttpResponse(client,ec?"500 Internal Server Error":"200 OK","application/json",ec?R"({"ok":false})":R"({"ok":true})");
    } else if (method == "GET" && path == "/api/opencode/status") {
        SendHttpResponse(client, "200 OK", "application/json; charset=utf-8", OpenCodeStatusJson());
    } else if (method == "POST" && path == "/api/opencode/start") {
        StartOpenCodeAsync();
        SendHttpResponse(client, "200 OK", "application/json; charset=utf-8", OpenCodeStatusJson());
    } else if (method == "POST" && path == "/api/opencode/stop") {
        RunPowerShellScript(g_openCodeDir + L"\\stop-opencode.ps1", true, 15000);
        SendHttpResponse(client, "200 OK", "application/json; charset=utf-8", OpenCodeStatusJson());
    } else if (method == "POST" && path == "/api/opencode/restart") {
        RunPowerShellScript(g_openCodeDir + L"\\stop-opencode.ps1", true, 15000);
        g_openCodeWeStarted = false;
        StartOpenCodeAsync();
        SendHttpResponse(client, "200 OK", "application/json; charset=utf-8", OpenCodeStatusJson());
    } else if (method == "POST" && path == "/api/opencode/open-folder") {
        if (!g_openCodeDir.empty()) ShellExecuteW(nullptr, L"open", g_openCodeDir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        SendHttpResponse(client, "200 OK", "application/json; charset=utf-8", "{\"ok\":true}");
    } else if (method == "POST" && path == "/api/antigravity/login") {
        SendHttpResponse(client,"200 OK","application/json",SubCliLogin("gemini").dump());
    } else if (method == "GET" && path == "/api/antigravity/status") {
        SendHttpResponse(client, "200 OK", "application/json; charset=utf-8", AntigravityStatusJson());
    } else if (method == "POST" && path == "/api/antigravity/start") {
        StartAntigravityAsync();
        SendHttpResponse(client, "200 OK", "application/json; charset=utf-8", AntigravityStatusJson());
    } else if (method == "POST" && path == "/api/antigravity/stop") {
        RunPowerShellScript(g_antigravityDir + L"\\stop-antigravity.ps1", true, 15000);
        SendHttpResponse(client, "200 OK", "application/json; charset=utf-8", AntigravityStatusJson());
    } else if (method == "POST" && path == "/api/antigravity/restart") {
        RunPowerShellScript(g_antigravityDir + L"\\stop-antigravity.ps1", true, 15000);
        g_antigravityWeStarted = false;
        StartAntigravityAsync();
        SendHttpResponse(client, "200 OK", "application/json; charset=utf-8", AntigravityStatusJson());
    } else if (method == "POST" && path == "/api/antigravity/open-folder") {
        if (!g_antigravityDir.empty()) ShellExecuteW(nullptr, L"open", g_antigravityDir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        SendHttpResponse(client, "200 OK", "application/json; charset=utf-8", "{\"ok\":true}");
    } else {
        SendHttpResponse(client, "404 Not Found", "text/plain; charset=utf-8", "Not Found");
    }

    closesocket(client);
}

static void HttpServerThread(SOCKET listenSock) {
    while (g_running) {
        fd_set fds;
        FD_ZERO(&fds);
        FD_SET(listenSock, &fds);
        timeval tv{ 0, 200000 };
        int sel = select(0, &fds, nullptr, nullptr, &tv);
        if (sel > 0 && FD_ISSET(listenSock, &fds)) {
            SOCKET client = accept(listenSock, nullptr, nullptr);
            if (client != INVALID_SOCKET) {
                std::thread(HandleClientSocket, client).detach();
            }
        }
    }
    closesocket(listenSock);
}

static bool StartLocalHttpServer() {
    g_desktopCapability = DesktopCapability();
    if (g_desktopCapability.empty()) return false;
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return false;

    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return false;

    sockaddr_in addr = { 0 };
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;

    if (bind(s, (sockaddr*)&addr, sizeof(addr)) == SOCKET_ERROR) {
        closesocket(s);
        return false;
    }
    int addrLen = sizeof(addr);
    getsockname(s, (sockaddr*)&addr, &addrLen);
    g_serverPort = ntohs(addr.sin_port);

    if (listen(s, SOMAXCONN) == SOCKET_ERROR) {
        closesocket(s);
        return false;
    }

    std::thread(HttpServerThread, s).detach();
    return true;
}

typedef HRESULT(STDAPICALLTYPE* CreateWV2EnvFunc)(
    PCWSTR browserExecutableFolder,
    PCWSTR userDataFolder,
    ICoreWebView2EnvironmentOptions* environmentOptions,
    ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler* environmentCreatedHandler);

#include "browser_support.h"

static const UINT WM_APP_ATTACH_NATIVE = WM_APP + 10;
struct DroppedPayload {
    DesktopProfileScope profile;
    std::string nameUtf8;
    std::string contentUtf8;
    nlohmann::json image=nullptr;
    std::string notice;
};

static bool CanDeliverDroppedPayload(const DroppedPayload& payload) {
    return ProfileSessionValid(payload.profile);
}

static void QueueDroppedPayload(DroppedPayload payload) {
    const auto target = g_mainHwnd;
    if (!target || !CanDeliverDroppedPayload(payload)) return;
    auto queued = std::make_unique<DroppedPayload>(std::move(payload));
    if (PostMessageW(target,WM_APP_ATTACH_NATIVE,0,reinterpret_cast<LPARAM>(queued.get())))
        queued.release();
}

static std::wstring DecodeFileUriToPath(const std::wstring& uri) {
    if (uri.rfind(L"file:///", 0) != 0) return L"";
    std::string rawUtf8 = WideToUtf8(uri.substr(8));
    std::string dec;
    dec.reserve(rawUtf8.size());
    for (size_t i = 0; i < rawUtf8.size(); i++) {
        if (rawUtf8[i] == '%' && i + 2 < rawUtf8.size() &&
            std::isxdigit((unsigned char)rawUtf8[i + 1]) &&
            std::isxdigit((unsigned char)rawUtf8[i + 2])) {
            unsigned int val = std::strtoul(rawUtf8.substr(i + 1, 2).c_str(), nullptr, 16);
            dec.push_back((char)val);
            i += 2;
        } else if (rawUtf8[i] == '/') {
            dec.push_back('\\');
        } else {
            dec.push_back(rawUtf8[i]);
        }
    }
    return Utf8ToWide(dec);
}

static bool IsDroppedTextExt(const fs::path& p) {
    std::string ext = p.extension().string();
    for (char& c : ext) c = (char)std::tolower((unsigned char)c);
    const char* ok[] = {
        ".txt", ".md", ".json", ".js", ".ts", ".tsx", ".jsx", ".py", ".cpp", ".c", ".h", ".hpp",
        ".cs", ".rs", ".go", ".java", ".html", ".css", ".yaml", ".yml", ".xml", ".sql", ".ps1",
        ".bat", ".sh", ".log", ".csv", ".rc", ".ini", ".toml", ".jsonc"
    };
    for (const char* e : ok) if (ext == e) return true;
    return false;
}

static void ProcessDroppedPathAsync(std::wstring fullPath) {
    const auto profile = CurrentDesktopProfile();
    if (!ProfileSessionValid(profile)) return;
    std::thread([fullPath=std::move(fullPath),profile]() {
        const DesktopProfileBinding bound(profile);
        if (!ProfileSessionValid(profile)) return;
        std::error_code ec;
        fs::path p(fullPath);
        if (fullPath.find(L'\0')!=std::wstring::npos || !ChatImageLocalPath(p) ||
            !fs::is_regular_file(p,ec)) return;

        std::string fnameUtf8 = WideToUtf8(p.filename().wstring());
        std::string ext = p.extension().string();
        for (char& c : ext) c = (char)std::tolower((unsigned char)c);

        if (ext==".png" || ext==".jpg" || ext==".jpeg" || ext==".webp" || ext==".gif") {
            const auto read=ReadChatImage(nlohmann::json{{"path",WideToUtf8(fullPath)},{"approved",true}}.dump());
            if (!ProfileSessionValid(profile)) return;
            const bool ok=std::strcmp(read.status,"200 OK")==0;
            const auto saved=ok?StoreChatImage(read.body):read;
            QueueDroppedPayload({profile,std::move(fnameUtf8),"",nlohmann::json::parse(saved.body,nullptr,false)});
            return;
        }

        // File-picker and DOM drop ingest ZIPs without a filesystem extraction.
        // Navigation fallback deliberately cannot launch external archive tools.
        if (!IsDroppedTextExt(p)) {
            QueueDroppedPayload({profile,std::move(fnameUtf8),"",nullptr,"use-picker"});
            return;
        }
        constexpr size_t limit = 60000;
        std::ifstream input(p,std::ios::binary);
        if (!input.is_open()) return;
        std::string outContent(limit,'\0');
        input.read(outContent.data(),static_cast<std::streamsize>(limit));
        outContent.resize(static_cast<size_t>(input.gcount()));
        if (outContent.find('\0')!=std::string::npos) {
            QueueDroppedPayload({profile,std::move(fnameUtf8),"",nullptr,"use-picker"});
            return;
        }
        QueueDroppedPayload({profile,std::move(fnameUtf8),std::move(outContent)});
    }).detach();
}

class NavStartingHandler : public ICoreWebView2NavigationStartingEventHandler {
    std::atomic<ULONG> m_ref{ 1 };
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ICoreWebView2NavigationStartingEventHandler)) {
            *ppv = static_cast<ICoreWebView2NavigationStartingEventHandler*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++m_ref; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --m_ref;
        if (r == 0) delete this;
        return r;
    }
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) override {
        LPWSTR uri = nullptr;
        if (args && SUCCEEDED(args->get_Uri(&uri)) && uri) {
            std::wstring wUri(uri);
            CoTaskMemFree(uri);
            std::wstring allowed = L"http://127.0.0.1:" + std::to_wstring(g_serverPort) + L"/";
            if (wUri.rfind(allowed, 0) != 0) {
                args->put_Cancel(TRUE);
                BOOL userInitiated = FALSE;
                if (wUri.rfind(L"file:///", 0) == 0 &&
                    SUCCEEDED(args->get_IsUserInitiated(&userInitiated)) && userInitiated) {
                    std::wstring localPath = DecodeFileUriToPath(wUri);
                    if (!localPath.empty()) ProcessDroppedPathAsync(localPath);
                }
            }
        }
        return S_OK;
    }
};

class PermissionRequestedHandler : public ICoreWebView2PermissionRequestedEventHandler {
    std::atomic<ULONG> m_ref{ 1 };
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ICoreWebView2PermissionRequestedEventHandler)) {
            *ppv = static_cast<ICoreWebView2PermissionRequestedEventHandler*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++m_ref; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --m_ref;
        if (r == 0) delete this;
        return r;
    }
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2*, ICoreWebView2PermissionRequestedEventArgs* args) override {
        if (!args) return S_OK;
        COREWEBVIEW2_PERMISSION_KIND kind = COREWEBVIEW2_PERMISSION_KIND_UNKNOWN_PERMISSION;
        args->get_PermissionKind(&kind);
        const bool allowed =
            kind == COREWEBVIEW2_PERMISSION_KIND_MICROPHONE ||
            kind == COREWEBVIEW2_PERMISSION_KIND_CLIPBOARD_READ ||
            kind == COREWEBVIEW2_PERMISSION_KIND_AUTOPLAY ||
            kind == COREWEBVIEW2_PERMISSION_KIND_LOCAL_FONTS;
        args->put_State(allowed ? COREWEBVIEW2_PERMISSION_STATE_ALLOW : COREWEBVIEW2_PERMISSION_STATE_DENY);
        // Handled=TRUE полностью убирает браузерный диалог Edge/Windows.
        ICoreWebView2PermissionRequestedEventArgs2* args2 = nullptr;
        if (SUCCEEDED(args->QueryInterface(IID_PPV_ARGS(&args2))) && args2) {
            args2->put_Handled(TRUE);
            args2->Release();
        }
        return S_OK;
    }
};

class NewWindowRequestedHandler : public ICoreWebView2NewWindowRequestedEventHandler {
    std::atomic<ULONG> m_ref{ 1 };
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ICoreWebView2NewWindowRequestedEventHandler)) {
            *ppv = static_cast<ICoreWebView2NewWindowRequestedEventHandler*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++m_ref; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --m_ref;
        if (r == 0) delete this;
        return r;
    }
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* args) override {
        if (!args) return S_OK;
        LPWSTR uri = nullptr;
        if (SUCCEEDED(args->get_Uri(&uri)) && uri) {
            std::wstring wUri(uri);
            CoTaskMemFree(uri);
            // Keep the entire OAuth URI (including PKCE state and fragment) intact.
            // Windows resolves the default HTTP(S) handler. Never shell-launch another scheme.
            if (BrowserAllowedUrl(WideToUtf8(wUri)) &&
                (wUri.rfind(L"https://",0)==0 || wUri.rfind(L"http://",0)==0)) {
                if (reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr,L"open",wUri.c_str(),nullptr,nullptr,SW_SHOWNORMAL))<=32)
                    MessageBoxW(g_mainHwnd,ShellMessage(L"Не удалось открыть браузер по умолчанию.",L"Could not open the default browser."),APP_TITLE,MB_ICONWARNING);
            }
        }
        args->put_Handled(TRUE);
        return S_OK;
    }
};

static std::wstring SanitizeUserAgent(std::wstring ua) {
    for (const wchar_t* token : { L" Edg/", L" EdgA/", L" EdgiOS/", L" EdgAndroid/" }) {
        size_t p = ua.find(token);
        if (p != std::wstring::npos) {
            size_t e = ua.find(L' ', p + 1);
            ua.erase(p, (e == std::wstring::npos ? ua.size() : e) - p);
        }
    }
    return ua;
}


// Keep the last nonzero surface while minimized. WebView2 doesn't receive
// the parent window's minimize/restore messages.
static void SyncMainView(bool repaint = false) {
    if (!g_webviewController) return;
    RECT bounds{};
    if (IsIconic(g_mainHwnd) || !GetClientRect(g_mainHwnd, &bounds) || bounds.right <= 0 || bounds.bottom <= 0) {
        g_webviewController->put_IsVisible(FALSE);
        return;
    }
    if (repaint) {
        if(g_webview){
            Microsoft::WRL::ComPtr<ICoreWebView2_3> current;
            BOOL suspended=FALSE;
            if(SUCCEEDED(g_webview->QueryInterface(IID_PPV_ARGS(&current)))&&
               SUCCEEDED(current->get_IsSuspended(&suspended))&&suspended)current->Resume();
        }
        // A visibility toggle alone may leave the old compositor surface in
        // place. Force a new nonzero layout without recreating the document.
        g_webviewController->put_IsVisible(FALSE);
        if(bounds.right>1){
            RECT nudge=bounds;--nudge.right;
            g_webviewController->put_Bounds(nudge);
        }
    }
    g_webviewController->put_Bounds(bounds);
    g_webviewController->put_IsVisible(TRUE);
    if (repaint) {
        g_webviewController->NotifyParentWindowPositionChanged();
        RedrawWindow(g_mainHwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
    }
}

static void CancelViewProbe() {
    ++g_viewProbe;
    g_probePending = false;
    KillTimer(g_mainHwnd, VIEW_PROBE_TIMER);
}

static void ScheduleViewCheck(bool repaint = false, UINT delay = 750) {
    // WM_ACTIVATE may precede WM_SIZE and foreground ownership. Defer the
    // surface refresh until Windows has finished restoring the client area.
    g_repaintAfterWake |= repaint;
    SetTimer(g_mainHwnd, VIEW_WAKE_TIMER, delay, nullptr);
}

static bool MainViewActive() {
    return g_running && !IsIconic(g_mainHwnd) && GetForegroundWindow()==g_mainHwnd;
}

#include "view_recovery.h"

static void ProbeMainView() {
    if (g_webview && !g_probePending && MainViewActive()) StartViewProbe();
}

static void PauseViewChecks() {
    CancelViewProbe();
    KillTimer(g_mainHwnd, VIEW_WAKE_TIMER);
    g_badFrames=0;g_hungChecks=0;g_capturePending=false;
}

static void WatchMainView() {
    const unsigned generation = ++g_viewGeneration;
    EventRegistrationToken token{};
    auto handler = Callback<ICoreWebView2ProcessFailedEventHandler>(
        [generation](ICoreWebView2*, ICoreWebView2ProcessFailedEventArgs* args)->HRESULT {
            COREWEBVIEW2_PROCESS_FAILED_KIND kind{};
            if (SUCCEEDED(args->get_ProcessFailedKind(&kind)))
                PostMessageW(g_mainHwnd, WM_APP_RECOVER_VIEW, generation, kind);
            return S_OK;
        });
    g_webview->add_ProcessFailed(handler.Get(), &token);
}

class ControllerHandler : public ICoreWebView2CreateCoreWebView2ControllerCompletedHandler {
    std::atomic<ULONG> m_ref{ 1 };
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ICoreWebView2CreateCoreWebView2ControllerCompletedHandler)) {
            *ppv = static_cast<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++m_ref; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --m_ref;
        if (r == 0) delete this;
        return r;
    }
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT result, ICoreWebView2Controller* controller) override {
        if (SUCCEEDED(result) && controller) {
            g_webviewController = controller;
            g_webviewController->AddRef();
            g_webviewController->get_CoreWebView2(&g_webview);
            WatchMainView();
            BrowserInstallBridge();
            std::wstring chromeMajor = L"120";

            ICoreWebView2Settings* settings = nullptr;
            if (SUCCEEDED(g_webview->get_Settings(&settings)) && settings) {
                settings->put_IsStatusBarEnabled(FALSE);
                settings->put_IsZoomControlEnabled(FALSE);
                settings->put_AreDefaultContextMenusEnabled(FALSE);
                settings->put_AreDevToolsEnabled(FALSE);
                settings->put_AreDefaultScriptDialogsEnabled(FALSE);
                settings->put_IsBuiltInErrorPageEnabled(FALSE);

                // Скрываем хвост "Edg/..." из User-Agent — приложение не должно
                // представляться встроенным Edge/WebView2.
                ICoreWebView2Settings2* settings2 = nullptr;
                if (SUCCEEDED(settings->QueryInterface(IID_PPV_ARGS(&settings2))) && settings2) {
                    LPWSTR ua = nullptr;
                    if (SUCCEEDED(settings2->get_UserAgent(&ua)) && ua) {
                        std::wstring sanitized = SanitizeUserAgent(ua);
                        CoTaskMemFree(ua);
                        if (!sanitized.empty()) settings2->put_UserAgent(sanitized.c_str());
                        size_t cp = sanitized.find(L"Chrome/");
                        if (cp != std::wstring::npos) {
                            size_t s = cp + 7, e = s;
                            while (e < sanitized.size() && sanitized[e] >= L'0' && sanitized[e] <= L'9') e++;
                            if (e > s) chromeMajor = sanitized.substr(s, e - s);
                        }
                    }
                    settings2->Release();
                }

                ICoreWebView2Settings3* settings3 = nullptr;
                if (SUCCEEDED(settings->QueryInterface(IID_PPV_ARGS(&settings3))) && settings3) {
                    settings3->put_AreBrowserAcceleratorKeysEnabled(FALSE);
                    settings3->Release();
                }
                ICoreWebView2Settings4* settings4 = nullptr;
                if (SUCCEEDED(settings->QueryInterface(IID_PPV_ARGS(&settings4))) && settings4) {
                    settings4->put_IsPasswordAutosaveEnabled(FALSE);
                    settings4->put_IsGeneralAutofillEnabled(FALSE);
                    settings4->Release();
                }
                ICoreWebView2Settings5* settings5 = nullptr;
                if (SUCCEEDED(settings->QueryInterface(IID_PPV_ARGS(&settings5))) && settings5) {
                    settings5->put_IsPinchZoomEnabled(FALSE);
                    settings5->Release();
                }
                ICoreWebView2Settings6* settings6 = nullptr;
                if (SUCCEEDED(settings->QueryInterface(IID_PPV_ARGS(&settings6))) && settings6) {
                    settings6->put_IsSwipeNavigationEnabled(FALSE);
                    settings6->Release();
                }
                ICoreWebView2Settings8* settings8 = nullptr;
                if (SUCCEEDED(settings->QueryInterface(IID_PPV_ARGS(&settings8))) && settings8) {
                    settings8->put_IsReputationCheckingRequired(FALSE);
                    settings8->Release();
                }
                // Разрешаем CSS app-region: drag — собственный заголовок окна
                // перетаскивается и разворачивается двойным щелчком.
                ICoreWebView2Settings9* settings9 = nullptr;
                if (SUCCEEDED(settings->QueryInterface(IID_PPV_ARGS(&settings9))) && settings9) {
                    settings9->put_IsNonClientRegionSupportEnabled(TRUE);
                    settings9->Release();
                }
                settings->Release();
            }

            // На уровне профиля тоже отключаем автозаполнение и пароли.
            ICoreWebView2_13* webview13 = nullptr;
            if (SUCCEEDED(g_webview->QueryInterface(IID_PPV_ARGS(&webview13))) && webview13) {
                ICoreWebView2Profile* profile = nullptr;
                if (SUCCEEDED(webview13->get_Profile(&profile)) && profile) {
                    ICoreWebView2Profile6* profile6 = nullptr;
                    if (SUCCEEDED(profile->QueryInterface(IID_PPV_ARGS(&profile6))) && profile6) {
                        profile6->put_IsGeneralAutofillEnabled(FALSE);
                        profile6->put_IsPasswordAutosaveEnabled(FALSE);
                        profile6->Release();
                    }
                    // Заранее разрешаем микрофон и чтение буфера для локального origin,
                    // чтобы Web Speech API работал без единого браузерного запроса.
                    ICoreWebView2Profile4* profile4 = nullptr;
                    if (SUCCEEDED(profile->QueryInterface(IID_PPV_ARGS(&profile4))) && profile4) {
                        std::wstring origin = L"http://127.0.0.1:" + std::to_wstring(g_serverPort);
                        profile4->SetPermissionState(COREWEBVIEW2_PERMISSION_KIND_MICROPHONE, origin.c_str(), COREWEBVIEW2_PERMISSION_STATE_ALLOW, nullptr);
                        profile4->SetPermissionState(COREWEBVIEW2_PERMISSION_KIND_CLIPBOARD_READ, origin.c_str(), COREWEBVIEW2_PERMISSION_STATE_ALLOW, nullptr);
                        profile4->Release();
                    }
                    profile->Release();
                }
                webview13->Release();
            }

            EventRegistrationToken permTok{};
            g_webview->add_PermissionRequested(new PermissionRequestedHandler(), &permTok);
            EventRegistrationToken newWinTok{};
            g_webview->add_NewWindowRequested(new NewWindowRequestedHandler(), &newWinTok);

            std::wstring initJs = L"(() => {";
            initJs += L"  const major = '"; initJs += chromeMajor; initJs += L"';";
            initJs += L"  if (location.origin === 'http://127.0.0.1:" + std::to_wstring(g_serverPort) + L"') { Object.defineProperty(window, '__dictatorDesktopProfile', {value: true}); if (window===window.top) return; }";
            initJs +=
                L"  try {"
                L"    const installState = { DISABLED: 'disabled', INSTALLED: 'installed', NOT_INSTALLED: 'not_installed' };"
                L"    const runningState = { CANNOT_RUN: 'cannot_run', READY_TO_RUN: 'ready_to_run', RUNNING: 'running' };"
                L"    const now = () => performance.timeOrigin / 1000;"
                L"    const fakeChrome = {"
                L"      app: { InstallState: installState, RunningState: runningState, isInstalled: false, getDetails: () => null, getIsInstalled: () => false, runningState: () => 'cannot_run' },"
                L"      loadTimes: () => ({ requestTime: now(), startLoadTime: now(), commitLoadTime: now(), finishDocumentLoadTime: now(), finishLoadTime: now(), firstPaintTime: now(), firstPaintAfterLoadTime: 0, navigationType: 'Other', wasFetchedViaSpdy: true, wasNpnNegotiated: true, npnNegotiatedProtocol: 'h2', wasAlternateProtocolAvailable: false, connectionInfo: 'h2' }),"
                L"      csi: () => ({ startE: performance.timeOrigin, onloadT: performance.timeOrigin + performance.now(), pageT: performance.now(), tran: 15 })"
                L"    };"
                L"    Object.defineProperty(window, 'chrome', { value: fakeChrome, configurable: true, writable: true });"
                L"  } catch (e) { try { delete window.chrome.webview; } catch (_) {} }"
                L"  try {"
                L"    const brands = ["
                L"      { brand: 'Chromium', version: major },"
                L"      { brand: 'Google Chrome', version: major },"
                L"      { brand: 'Not.A/Brand', version: '24' }"
                L"    ];"
                L"    const fullVersionList = ["
                L"      { brand: 'Chromium', version: major + '.0.0.0' },"
                L"      { brand: 'Google Chrome', version: major + '.0.0.0' },"
                L"      { brand: 'Not.A/Brand', version: '24.0.0.0' }"
                L"    ];"
                L"    const uaData = {"
                L"      brands: brands,"
                L"      mobile: false,"
                L"      platform: 'Windows',"
                L"      toJSON: () => ({ brands: brands, mobile: false, platform: 'Windows' }),"
                L"      getHighEntropyValues: async () => ({ brands: brands, fullVersionList: fullVersionList, mobile: false, platform: 'Windows', platformVersion: '15.0.0', architecture: 'x86', bitness: '64', model: '', uaFullVersion: major + '.0.0.0', wow64: false })"
                L"    };"
                L"    Object.defineProperty(Navigator.prototype, 'userAgentData', { get: () => uaData, configurable: true });"
                L"  } catch (e) {}"
                L"  try { Object.defineProperty(navigator, 'webdriver', { get: () => undefined, configurable: true }); } catch (e) {}"
                L"})();";
            g_webview->AddScriptToExecuteOnDocumentCreated(initJs.c_str(), nullptr);

            if (!RegisterDesktopApiHeaders(g_webview)) {
                MessageBoxW(g_mainHwnd,ShellMessage(L"Не удалось установить защищённое соединение с приложением.",L"Could not initialize the secure desktop connection."), APP_TITLE, MB_ICONERROR);
                return E_FAIL;
            }
            SyncMainView();

            std::wstring url = L"http://127.0.0.1:" + std::to_wstring(g_serverPort) + L"/";
            EventRegistrationToken navTok{};
            g_webview->add_NavigationStarting(new NavStartingHandler(), &navTok);
            g_webview->Navigate(url.c_str());
            ScheduleViewCheck(false, 15000);
        } else {
            MessageBoxW(g_mainHwnd,ShellMessage(L"Не удалось инициализировать встроенный WebView2.",L"Could not initialize the embedded WebView2 browser."), APP_TITLE, MB_ICONERROR);
        }
        return S_OK;
    }
};

class EnvironmentHandler : public ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler {
    std::atomic<ULONG> m_ref{ 1 };
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler)) {
            *ppv = static_cast<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++m_ref; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --m_ref;
        if (r == 0) delete this;
        return r;
    }
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT result, ICoreWebView2Environment* env) override {
        if (SUCCEEDED(result) && env) {
            if (g_webviewEnvironment) g_webviewEnvironment->Release();
            g_webviewEnvironment = env;
            g_webviewEnvironment->AddRef();
            env->CreateCoreWebView2Controller(g_mainHwnd, new ControllerHandler());
        } else {
            MessageBoxW(g_mainHwnd,ShellMessage(L"Установите Microsoft Edge WebView2 Runtime для работы окна приложения.",L"Install Microsoft Edge WebView2 Runtime to run Dictator."), APP_TITLE, MB_ICONERROR);
        }
        return S_OK;
    }
};

static bool InitWebView2(HWND hwnd) {
    wchar_t exePath[MAX_PATH] = { 0 };
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    std::wstring exeDir(exePath);
    size_t slash = exeDir.find_last_of(L"\\/");
    std::wstring dllPath = (slash != std::wstring::npos) ? (exeDir.substr(0, slash + 1) + L"WebView2Loader.dll") : L"WebView2Loader.dll";

    static HMODULE hLoader = LoadLibraryW(dllPath.c_str());
    // The loader must be installed beside Dictator.exe.
    if (!hLoader) return false;

    auto pCreateEnv = (CreateWV2EnvFunc)GetProcAddress(hLoader, "CreateCoreWebView2EnvironmentWithOptions");
    if (!pCreateEnv) return false;
    g_browserCreateEnvironment=pCreateEnv;
    SetTimer(hwnd,74,5000,nullptr);

    std::wstring wvData = g_dataDir + L"\\WebView2";
    HRESULT hr = pCreateEnv(nullptr, wvData.c_str(), nullptr, new EnvironmentHandler());
    return SUCCEEDED(hr);
}

static void ReleaseMainView() {
    ++g_viewGeneration;
    PauseViewChecks();
    if (g_webviewController) g_webviewController->Close();
    if (g_webview) g_webview->Release();
    if (g_webviewController) g_webviewController->Release();
    if (g_webviewEnvironment) g_webviewEnvironment->Release();
    g_webview = nullptr;
    g_webviewController = nullptr;
    g_webviewEnvironment = nullptr;
}

static void RecoverMainView(COREWEBVIEW2_PROCESS_FAILED_KIND kind) {
    if (!g_webview || !g_running) return;
    switch (kind) {
        case COREWEBVIEW2_PROCESS_FAILED_KIND_GPU_PROCESS_EXITED:
        case COREWEBVIEW2_PROCESS_FAILED_KIND_FRAME_RENDER_PROCESS_EXITED:
            ScheduleViewCheck(true);
            return;
        case COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_UNRESPONSIVE:
            g_checkPaint=true;
            ProbeMainView();
            return;
        case COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED:
            if(!CanRecoverView()){ScheduleViewCheck(true,60000);return;}
            g_checkPaint=true;
            PauseViewChecks();
            if (SUCCEEDED(g_webview->Reload())) {
                ScheduleViewCheck(false, 15000);
                return;
            }
            break;
        case COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED:
            if(!CanRecoverView()){ScheduleViewCheck(true,60000);return;}
            g_checkPaint=true;
            break;
        default: return;
    }
    ReleaseMainView();
    if (!InitWebView2(g_mainHwnd))
        MessageBoxW(g_mainHwnd,ShellMessage(L"Не удалось восстановить интерфейс. Перезапустите Dictator.",L"Could not restore the interface. Restart Dictator."),APP_TITLE,MB_ICONERROR);
}

// Attest the app, not the user. This isolated controller never receives OAuth
// credentials or the local API capability. User authorization stays in the system browser.
struct SiteAttestationRequest {
    std::mutex mutex;
    std::condition_variable changed;
    bool complete=false;
    std::string proof;
};
static std::mutex g_siteAttestationMutex;
static std::weak_ptr<SiteAttestationRequest> g_siteAttestationPending;
static std::shared_ptr<SiteAttestationRequest> g_siteAttestationView;
static Microsoft::WRL::ComPtr<ICoreWebView2Controller> g_siteAttestationController;
static const wchar_t* SITE_ATTEST_URL=L"https://dictator-ai.pages.dev/desktop-login";
#ifdef DICTATOR_ACCOUNT_TEST
static std::function<std::string()> g_siteTestRenewAppCheck;
#endif

static std::string SiteRenewAppCheck() {
#ifdef DICTATOR_ACCOUNT_TEST
    if(g_siteTestRenewAppCheck)return g_siteTestRenewAppCheck();
#endif
    if(!g_mainHwnd)return {};
    const auto request=std::make_shared<SiteAttestationRequest>();
    {
        std::lock_guard<std::mutex> guard(g_siteAttestationMutex);
        g_siteAttestationPending=request;
    }
    if(!PostMessageW(g_mainHwnd,WM_APP_SITE_ATTEST,0,0))return {};
    std::unique_lock<std::mutex> guard(request->mutex);
    request->changed.wait_for(guard,std::chrono::seconds(11),[&]{return request->complete;});
    request->complete=true;
    return std::move(request->proof);
}

static void FinishSiteAttestation(std::shared_ptr<SiteAttestationRequest> request,std::string proof={}) {
    if(!request||request!=g_siteAttestationView)return;
    KillTimer(g_mainHwnd,SITE_ATTEST_TIMER);
    g_siteAttestationView.reset();
    if(g_siteAttestationController)g_siteAttestationController->Close();
    g_siteAttestationController.Reset();
    std::lock_guard<std::mutex> guard(request->mutex);
    if(request->complete)return;
    request->proof=std::move(proof);
    request->complete=true;
    request->changed.notify_one();
}

static bool SiteAttestationSource(LPCWSTR url) {
    return url && wcscmp(url,SITE_ATTEST_URL)==0;
}

static void StartSiteAttestation() {
    using Microsoft::WRL::Callback;
    using Microsoft::WRL::ComPtr;
    std::shared_ptr<SiteAttestationRequest> request;
    {
        std::lock_guard<std::mutex> guard(g_siteAttestationMutex);
        request=g_siteAttestationPending.lock();
        g_siteAttestationPending.reset();
    }
    if(!request)return;
    FinishSiteAttestation(g_siteAttestationView);
    g_siteAttestationView=request;
    if(!g_webviewEnvironment||!SetTimer(g_mainHwnd,SITE_ATTEST_TIMER,10000,nullptr)){
        FinishSiteAttestation(request);
        return;
    }
    auto created=Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
      [request](HRESULT status,ICoreWebView2Controller* controller)->HRESULT{
        if(request!=g_siteAttestationView){if(controller)controller->Close();return S_OK;}
        if(FAILED(status)||!controller){FinishSiteAttestation(request);return S_OK;}
        g_siteAttestationController=controller;
        if(FAILED(controller->put_IsVisible(FALSE))){FinishSiteAttestation(request);return S_OK;}
        ComPtr<ICoreWebView2> view;
        ComPtr<ICoreWebView2Settings> settings;
        if(FAILED(controller->get_CoreWebView2(&view))||!view||FAILED(view->get_Settings(&settings))||!settings){
            FinishSiteAttestation(request);return S_OK;
        }
        settings->put_AreDevToolsEnabled(FALSE);
        settings->put_AreDefaultContextMenusEnabled(FALSE);
        settings->put_AreDefaultScriptDialogsEnabled(FALSE);
        auto nav=Callback<ICoreWebView2NavigationStartingEventHandler>(
            [](ICoreWebView2*,ICoreWebView2NavigationStartingEventArgs* args)->HRESULT{
                LPWSTR uri=nullptr;args->get_Uri(&uri);
                args->put_Cancel(!SiteAttestationSource(uri));CoTaskMemFree(uri);
                return S_OK;
            });
        auto popup=Callback<ICoreWebView2NewWindowRequestedEventHandler>(
            [](ICoreWebView2*,ICoreWebView2NewWindowRequestedEventArgs* args)->HRESULT{
                args->put_Handled(TRUE);return S_OK;
            });
        auto permission=Callback<ICoreWebView2PermissionRequestedEventHandler>(
            [](ICoreWebView2*,ICoreWebView2PermissionRequestedEventArgs* args)->HRESULT{
                args->put_State(COREWEBVIEW2_PERMISSION_STATE_DENY);return S_OK;
            });
        auto message=Callback<ICoreWebView2WebMessageReceivedEventHandler>(
            [request](ICoreWebView2*,ICoreWebView2WebMessageReceivedEventArgs* args)->HRESULT{
                if(request!=g_siteAttestationView)return S_OK;
                LPWSTR source=nullptr;args->get_Source(&source);
                const bool trusted=SiteAttestationSource(source);CoTaskMemFree(source);
                if(!trusted)return S_OK;
                LPWSTR value=nullptr;args->TryGetWebMessageAsString(&value);
                auto proof=value&&wcsnlen(value,8193)<=8192?WideToUtf8(value):std::string{};
                CoTaskMemFree(value);
                if(!SiteAppCheckUsable(proof,NowMs()/1000))proof.clear();
                FinishSiteAttestation(request,std::move(proof));
                return S_OK;
            });
        auto ready=Callback<ICoreWebView2NavigationCompletedEventHandler>(
            [request](ICoreWebView2* sender,ICoreWebView2NavigationCompletedEventArgs* args)->HRESULT{
                if(request!=g_siteAttestationView)return S_OK;
                BOOL success=FALSE;
                LPWSTR source=nullptr;
                args->get_IsSuccess(&success);sender->get_Source(&source);
                const bool trusted=SiteAttestationSource(source);CoTaskMemFree(source);
                if(!success||!trusted){FinishSiteAttestation(request);return S_OK;}
                // Use the official Firebase SDK and reCAPTCHA provider from the
                // same trusted origin; no sign-in, Firebase Auth, or local data.
                const auto script=Utf8ToWide("(async()=>{try{const config={apiKey:'"+
                    SITE_FIREBASE_PUBLIC_KEY+"',projectId:'"+SITE_FIREBASE_PROJECT+"',appId:'"+SITE_FIREBASE_APP_ID+
                    "'};const siteKey=window.DICTATOR_SECURITY.appCheck.siteKey;"+
                    "const app=firebase.initializeApp(config,'dictator-app-attestation');"+
                    "const check=app.appCheck();check.activate(new firebase.appCheck.ReCaptchaEnterpriseProvider(siteKey),false);"+
                    "const {token}=await check.getToken(true);chrome.webview.postMessage(token);"+
                    "}catch{chrome.webview.postMessage('');}})()");
                if(FAILED(sender->ExecuteScript(script.c_str(),nullptr)))FinishSiteAttestation(request);
                return S_OK;
            });
        EventRegistrationToken token{};
        if(FAILED(view->add_NavigationStarting(nav.Get(),&token))||
           FAILED(view->add_NewWindowRequested(popup.Get(),&token))||
           FAILED(view->add_PermissionRequested(permission.Get(),&token))||
           FAILED(view->add_WebMessageReceived(message.Get(),&token))||
           FAILED(view->add_NavigationCompleted(ready.Get(),&token))||
           FAILED(view->Navigate(SITE_ATTEST_URL)))FinishSiteAttestation(request);
        return S_OK;
      });
    if(FAILED(g_webviewEnvironment->CreateCoreWebView2Controller(g_mainHwnd,created.Get())))FinishSiteAttestation(request);
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_APP_SITE_ATTEST:
            StartSiteAttestation();
            return 0;
        case WM_APP_UPDATE_HANDOFF:
            if(Updates::handoff.exchange(false)&&!SetTimer(hwnd,UPDATE_HANDOFF_TIMER,900,nullptr))PostMessageW(hwnd,WM_CLOSE,0,0);
            return 0;
        case WM_APP_UPDATE_PROGRESS:
            Updates::DispatchProgress();
            return 0;
        case WM_APP_PROFILE_CHANGED:
        BrowserEnsureProfile();
        return 0;
        case WM_APP_CHECK_RELOAD:
            CheckViewReload(static_cast<unsigned>(wp),lp!=0);
            return 0;
        case WM_APP_RECOVER_VIEW:
            if (wp == g_viewGeneration) RecoverMainView(static_cast<COREWEBVIEW2_PROCESS_FAILED_KIND>(lp));
            return 0;
        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE) {
                g_lastInactive = GetTickCount64();
                PauseViewChecks();
            } else {
                ScheduleViewCheck(g_lastInactive && GetTickCount64()-g_lastInactive >= 60000);
            }
            break;
        case WM_POWERBROADCAST:
            if (wp == PBT_APMSUSPEND) PauseViewChecks();
            if (wp == PBT_APMRESUMEAUTOMATIC || wp == PBT_APMRESUMESUSPEND) {
                PauseViewChecks();
                SyncMainView(true);
                ScheduleViewCheck(true);
            }
            return TRUE;
        case WM_APP_ATTACH_NATIVE: {
            auto* payload = (DroppedPayload*)lp;
            if (payload) {
                if (g_webview && CanDeliverDroppedPayload(*payload)) {
                    const auto args=nlohmann::json::array({payload->nameUtf8,payload->contentUtf8,payload->image,payload->profile.Version(),payload->notice});
                    const std::string js="window.dictatorAttachNative?.(..."+args.dump(-1,' ',true,nlohmann::json::error_handler_t::replace)+");";
                    std::wstring wJs = Utf8ToWide(js);
                    g_webview->ExecuteScript(wJs.c_str(), nullptr);
                }
                delete payload;
            }
            return 0;
        }
        case WM_SYSCOMMAND:
            if ((wp & 0xFFF0) == SC_KEYMENU) return 0;
            break;
        case WM_APP_DRAG_WINDOW: {
            // Перетаскивание окна из iframe Obsidian Prism. Системный
            // move-loop из iframe не стартует, поэтому ведём окно вручную:
            // запоминаем точку старта и запускаем таймер, который двигает
            // окно за курсором, пока нажата левая кнопка мыши.
            if (!(GetAsyncKeyState(VK_LBUTTON) & 0x8000)) return 0;
            POINT pt;
            if (!GetCursorPos(&pt)) return 0;
            if (IsZoomed(hwnd)) ShowWindow(hwnd, SW_RESTORE);
            RECT wr;
            if (!GetWindowRect(hwnd, &wr)) return 0;
            g_windowDragStartPoint = pt;
            g_windowDragStartRect = wr;
            g_windowDragging = true;
            SetTimer(hwnd, 1, 10, nullptr);
            return 0;
        }
        case WM_TIMER:
            if(wp==SITE_ATTEST_TIMER){FinishSiteAttestation(g_siteAttestationView);return 0;}
            if(wp==UPDATE_HANDOFF_TIMER){KillTimer(hwnd,UPDATE_HANDOFF_TIMER);PostMessageW(hwnd,WM_CLOSE,0,0);return 0;}
            if (wp == 74) {
                if(!ProfileSessionValid(CurrentDesktopProfile())&&g_webview){
                    SetDesktopProfileUid("");
                    g_webview->Navigate((L"http://127.0.0.1:"+std::to_wstring(g_serverPort)+L"/").c_str());
                }
                return 0;
            }
            if (wp == VIEW_WAKE_TIMER) {
                KillTimer(hwnd, VIEW_WAKE_TIMER);
                if (MainViewActive() && g_webview) {
                    if (g_repaintAfterWake) {g_checkPaint=true;SyncMainView(true);}
                    g_repaintAfterWake = false;
                    ProbeMainView();
                }
                return 0;
            }
            if (wp == VIEW_PROBE_TIMER && g_probePending) {
                if (GetTickCount64() < g_probeDeadline) return 0; // stale queued timer
                ViewProbeTimeout();
                return 0;
            }
            if (wp == 1 && g_windowDragging) {
                if (!(GetAsyncKeyState(VK_LBUTTON) & 0x8000)) {
                    g_windowDragging = false;
                    KillTimer(hwnd, 1);
                    return 0;
                }
                POINT pt;
                if (!GetCursorPos(&pt)) return 0;
                int dx = pt.x - g_windowDragStartPoint.x;
                int dy = pt.y - g_windowDragStartPoint.y;
                SetWindowPos(hwnd, nullptr,
                    g_windowDragStartRect.left + dx,
                    g_windowDragStartRect.top + dy,
                    0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
                return 0;
            }
            break;
        case WM_NCCALCSIZE:
            // Собственный заголовок: убираем системную подпись, оставляя
            // рамку WS_OVERLAPPEDWINDOW для ресайза и Aero Snap.
            if (wp == TRUE) {
                if (IsZoomed(hwnd)) {
                    // У развёрнутого окна системная рамка выходит за экран.
                    // Возвращаем клиентскую область ровно в рабочую зону,
                    // иначе верхняя панель обрезается на 8 px.
                    auto* params = reinterpret_cast<NCCALCSIZE_PARAMS*>(lp);
                    MONITORINFO mi = { sizeof(MONITORINFO) };
                    if (params && GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi)) {
                        params->rgrc[0] = mi.rcWork;
                    }
                }
                return 0;
            }
            break;
        case WM_SIZE:
            if (wp == SIZE_MINIMIZED) {
                PauseViewChecks();
                g_repaintAfterWake = true;
                if (g_webviewController) g_webviewController->put_IsVisible(FALSE);
            } else {
                SyncMainView();
                if (g_repaintAfterWake) ScheduleViewCheck(true);
            }
            return 0;
        case WM_DESTROY:
            FinishSiteAttestation(g_siteAttestationView);
            BrowserCloseAll();
        RuntimeStopAll();
            g_running = false;
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void EnableDarkTitleBar(HWND hwnd) {
    HMODULE hDwm = LoadLibraryW(L"dwmapi.dll");
    if (!hDwm) return;
    typedef HRESULT(WINAPI* DwmSetAttrFunc)(HWND, DWORD, LPCVOID, DWORD);
    typedef HRESULT(WINAPI* DwmExtendFrameFunc)(HWND, const void*);
    auto pSetAttr = (DwmSetAttrFunc)GetProcAddress(hDwm, "DwmSetWindowAttribute");
    if (pSetAttr) {
        BOOL dark = TRUE;
        pSetAttr(hwnd, 20, &dark, sizeof(dark)); // DWMWA_USE_IMMERSIVE_DARK_MODE
        pSetAttr(hwnd, 19, &dark, sizeof(dark)); // fallback for older Win10 builds
        DWORD captionColor = 0x00131111; // #111113 matching topBar
        pSetAttr(hwnd, 35, &captionColor, sizeof(captionColor)); // DWMWA_CAPTION_COLOR (Win11)
        DWORD borderColor = 0x00221D1C;
        pSetAttr(hwnd, 34, &borderColor, sizeof(borderColor)); // DWMWA_BORDER_COLOR (Win11)
        DWORD corner = 2; // DWMWCP_ROUND
        pSetAttr(hwnd, 33, &corner, sizeof(corner)); // DWMWA_WINDOW_CORNER_PREFERENCE
    }
    // Тень и 1px рамка вокруг окна без системной подписи.
    auto pExtend = (DwmExtendFrameFunc)GetProcAddress(hDwm, "DwmExtendFrameIntoClientArea");
    if (pExtend) {
        struct DwmMargins { int left, right, top, bottom; } margins = { 1, 1, 1, 1 };
        pExtend(hwnd, &margins);
    }
    FreeLibrary(hDwm);
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int nCmdShow) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    InitStoragePaths();
    InitOpenCodePaths();
    InitAntigravityPaths();

    if (!LoadEmbeddedHtml()) {
        MessageBoxW(nullptr,ShellMessage(L"Не удалось загрузить встроенный ресурс интерфейса.",L"Could not load the embedded interface."), APP_TITLE, MB_ICONERROR);
        return 1;
    }
    if (!StartLocalHttpServer()) {
        MessageBoxW(nullptr,ShellMessage(L"Не удалось запустить локальный сервер.",L"Could not start the local server."), APP_TITLE, MB_ICONERROR);
        return 1;
    }

    WNDCLASSEXW wc = { 0 };
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hIcon = LoadIconW(hInst, MAKEINTRESOURCEW(IDI_APP_ICON));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = CreateSolidBrush(RGB(11, 12, 14));
    wc.lpszClassName = WND_CLASS;
    wc.hIconSm = wc.hIcon;
    RegisterClassExW(&wc);

    int screenW = GetSystemMetrics(SM_CXSCREEN);
    int screenH = GetSystemMetrics(SM_CYSCREEN);
    int winW = 1280, winH = 820;
    int posX = (screenW - winW) / 2;
    int posY = (screenH - winH) / 2;

    g_mainHwnd = CreateWindowExW(
        0, WND_CLASS, APP_TITLE, WS_OVERLAPPEDWINDOW,
        posX, posY, winW, winH,
        nullptr, nullptr, hInst, nullptr
    );
    if (!g_mainHwnd) return 1;

    EnableDarkTitleBar(g_mainHwnd);
    ShowWindow(g_mainHwnd, nCmdShow);
    // Окно никогда не должно быть поверх остальных: пользователь смотрит,
    // как модель работает в браузере/терминале за Dictator.
    SetWindowPos(g_mainHwnd, HWND_NOTOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    {
        LONG_PTR exStyle = GetWindowLongPtrW(g_mainHwnd, GWL_EXSTYLE);
        if (exStyle & WS_EX_TOPMOST) {
            SetWindowLongPtrW(g_mainHwnd, GWL_EXSTYLE, exStyle & ~WS_EX_TOPMOST);
            SetWindowPos(g_mainHwnd, HWND_NOTOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        }
    }
    // Принудительно пересчитываем non-client area: без этого при первом
    // показе Windows успевает нарисовать системную подпись.
    SetWindowPos(g_mainHwnd, nullptr, 0, 0, 0, 0,
                 SWP_FRAMECHANGED | SWP_NOSIZE | SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    UpdateWindow(g_mainHwnd);

    if (!InitWebView2(g_mainHwnd)) {
        MessageBoxW(g_mainHwnd,ShellMessage(L"Не найден WebView2Loader.dll рядом с Dictator.exe.",L"WebView2Loader.dll was not found next to Dictator.exe."), APP_TITLE, MB_ICONERROR);
        return 1;
    }

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    StopOpenCodeForExit();
    StopAntigravityForExit();
    ReleaseMainView();
    WSACleanup();
    CoUninitialize();
    return 0;
}
