// Offline wire fixtures only. No socket, router, or network settings needed.
#include "platform/ps3/net/igd.hpp"
#include <cstdio>
#include <cstdlib>
#include <string>

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #expr); std::abort(); } } while (0)
using namespace barony::igd;
using std::string;

static const string gateway = "192.168.0.1", console = "192.168.0.46";
static const string ip1 = "urn:schemas-upnp-org:service:WANIPConnection:1";
static const string ip2 = "urn:schemas-upnp-org:service:WANIPConnection:2";
static const string ppp = "urn:schemas-upnp-org:service:WANPPPConnection:1";

static string reply(const string& url) {
    return "HTTP/1.1 200 OK\r\nCACHE-CONTROL: max-age=120\r\nLoCaTiOn:\t" + url +
        " \r\nST: urn:schemas-upnp-org:device:InternetGatewayDevice:1\r\n\r\n";
}

static string entry(const string& type, const string& url) {
    return "<d:service><d:serviceType>" + type + "</d:serviceType><d:controlURL>" +
        url + "</d:controlURL></d:service>";
}

static void discovery() {
    CHECK(search(gateway) == "M-SEARCH * HTTP/1.1\r\nHOST: 192.168.0.1:1900\r\n"
        "MAN: \"ssdp:discover\"\r\nMX: 1\r\n"
        "ST: urn:schemas-upnp-org:device:InternetGatewayDevice:1\r\n\r\n");
    for (auto bad : {"", "192.168.0", "256.1.2.3", "10.0.0.01", "127.0.0.1",
                    "239.255.255.250", "255.255.255.255", "0.0.0.0", "router", "10.0.0.1\r\nx"})
        CHECK(search(bad).empty());
    Endpoint target;
    CHECK(location(reply("HTTP://" + gateway + ":49152/igd/root.xml"), gateway, target));
    CHECK(target.port == 49152 && target.path == "/igd/root.xml");
    CHECK(location("HTTP/1.0 200 OK\nlocation: http://" + gateway + "\n\n", gateway, target));
    CHECK(target.port == 80 && target.path == "/");
    const auto good = "http://" + gateway + "/igd.xml";
    CHECK(!location("HTTP/1.1 302 Found\r\nLocation: " + good + "\r\n\r\n", gateway, target));
    CHECK(!location("HTTP/1.1 200 OK\r\nLocation: " + good, gateway, target));
    CHECK(!location(reply(good + "\r\nLocation: " + good), gateway, target));
    CHECK(!location(reply(good + string(9000, 'a')), gateway, target));
    CHECK(!location(reply("/description.xml"), gateway, target));
    CHECK(!location(reply("http://" + gateway + ":0/"), gateway, target));
    CHECK(!location(reply("http://" + gateway + ":65536/"), gateway, target));
    for (auto bad : {"https://192.168.0.1/x", "http://user@192.168.0.1/x",
                    "http://192.168.0.1@10.0.0.1/x", "http://192.168.0.11/x", "http://router/x",
                    "http://192.168.0.1/\\other", "http://192.168.0.1/abc def",
                    "http://192.168.0.1/a#bad", "//10.0.0.1/x", "file:///bad"}) {
        CHECK(!location(reply(bad), gateway, target));
        Service x;
        CHECK(!service(entry(ip1, bad), gateway, {80, "/root"}, x));
    }
}

static void descriptions() {
    const Endpoint doc{49152, "/router/descriptions/root.xml?version=1"};
    Service result;
    const auto xml = "<?xml version='1.0'?><d:root xmlns:d='urn:schemas-upnp-org:device-1-0'>"
        "<d:device><d:serviceList><!-- <service>ignored</service> -->" +
        entry("urn:schemas-upnp-org:service:WANCommonInterfaceConfig:1", "/unused") +
        entry(ppp, "/ppp") + entry(ip1, "/ip1") + entry(ip2, "../api/./wan?a=1&amp;b=2") +
        "</d:serviceList></d:device></d:root>";
    CHECK(service(xml, gateway, doc, result));
    CHECK(result.type == ip2 && result.endpoint.port == 49152);
    CHECK(result.endpoint.path == "/router/api/wan?a=1&b=2");
    CHECK(service("<root><URLBase>http://192.168.0.1:5000/path/</URLBase>" +
        entry(ppp, "command") + "</root>", gateway, doc, result));
    CHECK(result.type == ppp && result.endpoint.port == 5000 && result.endpoint.path == "/path/command");
    CHECK(service(entry(ip1, "/absolute"), gateway, doc, result));
    CHECK(result.type == ip1 && result.endpoint.port == 49152 && result.endpoint.path == "/absolute");
    CHECK(service(entry(ip1, "http://192.168.0.1:5001/control"), gateway, doc, result));
    CHECK(result.endpoint.port == 5001 && result.endpoint.path == "/control");
    CHECK(!service(entry(ip1 + "0", "/other"), gateway, doc, result));
    CHECK(!service("<root><URLBase>http://10.0.0.1/</URLBase>" +
        entry(ip1, "/a") + "</root>", gateway, doc, result));
    CHECK(!service("<root><service><serviceType>" + ip1 +
        "</serviceType></service><service><controlURL>/cross</controlURL></service></root>",
        gateway, doc, result));
    CHECK(!service(entry(ip1, "bad&#10;path"), gateway, doc, result));
    CHECK(!service(entry(ip1, "/one</d:controlURL><d:controlURL>/two"), gateway, doc, result));
    CHECK(!service(xml.substr(0, xml.size() - 4), gateway, doc, result));
    CHECK(!service("<!DOCTYPE root>" + xml, gateway, doc, result));
}

