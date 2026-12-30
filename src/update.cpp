#include "update.h"
#include "system.h"
#include <bcrypt.h>
#include <winhttp.h>

namespace {

#ifdef UPDATE_TEST_PORT   // tests use a server on this PC
constexpr const wchar_t* kHost = L"localhost";
constexpr INTERNET_PORT kPort = UPDATE_TEST_PORT;
constexpr DWORD kSecure = 0;
#else
constexpr const wchar_t* kHost = L"github.com";
constexpr INTERNET_PORT kPort = INTERNET_DEFAULT_HTTPS_PORT;
constexpr DWORD kSecure = WINHTTP_FLAG_SECURE;
#endif
constexpr const wchar_t* kReleases = L"/Iam-Georg/wallblink/releases/";
constexpr size_t kMaxSize = 32u << 20;
constexpr const wchar_t* kStarted = L"Local\\WallblinkUpdateStarted";   // event: the new version is running

std::wstring exePath() {
    wchar_t b[32768];
    GetModuleFileNameW(nullptr, b, 32768);
    return b;
}
std::wstring oldPath(const std::wstring& exe) { return exe + L".old"; }
std::wstring newFile(const std::wstring& dataDir) { return dataDir + L"\\update\\Wallblink.exe"; }
std::wstring hashFile(const std::wstring& dataDir) { return dataDir + L"\\update\\SHA256SUMS.txt"; }

bool readAll(const std::wstring& file, std::string& out) {
    HANDLE h = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER n{};
    DWORD got = 0;
    bool ok = GetFileSizeEx(h, &n) && uint64_t(n.QuadPart) <= kMaxSize;
    if (ok) {
        out.resize(size_t(n.QuadPart));
        ok = ReadFile(h, out.data(), DWORD(out.size()), &got, nullptr) && got == out.size();
    }
    CloseHandle(h);
    return ok;
}

bool writeAll(const std::wstring& file, const std::string& data) {
    HANDLE h = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD put = 0;
    bool ok = WriteFile(h, data.data(), DWORD(data.size()), &put, nullptr) && put == data.size();
    CloseHandle(h);
    return ok;
}

std::string sha256(const std::string& data) {
    UCHAR h[32];
    if (BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, PUCHAR(data.data()), ULONG(data.size()), h, sizeof h) < 0) return {};
    std::string s;
    for (UCHAR c : h) { s += "0123456789abcdef"[c >> 4]; s += "0123456789abcdef"[c & 15]; }
    return s;
}

bool isProgram(const std::string& exe) {
    IMAGE_DOS_HEADER dos;
    IMAGE_NT_HEADERS64 nt;
    if (exe.size() < sizeof dos) return false;
    memcpy(&dos, exe.data(), sizeof dos);
    if (dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew < 0 || size_t(dos.e_lfanew) + sizeof nt > exe.size()) return false;
    memcpy(&nt, exe.data() + dos.e_lfanew, sizeof nt);
    return nt.Signature == IMAGE_NT_SIGNATURE && nt.FileHeader.Machine == IMAGE_FILE_MACHINE_AMD64;
}

// True if the file is a program and the one the checksum list names.
bool matches(const std::string& exe, const std::string& sums) {
    return isProgram(exe) && sums.size() >= 64 && sums.compare(0, 64, sha256(exe)) == 0;
}

void removeDownload(const std::wstring& dataDir) {
    DeleteFileW(newFile(dataDir).c_str());
    DeleteFileW(hashFile(dataDir).c_str());
    RemoveDirectoryW((dataDir + L"\\update").c_str());
}

// Digits and dots only, exactly three numbers.
uint32_t parseVersion(const std::wstring& s) {
    uint32_t v[3]{};
    size_t part = 0, digits = 0;
    for (wchar_t c : s) {
        if (c == L'.' && digits && part < 2) { ++part; digits = 0; }
        else if (c >= L'0' && c <= L'9' && digits < 3) { v[part] = v[part] * 10 + uint32_t(c - L'0'); ++digits; }
        else return 0;
    }
    return part == 2 && digits ? v[0] << 20 | v[1] << 10 | v[2] : 0;
}

