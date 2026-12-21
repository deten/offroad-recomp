#include "net/http.h"

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winhttp.h>
#elif defined(__ANDROID__)
#include "platform/android.h"
#else
#include <dlfcn.h>
#endif

namespace offroad::net {

bool http_url_allowed(const std::string& url) {
    return url.rfind("https://", 0) == 0 || url.rfind("http://127.0.0.1:", 0) == 0;
}

#ifdef _WIN32

namespace {
std::wstring widen(const std::string& s) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(std::size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
    return w;
}

struct Handle {
    HINTERNET h = nullptr;
    ~Handle() { if (h) WinHttpCloseHandle(h); }
};

// Closes the request when `stop` is set, which ends whatever WinHTTP is waiting for.
class Watch {
public:
    Watch(HINTERNET request, const std::atomic<bool>& stop) : request_(request), thread_([this, &stop] {
        std::unique_lock<std::mutex> lock(m_);
        while (!done_ && !stop) cv_.wait_for(lock, std::chrono::milliseconds(100));
        if (!done_) close();
    }) {}
    ~Watch() {
        {
            std::lock_guard<std::mutex> lock(m_);
            done_ = true;
        }
        cv_.notify_all();
        thread_.join();
        close();
    }
    Watch(const Watch&) = delete;
    Watch& operator=(const Watch&) = delete;

private:
    void close() { if (request_) WinHttpCloseHandle(request_); request_ = nullptr; }
    HINTERNET request_;
    std::mutex m_;
    std::condition_variable cv_;
    bool done_ = false;
    std::thread thread_;  // last: it starts with the rest ready
};

std::string failure(const std::atomic<bool>& stop) {
    if (stop) return "stopped";
    const DWORD e = GetLastError();
    switch (e) {
        case ERROR_WINHTTP_NAME_NOT_RESOLVED: case ERROR_WINHTTP_CANNOT_CONNECT: return "no connection to the server";
        case ERROR_WINHTTP_TIMEOUT: return "the server stopped answering";
        case ERROR_WINHTTP_CONNECTION_ERROR: return "the connection was lost";
        case ERROR_WINHTTP_SECURE_FAILURE: return "the secure connection failed";
        default: return "network error " + std::to_string(e);
    }
}
} // namespace

bool http_available() { return true; }

HttpReply http_get(const std::string& url, std::uint64_t from, const HttpSink& sink, const std::atomic<bool>& stop) {
    HttpReply r;
    if (!http_url_allowed(url)) {
        r.error = "not a secure address";
        return r;
    }
    const std::wstring address = widen(url);
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof parts;
    parts.dwHostNameLength = parts.dwUrlPathLength = parts.dwExtraInfoLength = DWORD(-1);
    if (!WinHttpCrackUrl(address.c_str(), 0, 0, &parts)) {
        r.error = "bad address";
        return r;
    }
    const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    const std::wstring path = std::wstring(parts.lpszUrlPath, parts.dwUrlPathLength) + std::wstring(parts.lpszExtraInfo, parts.dwExtraInfoLength);
    const std::wstring client = widen(std::string("OffroadRecomp/") + OFFROAD_VERSION);
    Handle session, connection;
    session.h = WinHttpOpen(client.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (session.h) {
        WinHttpSetTimeouts(session.h, 15'000, 15'000, 20'000, 20'000);
        connection.h = WinHttpConnect(session.h, host.c_str(), parts.nPort, 0);
    }
    const HINTERNET req = !connection.h ? nullptr
        : WinHttpOpenRequest(connection.h, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                             parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0);
    if (!req) {
        r.error = failure(stop);
        return r;
    }
    const Watch watch(req, stop);
    const std::wstring range = from ? L"Range: bytes=" + std::to_wstring(from) + L"-" : std::wstring();
    if (!WinHttpSendRequest(req, range.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : range.c_str(), range.empty() ? 0 : DWORD(-1),
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(req, nullptr)) {
        r.error = failure(stop);
        return r;
    }
    DWORD code = 0, size = sizeof code;
    if (!WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code,
                             &size, WINHTTP_NO_HEADER_INDEX)) {
        r.error = failure(stop);
        return r;
    }
    r.status = int(code);
    if (sink.begin && !sink.begin(r.status)) {
        r.error = "stopped";
        return r;
    }
    std::vector<char> buf(256 * 1024);
    for (;;) {
        DWORD got = 0;
        if (!WinHttpReadData(req, buf.data(), DWORD(buf.size()), &got)) {
            r.error = failure(stop);
            return r;
        }
        if (got == 0) break;
        if (stop || !sink.data(buf.data(), got)) {
            r.error = "stopped";
            return r;
        }
    }
    return r;
}

#elif defined(__ANDROID__)

bool http_available() { return true; }

HttpReply http_get(const std::string& url, std::uint64_t from, const HttpSink& sink, const std::atomic<bool>& stop) {
    if (!http_url_allowed(url)) {
        HttpReply r;
        r.error = "not a secure address";
        return r;
    }
    return android::http_request(url, nullptr, nullptr, std::string("OffroadRecomp/") + OFFROAD_VERSION, from, sink, stop);
}

#else

namespace {
// libcurl's numbers for what is used here; its interface keeps them from version to version.
enum : int {
    kOptUrl = 10002, kOptWriteData = 10001, kOptWriteFunction = 20011, kOptUserAgent = 10018, kOptNoSignal = 99,
    kOptConnectTimeout = 78, kOptLowSpeedLimit = 19, kOptLowSpeedTime = 20, kOptFollowLocation = 52, kOptMaxRedirs = 68,
    kOptResumeFromLarge = 30116, kOptNoProgress = 43, kOptXferInfoData = 10057, kOptXferInfoFunction = 20219,
    kOptProtocols = 181, kOptRedirProtocols = 182, kInfoResponseCode = 0x200002,
};

struct Curl {
    int (*global_init)(long) = nullptr;
    void* (*easy_init)() = nullptr;
    int (*easy_setopt)(void*, int, ...) = nullptr;
    int (*easy_perform)(void*) = nullptr;
    int (*easy_getinfo)(void*, int, ...) = nullptr;
    void (*easy_cleanup)(void*) = nullptr;
    bool ok = false;

    Curl() {
        void* lib = nullptr;
        for (const char* name : {"libcurl.so.4", "libcurl-gnutls.so.4", "libcurl-nss.so.4", "libcurl.so", "libcurl.4.dylib"})
            if (!lib) lib = dlopen(name, RTLD_NOW | RTLD_LOCAL);
        if (!lib) return;
        auto find = [&](auto& f, const char* name) {
            f = reinterpret_cast<std::remove_reference_t<decltype(f)>>(dlsym(lib, name));
            return f != nullptr;
        };
        ok = find(global_init, "curl_global_init") && find(easy_init, "curl_easy_init") && find(easy_setopt, "curl_easy_setopt") &&
             find(easy_perform, "curl_easy_perform") && find(easy_getinfo, "curl_easy_getinfo") &&
             find(easy_cleanup, "curl_easy_cleanup") && global_init(3) == 0;
    }
};
const Curl& curl() {
    static const Curl c;
    return c;
}

struct Transfer {
    void* handle = nullptr;
    const HttpSink* sink = nullptr;
    const std::atomic<bool>* stop = nullptr;
    int status = 0;
    bool refused = false;  // the sink had enough

    bool begin() {
        if (status) return !refused;
        long code = 0;
        curl().easy_getinfo(handle, kInfoResponseCode, &code);
        status = int(code);
        refused = sink->begin && !sink->begin(status);
        return !refused;
    }
};

std::size_t on_data(char* p, std::size_t size, std::size_t n, void* user) {
    auto& t = *static_cast<Transfer*>(user);
    if (*t.stop || !t.begin() || !t.sink->data(p, size * n)) {
        t.refused = true;
        return 0;
    }
    return size * n;
}

// libcurl calls this at least once a second, also while nothing comes in.
int on_progress(void* user, std::int64_t, std::int64_t, std::int64_t, std::int64_t) {
    return *static_cast<Transfer*>(user)->stop ? 1 : 0;
}
} // namespace

bool http_available() { return curl().ok; }

HttpReply http_get(const std::string& url, std::uint64_t from, const HttpSink& sink, const std::atomic<bool>& stop) {
    HttpReply r;
    if (!http_url_allowed(url)) {
        r.error = "not a secure address";
        return r;
    }
    const Curl& c = curl();
    void* h = c.ok ? c.easy_init() : nullptr;
    if (!h) {
        r.error = "libcurl is missing";
        return r;
    }
    Transfer t;
    t.handle = h;
    t.sink = &sink;
    t.stop = &stop;
    const std::string client = std::string("OffroadRecomp/") + OFFROAD_VERSION;
    const long protocols = url.rfind("https://", 0) == 0 ? 2L : 1L;  // a redirect stays as secure as the address
    c.easy_setopt(h, kOptUrl, url.c_str());
    c.easy_setopt(h, kOptUserAgent, client.c_str());
    c.easy_setopt(h, kOptNoSignal, 1L);
    c.easy_setopt(h, kOptConnectTimeout, 15L);
    c.easy_setopt(h, kOptLowSpeedLimit, 1L);  // under a byte a second for this long: gone
    c.easy_setopt(h, kOptLowSpeedTime, 20L);
    c.easy_setopt(h, kOptFollowLocation, 1L);
    c.easy_setopt(h, kOptMaxRedirs, 5L);
    c.easy_setopt(h, kOptProtocols, protocols);
    c.easy_setopt(h, kOptRedirProtocols, protocols);
    if (from) c.easy_setopt(h, kOptResumeFromLarge, std::int64_t(from));
    c.easy_setopt(h, kOptNoProgress, 0L);
    c.easy_setopt(h, kOptXferInfoData, static_cast<void*>(&t));
    c.easy_setopt(h, kOptXferInfoFunction, on_progress);
    c.easy_setopt(h, kOptWriteData, static_cast<void*>(&t));
    c.easy_setopt(h, kOptWriteFunction, on_data);
    const int rc = c.easy_perform(h);
    long code = 0;
    c.easy_getinfo(h, kInfoResponseCode, &code);
    c.easy_cleanup(h);
    r.status = int(code);
    if (stop || t.refused) r.error = "stopped";
    else if (rc == 5 || rc == 6 || rc == 7) r.error = "no connection to the server";
    else if (rc == 28) r.error = "the server stopped answering";
    else if (rc == 35 || rc == 60 || rc == 77) r.error = "the secure connection failed";
    else if (rc == 33) r.status = 200, r.error = "can't go on from the middle";  // the server sends whole files only
    else if (rc != 0) r.error = "the connection was lost";
    return r;
}

#endif

} // namespace offroad::net
