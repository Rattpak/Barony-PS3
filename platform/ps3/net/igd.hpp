#pragma once
#include "lan.h"
#include <string>
#include <string_view>

// Pure wire format for the optional Barony host lease. The worker owns all
// sockets. An Endpoint never carries a host: only the console's configured
// gateway may receive the description GET or a control POST.
namespace barony::igd {
struct Endpoint { unsigned port = 0; std::string path; };
struct Service { Endpoint endpoint; std::string type; };

namespace detail {
using View = std::string_view;
inline View trim(View s) {
    const auto first = s.find_first_not_of(" \r\n\t");
    return first == View::npos ? View{} : s.substr(first, s.find_last_not_of(" \r\n\t") + 1 - first);
}
inline bool equalAscii(View a, View b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        const char c = a[i];
        if ((c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c) != b[i]) return false;
    }
    return true;
}
inline bool decimal(View s, unsigned limit, unsigned& n) {
    if (s.empty() || s.size() > 5 || (s.size() > 1 && s[0] == '0')) return false;
    n = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
        n = 10 * n + (c - '0');
    }
    return n <= limit;
}
inline bool address(View s) {
    for (unsigned i = 0; i < 4; ++i) {
        const auto dot = s.find('.');
        unsigned n;
        if (!decimal(s.substr(0, dot), 255, n) ||
            (!i && (!n || n == 127 || n >= 224))) return false;
        if (i == 3) return dot == View::npos;
        if (dot == View::npos) return false;
        s.remove_prefix(dot + 1);
    }
    return false;
}
inline bool validPath(View path) {
    if (path.empty() || path[0] != '/' || path.substr(0, 2) == "//" || path.size() > 1024)
        return false;
    for (unsigned char c : path) {
        if (c < 33 || c > 126 || c == '\\' || c == '#' || c == '@' || c == '<' || c == '>')
            return false;
    }
    return true;
}
inline bool endpoint(View url, View gateway, const Endpoint* base, Endpoint& out) {
    if (url.empty() || url.size() > 1024 || !address(gateway)) return false;
    unsigned port = 80;
    std::string path;
    if (equalAscii(url.substr(0, 7), "http://")) {
        url.remove_prefix(7);
        const auto n = url.find_first_of("/?");
        const auto authority = url.substr(0, n);
        const auto colon = authority.find(':');
        if (authority.substr(0, colon) != gateway) return false;
        if (colon != View::npos && (!decimal(authority.substr(colon + 1), 65535, port) || !port))
            return false;
        if (n == View::npos) path = "/";
        else {
            if (url[n] == '?') path = "/";
            path += url.substr(n);
        }
    } else {
        if (!base || !base->port || base->port > 65535 || !validPath(base->path)) return false;
        port = base->port;
        if (url.front() != '/') {
            if (url.substr(0, url.find_first_of("/?")).find(':') != View::npos) return false;
            path = base->path.substr(0, base->path.find('?'));
            if (url.front() != '?') path.resize(path.rfind('/') + 1);
        }
        path += url;
    }
    if (!validPath(path)) return false;
    // Resolve ./ and ../ in relative control URLs without modifying queries.
    std::string normalized;
    const auto query = path.find('?');
    View rest = View(path).substr(0, query);
    while (!rest.empty()) {
        const auto next = rest.find('/', 1);
        const auto piece = rest.substr(0, next);
        if (piece == "/..") {
            if (!normalized.empty()) normalized.resize(normalized.rfind('/'));
        } else if (piece != "/.") normalized += piece;
        if (next == View::npos) {
            if (piece == "/." || piece == "/..") normalized += '/';
            break;
        }
        rest.remove_prefix(next);
    }
    if (query != std::string::npos) normalized += path.substr(query);
    if (!validPath(normalized)) return false;
    out = {port, normalized};
    return true;
}