// Loaded only in the helper process.
struct Http {
    HMODULE dll = LoadLibraryExW(L"winhttp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    template <class F> F* get(const char* name) const { return reinterpret_cast<F*>(reinterpret_cast<void*>(GetProcAddress(dll, name))); }
#define HTTP(f) decltype(::f)* f = get<decltype(::f)>(#f)
    HTTP(WinHttpOpen);
    HTTP(WinHttpSetTimeouts);
    HTTP(WinHttpConnect);
    HTTP(WinHttpOpenRequest);
    HTTP(WinHttpSetOption);
    HTTP(WinHttpSendRequest);
    HTTP(WinHttpReceiveResponse);
    HTTP(WinHttpQueryHeaders);
    HTTP(WinHttpReadData);
    HTTP(WinHttpCloseHandle);
#undef HTTP
    HINTERNET session = nullptr, host = nullptr;

    bool open() {
        if (!dll) return false;
        session = WinHttpOpen(L"Wallblink", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0);
        if (!session) return false;
        WinHttpSetTimeouts(session, 10'000, 10'000, 15'000, 15'000);
        host = WinHttpConnect(session, kHost, kPort, 0);
        return host != nullptr;
    }

    // Returns the status code, 0 = no connection. With `location` a redirect is not followed but returned.
    DWORD fetch(const std::wstring& path, std::string* body, std::wstring* location) {
        HINTERNET r = WinHttpOpenRequest(host, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, kSecure);
        if (!r) return 0;
        DWORD code = 0, n = sizeof code, off = WINHTTP_DISABLE_REDIRECTS;
        if (location) WinHttpSetOption(r, WINHTTP_OPTION_DISABLE_FEATURE, &off, sizeof off);
        if (WinHttpSendRequest(r, WINHTTP_NO_ADDITIONAL_HEADERS, 0, nullptr, 0, 0, 0) && WinHttpReceiveResponse(r, nullptr))
            WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &code, &n, nullptr);
        if (code && location) {
            wchar_t b[2048];
            n = sizeof b;
            if (WinHttpQueryHeaders(r, WINHTTP_QUERY_LOCATION, nullptr, b, &n, nullptr)) location->assign(b, n / sizeof(wchar_t));
        }
        if (code == 200 && body) {
            std::string part(64 << 10, 0);
            for (;;) {
                DWORD got = 0;
                if (!WinHttpReadData(r, part.data(), DWORD(part.size()), &got) || body->size() + got > kMaxSize) { code = 0; break; }
                if (!got) break;
                body->append(part, 0, got);
            }
        }
        if (code != 200) logf("update: %ls -> %lu, error %lu", path.c_str(), code, code ? 0 : GetLastError());
        WinHttpCloseHandle(r);
        return code;
    }
};

// false = try again later
bool check(Http& http, const std::wstring& dataDir, uint32_t& ready) {
    std::wstring to;
    DWORD code = http.fetch(std::wstring(kReleases) + L"latest", nullptr, &to);
    if (!code || code >= 500) return false;
    // The address of the latest release ends with /tag/v1.7.0
    size_t at = to.rfind(L"/tag/v");
    std::wstring tag = at == to.npos ? L"" : to.substr(at + 6);
    uint32_t v = parseVersion(tag);
    logf("update: latest %ls, this is %ls", versionText(v).c_str(), versionText(ownVersion()).c_str());
    if (v <= ownVersion()) { removeDownload(dataDir); return true; }

    std::wstring from = std::wstring(kReleases) + L"download/v" + versionText(v) + L"/";
    std::string sums, exe;
    if (http.fetch(from + L"SHA256SUMS.txt", &sums, nullptr) != 200) return false;
    if (!readAll(newFile(dataDir), exe) || !matches(exe, sums)) {   // not downloaded yet
        exe.clear();
        if (http.fetch(from + L"Wallblink.exe", &exe, nullptr) != 200) return false;
        if (!matches(exe, sums)) { logf("update: wrong checksum"); removeDownload(dataDir); return true; }
        CreateDirectoryW((dataDir + L"\\update").c_str(), nullptr);
        if (!writeAll(newFile(dataDir), exe)) { removeDownload(dataDir); return true; }
    }
    if (writeAll(hashFile(dataDir), sums)) ready = v;
    return true;
}

} // namespace

uint32_t ownVersion() {
    HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(1), RT_VERSION);
    auto p = r ? static_cast<const uint8_t*>(LockResource(LoadResource(nullptr, r))) : nullptr;
    for (DWORD i = 0, n = r ? SizeofResource(nullptr, r) : 0; p && i + sizeof(VS_FIXEDFILEINFO) <= n; i += 4) {
        VS_FIXEDFILEINFO f;
        memcpy(&f, p + i, sizeof f);
        if (f.dwSignature == 0xFEEF04BD) return uint32_t(HIWORD(f.dwFileVersionMS)) << 20 | uint32_t(LOWORD(f.dwFileVersionMS)) << 10 | HIWORD(f.dwFileVersionLS);
    }
    return ~0u;   // unknown: never update
}

