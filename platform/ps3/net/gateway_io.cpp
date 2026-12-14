#include "gateway_io.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string_view>

#ifndef BARONY_GATEWAY_IO_TEST
#include <sys/systime.h>
extern "C" {
#include "barony_sockets.h"
}
#endif

namespace barony::gateway {
namespace {
using View = std::string_view;
constexpr size_t maxHeader = 8192;
constexpr size_t maxBody = 128 * 1024;

// No blocking connect, resolver, or per-packet timeout. A router returning
// one byte at a time still gets just one time budget for the whole exchange.
struct Deadline {
    int64_t end;
    explicit Deadline(unsigned ms) : end(sysGetSystemTime() + std::min(ms, 1500u) * 1000u) {}
    bool active() const { return sysGetSystemTime() < end; }
    bool pause() const {
        const int64_t now = sysGetSystemTime();
        if (now >= end) return false;
        sysUsleep(std::min<int64_t>(end - now, 2000));
        return active();
    }
    bool retry() const {
        const int error = net_errno;
        return (error == NET_EWOULDBLOCK || error == NET_EINTR) && pause();
    }
};

bool address(sockaddr_in& out, const std::string& ip, unsigned port) {
    if (ip.size() > 15 || ip.find('\0') != std::string::npos || port > 65535) return false;
    out.sin_len = sizeof(out);
    out.sin_family = AF_INET;
    out.sin_port = port; // PPU is big endian.
    out.sin_addr.s_addr = barony_game_ip(ip.c_str());
    return out.sin_addr.s_addr != INADDR_NONE;
}

struct Socket {
    int fd = -1;
    sockaddr_in peer{};
    Socket() = default;
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;
    ~Socket() { if (fd >= 0) netClose(fd); }

    bool open(int type, const std::string& local, const std::string& gateway, unsigned port) {
        sockaddr_in source{};
        if (!port || !address(source, local, 0) || !address(peer, gateway, port) ||
            source.sin_addr.s_addr == peer.sin_addr.s_addr) return false;
        fd = netSocket(AF_INET, type, 0);
        const int enabled = 1;
        return fd >= 0 && netSetSockOpt(fd, SOL_SOCKET, SO_NBIO, &enabled, sizeof(enabled)) == 0 &&
            netBind(fd, reinterpret_cast<const sockaddr*>(&source), sizeof(source)) == 0;
    }

    bool connect(const Deadline& timer) const {
        if (netConnect(fd, reinterpret_cast<const sockaddr*>(&peer), sizeof(peer)) == 0) return true;
        const int error = net_errno;
        if (error != NET_EINPROGRESS && error != NET_EWOULDBLOCK &&
            error != NET_EALREADY && error != NET_EINTR) return false;
        while (timer.active()) {
            pollfd event{fd, POLLOUT, 0};
            const int count = netPoll(&event, 1, 0);
            if (count > 0) {
                int result = -1;
                socklen_t size = sizeof(result);
                return (event.revents & POLLOUT) && !(event.revents & (POLLERR | POLLHUP | POLLNVAL)) &&
                    netGetSockOpt(fd, SOL_SOCKET, SO_ERROR, &result, &size) == 0 &&
                    size == sizeof(result) && result == 0;
            }
            if ((count < 0 && net_errno != NET_EINTR) || !timer.pause()) break;
        }
        return false;
    }
};

bool equals(View text, View lower) {
    if (text.size() != lower.size()) return false;
    for (size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if ((c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c) != lower[i]) return false;
    }
    return true;
}

bool number(View digits, unsigned base, size_t& out) {
    if (digits.empty()) return false;
    out = 0;
    for (char c : digits) {
        unsigned value;
        if (c >= '0' && c <= '9') value = c - '0';
        else if (c >= 'a' && c <= 'f') value = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') value = c - 'A' + 10;
        else return false;
        if (value >= base || out > (maxBody - value) / base) return false;
        out = out * base + value;
    }
    return true;
}

struct Framing {
    size_t length = View::npos;
    bool chunked = false;

