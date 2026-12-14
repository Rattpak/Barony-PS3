// Offline scripted gateway. An unexpected read or write fails immediately.
#include "platform/ps3/net/lease.hpp"
#include <cstdio>
#include <cstdlib>
#include <deque>

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #expr); std::abort(); } } while (0)
using barony::mapping::Lease;
using barony::mapping::Result;
using std::string;

static const string console = "192.168.2.8", router = "192.168.2.1";
static const string label = "Barony PS3-1F34";
static constexpr unsigned port = 57165;
static const string inspect = "GetSpecificPortMappingEntry", add = "AddPortMapping";
static const string removePort = "DeletePortMapping", external = "GetExternalIPAddress";
static const string ssdp = "HTTP/1.1 200 OK\r\nLocation: http://192.168.2.1:49152/root.xml\r\n\r\n";
static const string xml = "<root><device><serviceList><service><serviceType>"
    "urn:schemas-upnp-org:service:WANIPConnection:2</serviceType>"
    "<controlURL>http://192.168.2.1:5000/control</controlURL></service></serviceList></device></root>";

static string envelope(const string& payload) {
    return "<s:Envelope xmlns:s='http://schemas.xmlsoap.org/soap/envelope/'><s:Body>" +
           payload + "</s:Body></s:Envelope>";
}
static string fault(unsigned code) {
    return envelope("<s:Fault><detail><UPnPError><e:errorCode>" + std::to_string(code) +
                    "</e:errorCode></UPnPError></detail></s:Fault>");
}
static string entry(string seconds = "599", string owner = label, string ip = console,
                    string internal = "57165", string enabled = "1") {
    return envelope("<u:GetSpecificPortMappingEntryResponse><u:NewInternalClient>" + ip +
        "</u:NewInternalClient><NewInternalPort>" + internal + "</NewInternalPort>"
        "<NewPortMappingDescription>" + owner + "</NewPortMappingDescription>"
        "<NewEnabled>" + enabled + "</NewEnabled><NewLeaseDuration>" + seconds +
        "</NewLeaseDuration></u:GetSpecificPortMappingEntryResponse>");
}
static const string added = envelope("<u:AddPortMappingResponse/>");
static const string deleted = envelope("<u:DeletePortMappingResponse/>");
struct Exchange { string action, reply; };
static std::deque<Exchange> script;
static string take(const string& action) {
    CHECK(!script.empty() && action == script.front().action);
    const auto reply = script.front().reply;
    script.pop_front();
    return reply;
}
static void discover() {
    CHECK(script.empty());
    script = {{"M-SEARCH", ssdp}, {"GET", xml}};
}
static void openLease(Lease& lease, const string& seconds = "599") {
    discover();
    script.insert(script.end(), {{inspect, fault(714)}, {add, added}, {inspect, entry(seconds)}});
    CHECK(lease.acquire() == Result::Active && script.empty());
    CHECK(std::to_string(lease.seconds()) == seconds);
}

namespace barony::gateway {
string query(const string& local, const string& gateway, const string& request, unsigned timeoutMs) {
    CHECK(local == console && gateway == router && timeoutMs == 1500);
    CHECK(request == igd::search(router));
    return take("M-SEARCH");
}
string http(const string& local, const string& gateway, unsigned remotePort,
            const string& request, unsigned timeoutMs) {
    CHECK(local == console && gateway == router && timeoutMs == 1500);
    if (remotePort == 49152) {
        CHECK(request == "GET /root.xml HTTP/1.0\r\nHost: 192.168.2.1:49152\r\nConnection: close\r\n\r\n");
        return take("GET");
    }
    CHECK(remotePort == 5000 && !script.empty());
    const auto action = script.front().action;
    const igd::Service service{{5000, "/control"}, "urn:schemas-upnp-org:service:WANIPConnection:2"};
    CHECK(!request.empty() && request == igd::request(service, router, action, console, port, label, 600));
    return take(action);
}
} // namespace barony::gateway

static void lifecycle() {
    std::atomic<bool> cancel{true};
    Lease cancelled(console, router, port, label, &cancel);
    CHECK(cancelled.acquire() == Result::Unavailable && script.empty());
    cancel = false;
    openLease(cancelled);
    cancel = true;
    CHECK(cancelled.renew() == Result::Unavailable && script.empty());
    script = {{inspect, entry()}, {removePort, deleted}};
    cancelled.release();
    CHECK(script.empty());
    Lease lease(console, router, port, label);
    CHECK(!lease.seconds() && lease.external().empty() && lease.renew() == Result::Unavailable);
    lease.release();
    openLease(lease);
    script = {{external, envelope("<u:GetExternalIPAddressResponse><NewExternalIPAddress>203.0.113.5"
                                  "</NewExternalIPAddress></u:GetExternalIPAddressResponse>")},
              {external, fault(501)}, {external, ""}};
    CHECK(lease.external() == "203.0.113.5");
    CHECK(lease.external().empty() && lease.external().empty() && script.empty());
    script = {{inspect, entry("290", label, console, "57165", "true")}, {add, added},
              {inspect, entry("3600")}, {inspect, entry("247")}, {removePort, deleted}};
    CHECK(lease.renew() == Result::Active && lease.seconds() == 3600);
    lease.release();
    CHECK(script.empty() && !lease.seconds() && lease.external().empty());
    lease.release();
}