std::wstring versionText(uint32_t v) {
    return std::to_wstring(v >> 20) + L"." + std::to_wstring(v >> 10 & 1023) + L"." + std::to_wstring(v & 1023);
}

bool updatesSupported() {
    static const bool yes = exePath().find(L"\\WinGet\\Packages\\") == std::wstring::npos;
    return yes;
}

void startUpdateCheck(const std::wstring& dataDir) {
    std::wstring exe = exePath(), cmd = L"\"" + exe + L"\" --check-update --data \"" + dataDir + L"\"" + (g_logOn ? L" --log" : L"");
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, BELOW_NORMAL_PRIORITY_CLASS, nullptr, nullptr, &si, &pi)) return;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}

void runUpdateCheck(const std::wstring& dataDir, UINT msg) {
    CreateMutexW(nullptr, FALSE, L"Local\\WallblinkUpdateCheck");
    if (GetLastError() == ERROR_ALREADY_EXISTS || !updatesSupported()) return;
    // Without write access next to the .exe it could not be replaced later.
    HANDLE t = CreateFileW((exePath() + L".tmp").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (t == INVALID_HANDLE_VALUE) { logf("update: folder is read-only"); return; }
    CloseHandle(t);

    Http http;
    if (!http.open()) return;
    // Right after signing in there is often no connection yet.
    for (DWORD wait : {2'000, 20'000, 60'000, 120'000}) {
        Sleep(wait);
        HWND h = FindWindowW(L"WallblinkWindow", nullptr);
        if (!h) return;
        uint32_t ready = 0;
        if (!check(http, dataDir, ready)) { logf("update: no answer"); continue; }
        if (ready) PostMessageW(h, msg, ready, 0);
        return;
    }
}

bool installUpdate(const std::wstring& dataDir, const std::wstring& args) {
    std::wstring exe = exePath(), old = oldPath(exe);
    std::string data, sums;
    // Checked again, because the file may have been lying there for a while.
    if (!readAll(newFile(dataDir), data) || !readAll(hashFile(dataDir), sums) || !matches(data, sums)) {
        logf("update: download is damaged");
        removeDownload(dataDir);
        return false;
    }
    DeleteFileW(old.c_str());
    // Windows does not let a running .exe be overwritten, but it can be renamed.
    if (!MoveFileExW(exe.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING)) { logf("update: rename failed %lu", GetLastError()); return false; }
    bool ok = writeAll(exe, data);
    if (ok) {
        std::wstring cmd = L"\"" + exe + L"\" --updated " + std::to_wstring(GetCurrentProcessId()) + args;
        STARTUPINFOW si{};
        si.cb = sizeof si;
        PROCESS_INFORMATION pi{};
        HANDLE started = CreateEventW(nullptr, TRUE, FALSE, kStarted);
        ResetEvent(started);
        UINT mode = SetErrorMode(SEM_FAILCRITICALERRORS);   // no message box from Windows that would block us
        ok = CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_DEFAULT_ERROR_MODE, nullptr, nullptr, &si, &pi);
        SetErrorMode(mode);
        if (ok) {
            AllowSetForegroundWindow(pi.dwProcessId);
            // Only quit once the new version says that it is running.
            HANDLE any[] = {started, pi.hProcess};
            ok = WaitForMultipleObjects(2, any, FALSE, 20'000) == WAIT_OBJECT_0;
            if (!ok) {
                TerminateProcess(pi.hProcess, 1);
                WaitForSingleObject(pi.hProcess, 3'000);
            }
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
        CloseHandle(started);
    }
    if (!ok) {
        logf("update: failed, putting the old version back");
        for (int i = 0; i < 40 && !MoveFileExW(old.c_str(), exe.c_str(), MOVEFILE_REPLACE_EXISTING); ++i) Sleep(50);
        removeDownload(dataDir);
    }
    return ok;
}

void finishUpdate(const std::wstring& dataDir, DWORD oldProcess) {
    if (HANDLE e = OpenEventW(EVENT_MODIFY_STATE, FALSE, kStarted)) {
        SetEvent(e);
        CloseHandle(e);
    }
    if (HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, oldProcess)) {
        WaitForSingleObject(h, 15'000);
        CloseHandle(h);
    }
    std::wstring old = oldPath(exePath());
    for (int i = 0; i < 20 && !DeleteFileW(old.c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND; ++i) Sleep(50);
    removeDownload(dataDir);
}