    bool parse(View headers) {
        const auto end = headers.find("\r\n");
        const auto status = headers.substr(0, end);
        if (end == View::npos || headers.find('\0') != View::npos ||
            (status.substr(0, 9) != "HTTP/1.0 " && status.substr(0, 9) != "HTTP/1.1 ") ||
            (status.substr(9, 3) != "200" && status.substr(9, 3) != "500") ||
            (status.size() > 12 && status[12] != ' ')) return false;
        headers.remove_prefix(end + 2);
        while (!headers.empty()) {
            const auto stop = headers.find("\r\n");
            if (stop == View::npos) return false;
            const auto line = headers.substr(0, stop);
            headers.remove_prefix(stop + 2);
            const auto colon = line.find(':');
            const auto name = line.substr(0, colon);
            if (colon == View::npos || !colon || name.find_first_of(" \t\r\n") != View::npos) return false;
            auto value = line.substr(colon + 1);
            while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) value.remove_prefix(1);
            while (!value.empty() && (value.back() == ' ' || value.back() == '\t')) value.remove_suffix(1);
            if (equals(name, "content-length")) {
                if (chunked || length != View::npos || !number(value, 10, length)) return false;
            } else if (equals(name, "transfer-encoding")) {
                if (chunked || length != View::npos || !equals(value, "chunked")) return false;
                chunked = true;
            }
        }
        return true;
    }
};

// Some IGDs answer HTTP/1.0 requests with chunked HTTP/1.1. Compact chunks
// in place as they arrive. Stop at the final empty chunk without waiting
// for the router to close the socket.
enum class Result { incomplete, done, invalid };
struct Chunks {
    size_t offset = 0, written = 0;
    Result consume(std::string& data) {
        for (;;) {
            const auto end = data.find("\r\n", offset);
            if (end == View::npos) return data.size() - offset > 128 ? Result::invalid : Result::incomplete;
            if (end - offset > 128) return Result::invalid;
            const auto line = View(data).substr(offset, end - offset);
            size_t length;
            if (!number(line.substr(0, line.find(';')), 16, length) || length > maxBody - written)
                return Result::invalid;
            if (data.size() < end + length + 4) return Result::incomplete;
            if (data.compare(end + length + 2, 2, "\r\n")) return Result::invalid;
            offset = end + length + 4;
            if (!length) {
                if (offset != data.size()) return Result::invalid;
                data.resize(written);
                return Result::done;
            }
            std::memmove(&data[written], data.data() + end + 2, length);
            written += length;
        }
    }
};

std::string readResponse(int fd, const Deadline& timer) {
    std::string data;
    Framing framing;
    Chunks chunks;
    bool body = false;
    while (timer.active()) {
        char block[2048];
        const auto n = netRecv(fd, block, sizeof(block), MSG_DONTWAIT);
        if (n < 0) {
            if (timer.retry()) continue;
            return {};
        }
        if (!n) {
            if (body && !framing.chunked && framing.length == View::npos) return data;
            return {};
        }
        const size_t previous = data.size();
        data.append(block, n);
        if (!body) {
            const auto end = data.find("\r\n\r\n", previous > 3 ? previous - 3 : 0);
            if (end == View::npos) {
                if (data.size() >= maxHeader) return {};
                continue;
            }
            if (end + 4 > maxHeader || !framing.parse(View(data).substr(0, end + 2))) return {};
            data.erase(0, end + 4);
            body = true;
        }
        if (data.size() > maxBody) return {};
        if (framing.chunked) {
            const auto result = chunks.consume(data);
            if (result == Result::invalid) return {};
            if (result == Result::done) return data;
        } else if (framing.length != View::npos) {
            if (data.size() > framing.length) return {};
            if (data.size() == framing.length) return data;
        }
    }
    return {};
}
} // namespace

std::string query(const std::string& local, const std::string& gateway,
                  const std::string& request, unsigned timeoutMs) {
    const Deadline timer(timeoutMs);
    Socket socket;
    if (!timeoutMs || request.empty() || request.size() > maxHeader ||
        !socket.open(SOCK_DGRAM, local, gateway, 1900)) return {};
    while (timer.active()) {
        const auto n = netSendTo(socket.fd, request.data(), request.size(), MSG_DONTWAIT,
            reinterpret_cast<const sockaddr*>(&socket.peer), sizeof(socket.peer));
        if (n < 0 && timer.retry()) continue;
        if (n < 0 || size_t(n) != request.size()) return {};
        break;
    }
    std::string data(maxHeader + 1, '\0');
    while (timer.active()) {
        sockaddr_in source{};
        socklen_t length = sizeof(source);
        const auto n = netRecvFrom(socket.fd, &data[0], data.size(), MSG_DONTWAIT,
            reinterpret_cast<sockaddr*>(&source), &length);
        if (n < 0) {
            if (timer.retry()) continue;
            return {};
        }
        if (n && size_t(n) <= maxHeader && length == sizeof(source) && source.sin_family == AF_INET &&
            source.sin_addr.s_addr == socket.peer.sin_addr.s_addr) {
            data.resize(n);
            return data;
        }
    }
    return {};
}

std::string http(const std::string& local, const std::string& gateway,
                 unsigned port, const std::string& request, unsigned timeoutMs) {
    const Deadline timer(timeoutMs);
    Socket socket;
    if (!timeoutMs || request.empty() || request.size() > maxHeader ||
        !socket.open(SOCK_STREAM, local, gateway, port) || !socket.connect(timer)) return {};
    size_t sent = 0;
    while (sent < request.size() && timer.active()) {
        const auto n = netSend(socket.fd, request.data() + sent, request.size() - sent, MSG_DONTWAIT);
        if (n < 0 && timer.retry()) continue;
        if (n <= 0) return {};
        sent += n;
    }
    if (sent != request.size()) return {};
    return readResponse(socket.fd, timer);
}
} // namespace barony::gateway