static void responses() {
    const string reply = "<?xml version='1.0'?><s:Envelope xmlns:s='http://schemas.xmlsoap.org/soap/envelope/'>"
        "<s:Body><u:GetSpecificPortMappingEntryResponse xmlns:u='" + ip1 + "'>"
        "<u:NewInternalClient> 192.168.0.46 </u:NewInternalClient>"
        "<u:NewInternalPort>57165</u:NewInternalPort>"
        "<u:NewPortMappingDescription>Barony &amp; PS3</u:NewPortMappingDescription>"
        "<u:NewLeaseDuration>1800</u:NewLeaseDuration><NewEnabled>1</NewEnabled>"
        "</u:GetSpecificPortMappingEntryResponse></s:Body></s:Envelope>";
    CHECK(field(reply, "NewInternalClient") == console);
    CHECK(field(reply, "NewInternalPort") == "57165");
    CHECK(field(reply, "NewPortMappingDescription") == "Barony & PS3");
    CHECK(field(reply, "NewLeaseDuration") == "1800");
    CHECK(field(reply, "NewEnabled") == "1");
    CHECK(field(reply, "errorCode").empty());
    CHECK(field("<s:Fault><detail><UPnPError><e:errorCode>714</e:errorCode></UPnPError>"
        "</detail></s:Fault>", "errorCode") == "714");
    CHECK(field("<u:GetExternalIPAddressResponse><u:NewExternalIPAddress>203.0.113.7"
        "</u:NewExternalIPAddress></u:GetExternalIPAddressResponse>", "NewExternalIPAddress") == "203.0.113.7");
    CHECK(field("<r><x>1</x><x>2</x></r>", "x").empty());
    CHECK(field("<x>other<y/>Barony</x>", "x").empty());
    CHECK(field("<x>other<!--note-->Barony</x>", "x").empty());
    CHECK(field("<r><x>1</y></r>", "x").empty());
    CHECK(field("<x>&unsupported;</x>", "x").empty());
    CHECK(field("<x>" + string(131073, 'x') + "</x>", "x").empty());
    string deep = "<x>1</x>";
    for (unsigned i = 0; i < 50; ++i) deep = "<p>" + deep + "</p>";
    CHECK(field(deep, "x").empty());
}

static void actions() {
    const Service igd{{49152, "/control/main"}, ip1};
    for (string action : {"AddPortMapping", "DeletePortMapping", "GetSpecificPortMappingEntry",
                          "GetExternalIPAddress"}) {
        auto req = request(igd, gateway, action, console, 57165, "Barony <PS3> & test", 1800);
        const auto cut = req.find("\r\n\r\n");
        CHECK(cut != string::npos);
        const auto body = req.substr(cut + 4);
        CHECK(req.substr(0, cut + 4) ==
            "POST /control/main HTTP/1.0\r\nHost: 192.168.0.1:49152\r\n"
            "Content-Type: text/xml; charset=\"utf-8\"\r\nSOAPAction: \"" + ip1 + "#" +
            action + "\"\r\nContent-Length: " + std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n");
        CHECK(body.find("<u:" + action + " xmlns:u=\"" + ip1 + "\">") != string::npos);
        if (action == "GetExternalIPAddress") {
            CHECK(body.find("<New") == string::npos);
        } else {
            CHECK(field(body, "NewExternalPort") == "57165");
            CHECK(field(body, "NewProtocol") == "UDP");
        }
        if (action == "AddPortMapping") {
            CHECK(field(body, "NewInternalPort") == "57165");
            CHECK(field(body, "NewInternalClient") == console);
            CHECK(field(body, "NewEnabled") == "1");
            CHECK(field(body, "NewPortMappingDescription") == "Barony <PS3> & test");
            CHECK(field(body, "NewLeaseDuration") == "1800");
        } else CHECK(body.find("NewInternalClient") == string::npos);
    }
    for (unsigned port : {0, 80, 1023, 57168, 57169, 57170, 57172, 65536})
        CHECK(request(igd, gateway, "AddPortMapping", console, port, "Barony", 3600).empty());
    CHECK(request(igd, gateway, "AddPortMapping", console, 57165, "Barony", 0).empty());
    CHECK(request(igd, gateway, "AddPortMapping", gateway, 57165, "Barony", 900).empty());
    CHECK(request(igd, gateway, "OtherAction", console, 57165, "Barony", 900).empty());
    CHECK(request({{80, "/a\r\nx"}, ip1}, gateway, "GetExternalIPAddress", "", 0, "", 0).empty());
    CHECK(request({{80, "/a"}, ip1 + "\r\nx"}, gateway, "GetExternalIPAddress", "", 0, "", 0).empty());
}

int main() {
    discovery();
    descriptions();
    responses();
    actions();
    std::puts("PASS IGD unicast discovery, gateway URLs, WAN services, SOAP fields and limited UDP lease");
}
