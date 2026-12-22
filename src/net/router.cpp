#include "net/router.h"

#include <algorithm>
#include <chrono>
#include <cstring>

#include "net/random.h"
#include "net/tcp.h"

namespace offroad::net {

namespace {

constexpr char kNamed[] = "Off-road game";
constexpr std::size_t kMostText = 256 * 1024;  // of any answer over HTTP
constexpr std::uint8_t kUdp = 17;

std::uint64_t now_ms() {
    return std::uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}
void put16(std::uint8_t* p, std::uint32_t v) { p[0] = std::uint8_t(v >> 8), p[1] = std::uint8_t(v); }
void put32(std::uint8_t* p, std::uint32_t v) { put16(p, v >> 16), put16(p + 2, v); }
std::uint32_t get16(const std::uint8_t* p) { return std::uint32_t(p[0]) << 8 | p[1]; }
std::uint32_t get32(const std::uint8_t* p) { return get16(p) << 16 | get16(p + 2); }
void put_mapped(std::uint8_t* p, std::uint32_t ip) {  // ::ffff:a.b.c.d
    p[10] = p[11] = 0xff;
    put32(p + 12, ip);
}

std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return s;
}

// A header's value from "Name: value" lines, "" if it isn't there. `name` in small letters.
std::string header(const std::string& text, const std::string& name) {
    for (std::size_t at = 0; at < text.size();) {
        const std::size_t end = std::min(text.find('\n', at), text.size());
        const std::string line = text.substr(at, end - at);
        at = end + 1;
        const auto colon = line.find(':');
        if (colon == std::string::npos || lower(line.substr(0, colon)) != name) continue;
        std::string v = line.substr(colon + 1);
        while (!v.empty() && (v.back() == '\r' || v.back() == ' ')) v.pop_back();
        while (!v.empty() && (v.front() == ' ' || v.front() == '\t')) v.erase(v.begin());
        return v;
    }
    return "";
}

int number(const std::string& s) {
    if (s.empty() || s.size() > 9) return -1;
    int n = 0;
    for (const char c : s) {
        if (c < '0' || c > '9') return -1;
        n = n * 10 + (c - '0');
    }
    return n;
}

// An answer over HTTP, once all of it is here; `closed`: no more will come.
bool read_http(const std::string& got, bool closed, int& status, std::string& body) {
    const auto head_end = got.find("\r\n\r\n");
    if (head_end == std::string::npos || got.rfind("HTTP/1.", 0) != 0 || got.size() < 12) return false;
    const std::string head = got.substr(0, head_end + 2);
    status = number(got.substr(9, 3));
    const std::size_t at = head_end + 4;
    if (lower(header(head, "transfer-encoding")) == "chunked") {
        body.clear();
        for (std::size_t p = at;;) {
            const auto line = got.find("\r\n", p);
            if (line == std::string::npos) return false;
            std::size_t size = 0, digits = 0;
            for (; p < line; ++p, ++digits) {
                const char c = got[p];
                const int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
                if (v < 0) break;
                size = size * 16 + std::size_t(v);
                if (size > kMostText) return false;
            }
            if (digits == 0) return false;
            if (size == 0) return true;
            p = line + 2;
            if (got.size() < p + size + 2) return false;
            body.append(got, p, size);
            p += size + 2;
        }
    }
    const int length = number(header(head, "content-length"));
    if (length >= 0) {
        if (got.size() - at < std::size_t(length)) return false;
        body = got.substr(at, std::size_t(length));
        return true;
    }
    if (!closed) return false;
    body = got.substr(at);
    return true;
}

} // namespace