inline int rank(View type) {
    if (type == "urn:schemas-upnp-org:service:WANIPConnection:2") return 3;
    if (type == "urn:schemas-upnp-org:service:WANIPConnection:1") return 2;
    if (type == "urn:schemas-upnp-org:service:WANPPPConnection:1") return 1;
    return 0;
}
inline std::string decode(View v) {
    if (v.size() > 1024) return {};
    std::string s;
    while (!v.empty()) {
        const auto n = v.find('&');
        s += v.substr(0, n);
        if (n == View::npos) break;
        v.remove_prefix(n);
        const auto end = v.find(';');
        if (end == View::npos) return {};
        const auto entity = v.substr(0, end + 1);
        if (entity == "&amp;") s += '&';
        else if (entity == "&lt;") s += '<';
        else if (entity == "&gt;") s += '>';
        else if (entity == "&quot;") s += '"';
        else if (entity == "&apos;") s += '\'';
        else return {};
        v.remove_prefix(end + 1);
    }
    return s;
}

// Walk bounded IGD/SOAP documents once. Match qualified opening and closing
// names, but compare fields by local name. No DTDs or external entities.
template<class Visit>
bool walk(View xml, Visit visit) {
    if (xml.size() > 128 * 1024 || xml.find('\0') != View::npos) return false;
    if (xml.substr(0, 3) == "\xef\xbb\xbf") xml.remove_prefix(3);
    View stack[40];
    unsigned depth = 0;
    bool root = false, leaf = false;
    while (!xml.empty()) {
        const auto at = xml.find('<');
        const auto value = trim(xml.substr(0, at));
        if (!depth && !value.empty()) return false;
        if (at == View::npos) break;
        xml.remove_prefix(at);
        const bool comment = xml.substr(0, 4) == "<!--";
        if (comment || xml.substr(0, 2) == "<?") {
            const auto end = xml.find(comment ? "-->" : "?>", comment ? 4 : 2);
            if (end == View::npos) return false;
            xml.remove_prefix(end + (comment ? 3 : 2));
            leaf = false;
            continue;
        }
        const auto end = xml.find('>');
        if (end == View::npos) return false;
        auto token = trim(xml.substr(1, end - 1));
        xml.remove_prefix(end + 1);
        if (token.empty() || token.front() == '!' || token.find('<') != View::npos) return false;
        const bool closing = token.front() == '/', empty = token.back() == '/';
        if (closing && empty) return false;
        if (closing) token.remove_prefix(1);
        if (empty) token.remove_suffix(1);
        const auto full = token.substr(0, token.find_first_of(" \r\n\t"));
        if (full.empty() || full.size() > 128) return false;
        const auto name = full.substr(full.rfind(':') + 1);
        if (closing) {
            if (!depth || token != stack[depth - 1]) return false;
        } else {
            if (depth == 40 || (!depth && root)) return false;
            root = true;
            stack[depth++] = full;
            leaf = true;
            if (!visit(name, depth, true, View{})) return false;
        }
        if (closing || empty) {
            // Never mistake a suffix after a comment or a nested element
            // for the complete owner description of an existing lease.
            if (!visit(name, depth, false, empty || !leaf ? View{} : value)) return false;
            leaf = false;
            --depth;
        }
    }
    return root && !depth;
}
} // namespace detail

inline std::string search(const std::string& gateway) {
    if (!detail::address(gateway)) return {};
    return "M-SEARCH * HTTP/1.1\r\nHOST: " + gateway + ":1900\r\n"
           "MAN: \"ssdp:discover\"\r\nMX: 1\r\n"
           "ST: urn:schemas-upnp-org:device:InternetGatewayDevice:1\r\n\r\n";
}

inline bool location(const std::string& ssdp, const std::string& gateway, Endpoint& out) {
    using namespace detail;
    if (ssdp.size() > 8192 || ssdp.find('\0') != std::string::npos) return false;
    View input = ssdp, url;
    const auto end = input.find('\n');
    if (end == View::npos) return false;
    auto status = trim(input.substr(0, end));
    if ((status.substr(0, 12) != "HTTP/1.1 200" && status.substr(0, 12) != "HTTP/1.0 200") ||
        (status.size() > 12 && status[12] != ' ')) return false;
    input.remove_prefix(end + 1);
    while (!input.empty()) {
        const auto lineEnd = input.find('\n');
        if (lineEnd == View::npos) return false;
        const auto line = trim(input.substr(0, lineEnd));
        if (line.empty()) return endpoint(url, gateway, nullptr, out);
        input.remove_prefix(lineEnd + 1);
        const auto sep = line.find(':');
        if (sep == View::npos) return false;
        if (equalAscii(trim(line.substr(0, sep)), "location")) {
            if (!url.empty()) return false;
            url = trim(line.substr(sep + 1));
            if (url.empty()) return false;
        }
    }
    return false;
}