static void discoveryErrors() {
    Lease lease(console, router, port, label);
    CHECK(Lease(console, router, 57168, label).acquire() == Result::Unavailable);
    CHECK(Lease(console, router, port, "bad\nlabel").acquire() == Result::Unavailable);
    CHECK(Lease(console, console, port, label).acquire() == Result::Unavailable);
    script = {{"M-SEARCH", ""}};
    CHECK(lease.acquire() == Result::Unavailable && script.empty());
    script = {{"M-SEARCH", "HTTP/1.1 200 OK\r\nLocation: http://192.168.2.2/root.xml\r\n\r\n"}};
    CHECK(lease.acquire() == Result::Unavailable && script.empty());
    script = {{"M-SEARCH", ssdp}, {"GET", "<root/>"}};
    CHECK(lease.acquire() == Result::Unavailable && script.empty());
}

static void noClobber() {
    for (const auto& other : {entry("200", "Another game"), entry("200", label, "192.168.2.9"),
                              entry("200", label, console, "57166"), entry("200", label, console, "57165", "0"),
                              entry("200", "other<!--prefix-->" + label),
                              entry("200", label + "</NewPortMappingDescription><NewPortMappingDescription>" + label)}) {
        Lease lease(console, router, port, label);
        discover();
        script.push_back({inspect, other});
        CHECK(lease.acquire() == Result::Busy);
        lease.release();
        openLease(lease);
        script = {{inspect, other}};
        CHECK(lease.renew() == Result::Busy && !lease.seconds() && script.empty());
        lease.release();
        openLease(lease);
        script = {{inspect, other}};
        lease.release();
        CHECK(script.empty());
    }
    for (const auto& reply : {entry(), entry("0"), fault(501), string{}, string("<errorCode>714</errorCode>"),
                              envelope("<r><errorCode>714</errorCode></r>"),
                              envelope("<s:Fault><errorCode>714</errorCode></s:Fault><u:Other/>")}) {
        Lease lease(console, router, port, label);
        discover();
        script.push_back({inspect, reply});
        CHECK(lease.acquire() != Result::Active && !lease.seconds());
        lease.release();
        CHECK(script.empty());
    }
}

static void failedAdd() {
    for (const auto code : {718, 725, 501}) {
        Lease lease(console, router, port, label);
        discover();
        script.insert(script.end(), {{inspect, fault(714)}, {add, fault(code)}});
        CHECK(lease.acquire() == (code == 718 ? Result::Busy : Result::Unavailable));
        lease.release();
        CHECK(script.empty());
    }
    for (auto seconds : {"", "0", "-1", "3601", "600s", "9999999999"}) {
        Lease lease(console, router, port, label);
        discover();
        script.insert(script.end(), {{inspect, fault(714)}, {add, added}, {inspect, entry(seconds)}});
        CHECK(lease.acquire() == Result::Unavailable && !lease.seconds() && script.empty());
        script = {{inspect, entry(seconds)}, {removePort, deleted}};
        lease.release();
        CHECK(script.empty());
    }
    Lease lease(console, router, port, label);
    discover();
    script.insert(script.end(), {{inspect, fault(714)}, {add, ""}});
    CHECK(lease.acquire() == Result::Unavailable && script.empty());
    script = {{inspect, entry()}, {removePort, deleted}};
    lease.release();
    CHECK(script.empty());
    discover();
    script.insert(script.end(), {{inspect, fault(714)}, {add, added}, {inspect, entry("60", "Other")}});
    CHECK(lease.acquire() == Result::Busy);
    lease.release();
    CHECK(script.empty());
}

static void failedRenewal() {
    Lease lease(console, router, port, label);
    openLease(lease, "1");
    script = {{inspect, fault(714)}};
    CHECK(lease.renew() == Result::Unavailable && !lease.seconds() && script.empty());
    lease.release();
    openLease(lease);
    script = {{inspect, entry("0")}};
    CHECK(lease.renew() == Result::Unavailable && !lease.seconds() && script.empty());
    script = {{inspect, entry("1", "Other")}};
    lease.release();
    openLease(lease);
    script = {{inspect, entry("300")}, {add, added}, {inspect, entry("601", "Other")}};
    CHECK(lease.renew() == Result::Busy && !lease.seconds() && script.empty());
    lease.release();
    openLease(lease);
    script = {{inspect, entry("300")}, {add, fault(725)}};
    CHECK(lease.renew() == Result::Unavailable && !lease.seconds() && script.empty());
    script = {{inspect, ""}};
    lease.release();
    CHECK(script.empty());
}

int main() {
    lifecycle();
    discoveryErrors();
    noClobber();
    failedAdd();
    failedRenewal();
    std::puts("PASS offline IGD lease discovery, no-clobber, finite UDP mapping, renewal and cleanup");
}