namespace router_text {

bool split_url(const std::string& url, std::uint32_t only_ip, std::uint16_t& port, std::string& path) {
    if (url.size() > 512 || lower(url.substr(0, 7)) != "http://") return false;
    const std::size_t slash = std::min(url.find('/', 7), url.size());
    std::string host = url.substr(7, slash - 7);
    int p = 80;
    if (const auto colon = host.find(':'); colon != std::string::npos) {
        p = number(host.substr(colon + 1));
        host.resize(colon);
    }
    std::uint32_t ip = 0;
    if (p < 1 || p > 65535 || !parse_v4(host, ip) || ip != only_ip) return false;
    path = slash < url.size() ? url.substr(slash) : "/";
    port = std::uint16_t(p);
    // It goes into a request: nothing that could end the line there.
    return std::all_of(path.begin(), path.end(), [](char c) { return c > ' ' && c < 127; });
}

std::string element(const std::string& xml, const std::string& name) {
    for (std::size_t at = 0; (at = xml.find('<', at)) != std::string::npos;) {
        const std::size_t end = xml.find('>', at);
        if (end == std::string::npos) return "";
        std::string tag = xml.substr(at + 1, std::min<std::size_t>(end - at - 1, 200));
        at = end + 1;
        if (tag.empty() || tag[0] == '/' || tag[0] == '?' || tag[0] == '!' || tag.back() == '/') continue;
        tag.resize(std::min(tag.find_first_of(" \t\r\n"), tag.size()));
        if (const auto colon = tag.find(':'); colon != std::string::npos) tag.erase(0, colon + 1);
        if (tag != name) continue;
        const std::size_t close = xml.find('<', at);
        if (close == std::string::npos || close - at > 512) return "";
        std::string v = xml.substr(at, close - at);
        while (!v.empty() && std::strchr(" \t\r\n", v.back())) v.pop_back();
        while (!v.empty() && std::strchr(" \t\r\n", v.front())) v.erase(v.begin());
        for (std::size_t p = 0; (p = v.find("&amp;", p)) != std::string::npos; ++p) v.erase(p + 1, 4);
        return v;
    }
    return "";
}

bool find_service(const std::string& xml, std::string& type, std::string& control) {
    int services = 0;
    for (std::size_t at = 0; (at = xml.find("<service>", at)) != std::string::npos && services < 64; ++services) {
        const std::size_t end = xml.find("</service>", at);
        if (end == std::string::npos) return false;
        const std::string one = xml.substr(at, end - at);
        at = end;
        const std::string t = element(one, "serviceType");
        for (const char* known : {"urn:schemas-upnp-org:service:WANIPConnection:1", "urn:schemas-upnp-org:service:WANIPConnection:2",
                                  "urn:schemas-upnp-org:service:WANPPPConnection:1"}) {
            if (t != known) continue;
            const std::string c = element(one, "controlURL");
            if (c.empty()) continue;
            type = t;
            control = c;
            return true;
        }
    }
    return false;
}

} // namespace router_text

// --- PCP and NAT-PMP -----------------------------------------------------------------------

// Sends the request until an answer that fits comes back from the router: its size, or 0.
int Router::ask_router(const std::uint8_t* request, std::size_t size, std::uint8_t* answer, std::size_t capacity, int tries,
                       bool (*fits)(const std::uint8_t*, const std::uint8_t*, int)) {
    UdpSocket s;
    if (!s.open_at(c_.local_ip)) return 0;
    int wait_ms = 250;
    for (int i = 0; i < tries; ++i, wait_ms *= 2) {
        s.send_to(c_.router, request, size);
        for (const Time until = now_ms() + Time(wait_ms); now_ms() < until;) {
            if (stopped() || (closing_ && now_ms() >= until_)) return 0;
            s.wait(20);
            Address from;
            for (int n; (n = s.receive(from, answer, capacity)) >= 0;)
                if (from == c_.router && fits(request, answer, n)) return n;
        }
    }
    return 0;
}

