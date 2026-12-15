#pragma once

// Called before the loopback server starts. Fail closed if its capability
// cannot be obtained from the OS CSPRNG.
static std::string DesktopCapability() {
    HCRYPTPROV provider = 0;
    BYTE bytes[32]{};
    if (!CryptAcquireContextW(&provider, nullptr, nullptr, PROV_RSA_FULL,
                              CRYPT_VERIFYCONTEXT | CRYPT_SILENT)) return {};
    const bool ok = CryptGenRandom(provider, sizeof(bytes), bytes) != FALSE;
    CryptReleaseContext(provider, 0);
    if (!ok) return {};
    static constexpr char hex[] = "0123456789abcdef";
    std::string result;
    result.reserve(sizeof(bytes) * 2);
    for (auto byte : bytes) {
        result += hex[byte >> 4];
        result += hex[byte & 15];
    }
    SecureZeroMemory(bytes, sizeof(bytes));
    return result;
}

static std::string g_desktopCapability;
static bool DesktopCapabilityMatches(const std::string& supplied) {
    if (g_desktopCapability.empty() || supplied.size() != g_desktopCapability.size()) return false;
    unsigned diff = 0;
    for (size_t i = 0; i < supplied.size(); ++i)
        diff |= static_cast<unsigned char>(supplied[i]) ^ static_cast<unsigned char>(g_desktopCapability[i]);
    return diff == 0;
}

struct DesktopProfileScope {
    std::wstring name = L"guest";
    unsigned long long epoch = 1;
    std::wstring Directory() const {
        return g_dataDir + L"\\profiles-v1\\" + name;
    }
    std::string Version() const { return std::to_string(epoch); }
};

static DesktopProfileScope g_desktopProfile;
static ULONGLONG g_profileVerifiedUntil=0;
static bool ProfileSessionValid(const DesktopProfileScope& profile){
    std::lock_guard<std::mutex> lock(g_stateMutex);
    return profile.epoch==g_desktopProfile.epoch && profile.name==g_desktopProfile.name
        && (profile.name==L"guest"||GetTickCount64()<g_profileVerifiedUntil);
}
static thread_local DesktopProfileScope t_desktopProfile;
static thread_local bool t_desktopProfileBound = false;
static thread_local bool t_desktopResponseScoped = false;

static DesktopProfileScope CurrentDesktopProfile() {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    return g_desktopProfile;
}
static bool DesktopResponseProfileStale() {
    return t_desktopResponseScoped && CurrentDesktopProfile().epoch != t_desktopProfile.epoch;
}
static DesktopProfileScope RequestDesktopProfile() {
    return t_desktopProfileBound ? t_desktopProfile : CurrentDesktopProfile();
}
struct DesktopProfileBinding {
    DesktopProfileScope previous;
    bool bound = t_desktopProfileBound;
    explicit DesktopProfileBinding(const DesktopProfileScope& scope)
        : previous(t_desktopProfile) {
        t_desktopProfile = scope;
        t_desktopProfileBound = true;
    }
    ~DesktopProfileBinding() {
        t_desktopProfile = previous;
        t_desktopProfileBound = bound;
    }
};
static std::wstring DesktopProfileDirectory() { return RequestDesktopProfile().Directory(); }

// Only the native website sign-in handler can select an account scope.
// Deriving the path locally also prevents raw Firebase UIDs becoming paths.
static void SetDesktopProfileUid(const std::string& verifiedUid) {
    std::wstring name = L"guest";
    if (!verifiedUid.empty()) {
        auto digest = Sha256Raw(verifiedUid);
        if (digest.size() != 32) throw std::runtime_error("storage_unavailable");
        static constexpr wchar_t hex[] = L"0123456789abcdef";
        name = L"account-";
        for (auto ch : digest) {
            auto byte = static_cast<unsigned char>(ch);
            name += hex[byte >> 4];
            name += hex[byte & 15];
        }
    }
    std::lock_guard<std::mutex> lock(g_stateMutex);
    g_profileVerifiedUntil=verifiedUid.empty()?0:GetTickCount64()+5*60*1000;
    if (g_desktopProfile.name != name) {
        g_desktopProfile.name = std::move(name);
        ++g_desktopProfile.epoch;
        if (g_mainHwnd) PostMessageW(g_mainHwnd,WM_APP_PROFILE_CHANGED,0,0);
    }
}

static DATA_BLOB DesktopProfileEntropy(const DesktopProfileScope& scope) {
    return {static_cast<DWORD>(scope.name.size() * sizeof(wchar_t)),
            reinterpret_cast<BYTE*>(const_cast<wchar_t*>(scope.name.data()))};
}