inline bool service(const std::string& xml, const std::string& gateway,
                    const Endpoint& location, Service& out) {
    using namespace detail;
    Endpoint base = location;
    View type, url, winner, control;
    unsigned level = 0;
    bool hasBase = false, hasType = false, hasUrl = false;
    const bool ok = walk(xml, [&](View name, unsigned depth, bool start, View value) {
        if (name == "service") {
            if (start) {
                if (level) return false;
                level = depth;
                type = url = {};
                hasType = hasUrl = false;
            } else {
                if (!url.empty() && rank(type) > rank(winner)) {
                    winner = type;
                    control = url;
                }
                level = 0;
            }
        } else if (!start && level && depth == level + 1) {
            if (name == "serviceType") {
                if (hasType) return false;
                hasType = true;
                type = value;
            }
            if (name == "controlURL") {
                if (hasUrl) return false;
                hasUrl = true;
                url = value;
            }
        } else if (!start && name == "URLBase") {
            if (hasBase || (!value.empty() && !endpoint(decode(value), gateway, nullptr, base))) return false;
            hasBase = true;
        }
        return true;
    });
    Endpoint target;
    if (!ok || !rank(winner) || !endpoint(decode(control), gateway, &base, target)) return false;
    out = {target, std::string(winner)};
    return true;
}

inline std::string field(const std::string& xml, const std::string& name) {
    using namespace detail;
    View result;
    bool seen = false;
    const bool ok = walk(xml, [&](View key, unsigned, bool start, View value) {
        if (!start && key == name) {
            if (seen) return false;
            seen = true;
            result = value;
        }
        return true;
    });
    return ok ? decode(result) : std::string{};
}

inline std::string request(const Service& service, const std::string& gateway,
                           const std::string& action, const std::string& local,
                           unsigned port, const std::string& label, unsigned lease) {
    const auto& target = service.endpoint;
    if (!detail::address(gateway) || !detail::rank(service.type) ||
        !target.port || target.port > 65535 || !detail::validPath(target.path)) return {};
    const bool add = action == "AddPortMapping";
    std::string args;
    if (action != "GetExternalIPAddress") {
        if (!add && action != "GetSpecificPortMappingEntry" && action != "DeletePortMapping")
            return {};
        if (!barony_lan_port(port)) return {};
        const auto number = std::to_string(port);
        args = "<NewRemoteHost></NewRemoteHost><NewExternalPort>" + number +
            "</NewExternalPort><NewProtocol>UDP</NewProtocol>";
        if (add) {
            if (!detail::address(local) || local == gateway || label.empty() || label.size() > 64 ||
                !lease || lease > 86400) return {};
            std::string description;
            for (unsigned char c : label) {
                if (c < 32 || c > 126) return {};
                if (c == '&') description += "&amp;";
                else if (c == '<') description += "&lt;";
                else if (c == '>') description += "&gt;";
                else description += char(c);
            }
            args += "<NewInternalPort>" + number + "</NewInternalPort><NewInternalClient>" + local +
                "</NewInternalClient><NewEnabled>1</NewEnabled><NewPortMappingDescription>" +
                description + "</NewPortMappingDescription><NewLeaseDuration>" +
                std::to_string(lease) + "</NewLeaseDuration>";
        }
    }
    const std::string body = "<?xml version=\"1.0\"?>"
        "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
        "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body><u:" +
        action + " xmlns:u=\"" + service.type + "\">" + args + "</u:" + action +
        "></s:Body></s:Envelope>";
    return "POST " + target.path + " HTTP/1.0\r\nHost: " + gateway + ":" +
        std::to_string(target.port) + "\r\nContent-Type: text/xml; charset=\"utf-8\"\r\nSOAPAction: \"" +
        service.type + "#" + action + "\"\r\nContent-Length: " + std::to_string(body.size()) +
        "\r\nConnection: close\r\n\r\n" + body;
}
} // namespace barony::igd