bool Router::pcp(std::uint32_t lease) {
    std::uint8_t q[60] = {2, 1}, a[128];
    put32(q + 4, lease);
    put_mapped(q + 8, c_.local_ip);
    std::copy(pcp_nonce_.begin(), pcp_nonce_.end(), q + 24);
    q[36] = kUdp;
    put16(q + 40, inside_);
    put16(q + 42, outside_);
    put_mapped(q + 44, 0);
    ours_ = lease > 0;
    const int n = ask_router(q, sizeof q, a, sizeof a, 2, [](const std::uint8_t* r, const std::uint8_t* p, int size) {
        if (size >= 8 && p[0] == 0 && p[1] >= 128) return true;  // only speaks NAT-PMP
        if (size < 24 || p[0] != 2 || p[1] != (r[1] | 0x80)) return false;
        if (p[3] != 0) return size < 60 || std::memcmp(r + 24, p + 24, 12) == 0;
        return size >= 60 && std::memcmp(r + 24, p + 24, 12) == 0 && p[36] == kUdp && get16(p + 40) == get16(r + 40);
    });
    if (n < 60 || a[0] != 2 || a[3] != 0) {
        ours_ = ours_ && n == 0;  // no answer isn't a no
        return false;
    }
    if (lease == 0) return true;
    outside_ = std::uint16_t(get16(a + 42));
    granted_ = get32(a + 4);
    static constexpr std::uint8_t kV4[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
    outside_ip_ = std::memcmp(a + 44, kV4, 12) == 0 ? get32(a + 56) : 0;
    return outside_ != 0 && granted_ != 0;
}

bool Router::pmp_address() {
    const std::uint8_t q[2] = {0, 0};
    std::uint8_t a[64];
    const int n = ask_router(q, sizeof q, a, sizeof a, 2, [](const std::uint8_t*, const std::uint8_t* p, int size) {
        return size >= 4 && p[0] == 0 && p[1] == 128 && (get16(p + 2) != 0 || size >= 12);
    });
    if (n < 12 || get16(a + 2) != 0) return false;
    outside_ip_ = get32(a + 8);
    return true;
}

bool Router::pmp(std::uint32_t lease) {
    std::uint8_t q[12] = {0, 1}, a[64];
    put16(q + 4, inside_);
    put16(q + 6, lease ? outside_ : 0);
    put32(q + 8, lease);
    ours_ = lease > 0;
    const int n = ask_router(q, sizeof q, a, sizeof a, 2, [](const std::uint8_t* r, const std::uint8_t* p, int size) {
        return size >= 4 && p[0] == 0 && p[1] == 129 && (get16(p + 2) != 0 || (size >= 16 && get16(p + 8) == get16(r + 4)));
    });
    if (n < 16 || get16(a + 2) != 0) {
        ours_ = ours_ && n == 0;
        return false;
    }
    if (lease == 0) return true;
    outside_ = std::uint16_t(get16(a + 10));
    granted_ = get32(a + 12);
    return outside_ != 0 && granted_ != 0;
}

// --- UPnP ----------------------------------------------------------------------------------

bool Router::http(const std::string& request, std::uint16_t port, int& status, std::string& body) {
    std::uint32_t ip = 0;
    std::uint16_t ignored = 0;
    if (!c_.router.v4(ip, ignored)) return false;
    const Time until = closing_ ? until_ : now_ms() + 4000;
    return tcp_ask(address_v4(ip, port), request, kMostText,
                   [&](const std::string& got, bool closed) { return read_http(got, closed, status, body); },
                   [&] { return stopped() || now_ms() >= until; });
}

// Looks for the router with a multicast question. Only the router itself may answer, and only
// with an address of its own for the rest.
bool Router::find_upnp() {
    std::uint32_t ip = 0;
    std::uint16_t ignored = 0;
    UdpSocket s;
    if (!c_.router.v4(ip, ignored) || !s.open_at(c_.local_ip)) return false;
    std::string location;
    for (int i = 0; i < 2 && location.empty(); ++i) {
        for (const char* what : {"urn:schemas-upnp-org:device:InternetGatewayDevice:1", "urn:schemas-upnp-org:device:InternetGatewayDevice:2"}) {
            const std::string q = "M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: \"ssdp:discover\"\r\nMX: 1\r\nST: " +
                                  std::string(what) + "\r\n\r\n";
            s.send_to(c_.search, reinterpret_cast<const std::uint8_t*>(q.data()), q.size());
        }
        for (const Time until = now_ms() + 1500; now_ms() < until && location.empty();) {
            if (stopped()) return false;
            s.wait(20);
            Address from;
            std::uint8_t b[2048];
            for (int n; location.empty() && (n = s.receive(from, b, sizeof b)) >= 0;) {
                std::uint32_t who = 0;
                if (!from.v4(who, ignored) || who != ip) continue;
                const std::string text(reinterpret_cast<const char*>(b), std::size_t(n));
                if (text.rfind("HTTP/1.", 0) != 0 || text.find("InternetGatewayDevice") == std::string::npos) continue;
                std::uint16_t port = 0;
                std::string path;
                const std::string l = header(text, "location");
                if (router_text::split_url(l, ip, port, path)) location = l;
            }
        }
    }
    std::string path;
    if (location.empty() || !router_text::split_url(location, ip, http_port_, path)) return false;
    int status = 0;
    std::string xml, control;
    const std::string q = "GET " + path + " HTTP/1.1\r\nHost: " + text_v4(ip) + ":" + std::to_string(http_port_) + "\r\nConnection: close\r\n\r\n";
    if (!http(q, http_port_, status, xml) || status != 200 || !router_text::find_service(xml, service_, control)) return false;
    if (control.find("://") != std::string::npos) return router_text::split_url(control, ip, http_port_, control_);
    if (control[0] != '/') control = "/" + control;
    return router_text::split_url("http://" + text_v4(ip) + ":" + std::to_string(http_port_) + control, ip, http_port_, control_);
}

// One request to the service. False when it wasn't done: `code` is the router's reason, if any.
bool Router::soap(const char* action, const std::string& arguments, std::string& answer, int& code) {
    std::uint32_t ip = 0;
    std::uint16_t ignored = 0;
    c_.router.v4(ip, ignored);
    const std::string body = "<?xml version=\"1.0\"?>\r\n<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
                             "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body><u:" + std::string(action) +
                             " xmlns:u=\"" + service_ + "\">" + arguments + "</u:" + action + "></s:Body></s:Envelope>\r\n";
    const std::string q = "POST " + control_ + " HTTP/1.1\r\nHost: " + text_v4(ip) + ":" + std::to_string(http_port_) +
                          "\r\nContent-Type: text/xml; charset=\"utf-8\"\r\nSOAPAction: \"" + service_ + "#" + action +
                          "\"\r\nContent-Length: " + std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
    int status = 0;
    code = 0;
    if (!http(q, http_port_, status, answer)) return false;
    if (status == 200) return true;
    code = std::max(number(router_text::element(answer, "errorCode")), 1);
    return false;
}

bool Router::upnp_add(std::uint16_t outside, int& code) {
    outside_ = outside;
    ours_ = true;
    std::string answer;
    const bool ok = soap("AddPortMapping",
                         "<NewRemoteHost></NewRemoteHost><NewExternalPort>" + std::to_string(outside) +
                             "</NewExternalPort><NewProtocol>UDP</NewProtocol><NewInternalPort>" + std::to_string(inside_) +
                             "</NewInternalPort><NewInternalClient>" + text_v4(c_.local_ip) +
                             "</NewInternalClient><NewEnabled>1</NewEnabled><NewPortMappingDescription>" + kNamed +
                             "</NewPortMappingDescription><NewLeaseDuration>" + std::to_string(c_.lease_s) + "</NewLeaseDuration>",
                         answer, code);
    if (code) ours_ = false;  // a clear no
    return ok;
}

bool Router::upnp_open() {
    std::string answer;
    int code = 0;
    if (soap("GetExternalIPAddress", "", answer, code) &&
        !parse_v4(router_text::element(answer, "NewExternalIPAddress"), outside_ip_))
        outside_ip_ = 0;
    std::uint16_t outside = inside_;
    for (int i = 0; i < 4 && !stopped(); ++i) {
        // Is that port in use already? Some routers would give it to us all the same.
        if (soap("GetSpecificPortMappingEntry",
                 "<NewRemoteHost></NewRemoteHost><NewExternalPort>" + std::to_string(outside) +
                     "</NewExternalPort><NewProtocol>UDP</NewProtocol>",
                 answer, code)) {
            const bool here = router_text::element(answer, "NewInternalClient") == text_v4(c_.local_ip) &&
                              number(router_text::element(answer, "NewInternalPort")) == int(inside_);
            const std::string enabled = router_text::element(answer, "NewEnabled");
            if (here && enabled != "0" && router_text::element(answer, "NewPortMappingDescription") != kNamed) {
                // The player's own forwarding: it does, and isn't ours to touch.
                outside_ = outside;
                ours_ = false;
                granted_ = 0;
                return true;
            }
            if (!here) {
                outside = std::uint16_t(20000 + random_number() % 40000);
                continue;
            }
        }
        if (stopped()) return false;
        if (upnp_add(outside, code)) {
            granted_ = c_.lease_s;
            return true;
        }
        if (code != 718) return false;  // 718: taken. Others: no, or not for a limited time only.
        outside = std::uint16_t(20000 + random_number() % 40000);
    }
    return false;
}

// --- All of them ---------------------------------------------------------------------------

bool Router::open(std::uint16_t port) {
    how_ = How::None;
    inside_ = outside_ = port;
    outside_ip_ = granted_ = 0;
    const std::uint64_t a = random_number(), b = random_number();
    std::memcpy(pcp_nonce_.data(), &a, 8);
    std::memcpy(pcp_nonce_.data() + 8, &b, 4);
    // Stopped half way, close() still has to know what was asked of whom.
    how_ = How::Pcp;
    if (pcp(c_.lease_s)) return true;
    if (stopped()) return false;
    how_ = How::Pmp;
    outside_ = port;
    ours_ = false;
    if (pmp_address() && pmp(c_.lease_s)) return true;
    if (stopped()) return false;
    how_ = How::Upnp;
    outside_ = port;
    outside_ip_ = 0;
    ours_ = false;
    if (find_upnp() && upnp_open()) return true;
    if (stopped()) return false;
    how_ = How::None;
    return false;
}

bool Router::renew() {
    int code = 0;
    switch (how_) {
    case How::Pcp: return pcp(c_.lease_s);
    case How::Pmp: return pmp(c_.lease_s);
    case How::Upnp: return granted_ == 0 || upnp_add(outside_, code);
    default: return false;
    }
}

void Router::close() {
    if (!ours_) return;
    closing_ = true;
    until_ = now_ms() + 1000;
    if (how_ == How::Pcp) pcp(0);
    if (how_ == How::Pmp) pmp(0);
    if (how_ == How::Upnp && !control_.empty()) {
        std::string answer;
        int code = 0;
        soap("DeletePortMapping",
             "<NewRemoteHost></NewRemoteHost><NewExternalPort>" + std::to_string(outside_) +
                 "</NewExternalPort><NewProtocol>UDP</NewProtocol>",
             answer, code);
    }
    closing_ = false;
    ours_ = false;
    how_ = How::None;
}

Router::Answers Router::ask() {
    Answers a;
    a.pmp = pmp_address();
    a.ip = outside_ip_;
    a.upnp = find_upnp();
    std::string answer;
    int code = 0;
    if (a.upnp && soap("GetExternalIPAddress", "", answer, code) && a.ip == 0 &&
        !parse_v4(router_text::element(answer, "NewExternalIPAddress"), a.ip))
        a.ip = 0;
    return a;
}

} // namespace offroad::net