static std::string ReadDesktopProfileState(const DesktopProfileScope& scope) {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    if (scope.epoch != g_desktopProfile.epoch || scope.name != g_desktopProfile.name || (scope.name!=L"guest"&&GetTickCount64()>=g_profileVerifiedUntil)) return {};
    const auto path = scope.Directory() + L"\\state.dpapi";
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) {
        std::error_code ec;
        if (fs::exists(path, ec) || ec) return {};
        return "{}";
    }
    std::string bytes((std::istreambuf_iterator<char>(in)), {});
    if (bytes.empty() || bytes.size() > 257ull * 1024 * 1024) return {};
    DATA_BLOB input{static_cast<DWORD>(bytes.size()), reinterpret_cast<BYTE*>(bytes.data())},
              entropy = DesktopProfileEntropy(scope), output{};
    if (!CryptUnprotectData(&input, nullptr, &entropy, nullptr, nullptr,
                            CRYPTPROTECT_UI_FORBIDDEN, &output)) return {};
    std::string state(reinterpret_cast<const char*>(output.pbData), output.cbData);
    SecureZeroMemory(output.pbData, output.cbData);
    LocalFree(output.pbData);
    const auto parsed = nlohmann::json::parse(state, nullptr, false);
    return parsed.is_object() ? state : std::string();
}

static bool WriteDesktopProfileState(const DesktopProfileScope& scope, const std::string& state) {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    if (scope.epoch != g_desktopProfile.epoch || scope.name!=g_desktopProfile.name || (scope.name!=L"guest"&&GetTickCount64()>=g_profileVerifiedUntil) || state.size() > 256ull * 1024 * 1024) return false;
    const auto parsed = nlohmann::json::parse(state, nullptr, false);
    if (!parsed.is_object()) return false;
    const auto dir = scope.Directory();
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) return false;
    DATA_BLOB input{static_cast<DWORD>(state.size()),
                    reinterpret_cast<BYTE*>(const_cast<char*>(state.data()))},
              entropy = DesktopProfileEntropy(scope), output{};
    if (!CryptProtectData(&input, L"Dictator profile", &entropy, nullptr, nullptr,
                          CRYPTPROTECT_UI_FORBIDDEN, &output)) return false;
    const std::string sealed(reinterpret_cast<const char*>(output.pbData), output.cbData);
    LocalFree(output.pbData);
    return WriteTextFileUtf8Atomic(dir + L"\\state.dpapi", sealed);
}

class DesktopApiHeaders final : public ICoreWebView2WebResourceRequestedEventHandler {
    std::atomic<ULONG> refs_{1};
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override {
        if (!object) return E_POINTER;
        *object = nullptr;
        if (iid == IID_IUnknown || iid == __uuidof(ICoreWebView2WebResourceRequestedEventHandler)) {
            *object = static_cast<ICoreWebView2WebResourceRequestedEventHandler*>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG remaining = --refs_;
        if (!remaining) delete this;
        return remaining;
    }
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2*, ICoreWebView2WebResourceRequestedEventArgs* args) override {
        ICoreWebView2WebResourceRequest* req = nullptr;
        if (FAILED(args->get_Request(&req)) || !req) return S_OK;
        LPWSTR uri = nullptr;
        auto prefix = L"http://127.0.0.1:" + std::to_wstring(g_serverPort) + L"/api/";
        if (SUCCEEDED(req->get_Uri(&uri)) && uri && std::wstring(uri).rfind(prefix, 0) == 0) {
            ICoreWebView2HttpRequestHeaders* headers = nullptr;
            if (SUCCEEDED(req->get_Headers(&headers)) && headers) {
                const auto token = Utf8ToWide(g_desktopCapability);
                headers->SetHeader(L"X-Dictator-Desktop", token.c_str());
                headers->Release();
            }
        }
        CoTaskMemFree(uri);
        req->Release();
        return S_OK;
    }
};

static bool RegisterDesktopApiHeaders(ICoreWebView2* webview) {
    if (!webview || g_desktopCapability.empty()) return false;
    const auto filter = L"http://127.0.0.1:" + std::to_wstring(g_serverPort) + L"/api/*";
    if (FAILED(webview->AddWebResourceRequestedFilter(filter.c_str(), COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL)))
        return false;
    EventRegistrationToken token{};
    auto* handler = new DesktopApiHeaders();
    const HRESULT status = webview->add_WebResourceRequested(handler, &token);
    handler->Release();
    return SUCCEEDED(status);
}
