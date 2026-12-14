#pragma once
#include "gateway_io.hpp"
#include "igd.hpp"
#include <atomic>
#include <utility>

namespace barony::mapping {
enum class Result { Unavailable, Busy, Active };

// One worker owns one lease. The label must be unique to this hosting session.
// Even if an Add reply is lost, release() can still check for our mapping.
class Lease {
    static constexpr unsigned timeoutMs = 1500, requestedSeconds = 600;
    enum class Entry { Unknown, Free, Other, Owned, InvalidDuration };

    const std::string local_, gateway_;
    const unsigned port_;
    const std::string label_;
    const std::atomic<bool>* stop_;
    bool stopped() const { return stop_ && stop_->load(); }
    igd::Service service_;
    bool attempted_ = false;
    unsigned seconds_ = 0;

    bool discover() {
        const auto search = igd::search(gateway_);
        igd::Endpoint doc;
        if (stopped() || search.empty() || !igd::location(gateway::query(local_, gateway_, search, timeoutMs),
                                              gateway_, doc) || stopped()) return false;
        const auto get = "GET " + doc.path + " HTTP/1.0\r\nHost: " + gateway_ + ":" +
                         std::to_string(doc.port) + "\r\nConnection: close\r\n\r\n";
        return igd::service(gateway::http(local_, gateway_, doc.port, get, timeoutMs),
                            gateway_, doc, service_);
    }

    std::string call(const char* action) const {
        const auto request = igd::request(service_, gateway_, action, local_, port_, label_, requestedSeconds);
        if (request.empty()) return {};
        return gateway::http(local_, gateway_, service_.endpoint.port, request, timeoutMs);
    }

    // Only a single SOAP payload may authorize a change. In particular, don't
    // interpret a stray errorCode tag inside a normal response as a free port.
    static bool payload(const std::string& xml, std::string_view expected) {
        bool found = false, body = false;
        return igd::detail::walk(xml, [&](std::string_view name, unsigned depth, bool start, auto) {
            if (!start) return true;
            if (depth == 1) return name == "Envelope";
            if (depth == 2) {
                if (body || name != "Body") return false;
                body = true;
            } else if (depth == 3) {
                if (found || name != expected) return false;
                found = true;
            } else if (expected != "Fault" && (name == "Fault" || name == "errorCode")) {
                return false;
            }
            return true;
        }) && found;
    }

    Entry inspect(unsigned& duration) const {
        const auto xml = call("GetSpecificPortMappingEntry");
        if (payload(xml, "Fault"))
            return igd::field(xml, "errorCode") == "714" ? Entry::Free : Entry::Unknown;
        if (!payload(xml, "GetSpecificPortMappingEntryResponse")) return Entry::Unknown;
        const auto enabled = igd::field(xml, "NewEnabled");
        if ((enabled != "1" && enabled != "true" && enabled != "yes") ||
            igd::field(xml, "NewInternalClient") != local_ ||
            igd::field(xml, "NewInternalPort") != std::to_string(port_) ||
            igd::field(xml, "NewPortMappingDescription") != label_) return Entry::Other;
        if (!igd::detail::decimal(igd::field(xml, "NewLeaseDuration"), 3600, duration) ||
            !duration) return Entry::InvalidDuration;
        return Entry::Owned;
    }

    Result add() {
        if (stopped()) return Result::Unavailable;
        const auto xml = call("AddPortMapping");
        if (payload(xml, "Fault"))
            return igd::field(xml, "errorCode") == "718" ? Result::Busy : Result::Unavailable;
        attempted_ = true;
        if (stopped() || !payload(xml, "AddPortMappingResponse")) return Result::Unavailable;
        unsigned duration = 0;
        const auto entry = inspect(duration);
        if (entry == Entry::Other || entry == Entry::Free) attempted_ = false;
        if (entry == Entry::Other) return Result::Busy;
        if (entry != Entry::Owned) return Result::Unavailable;
        seconds_ = duration;
        return Result::Active;
    }

public:
    Lease(std::string local, std::string gateway, unsigned port, std::string label,
          const std::atomic<bool>* stop = nullptr)
        : local_(std::move(local)), gateway_(std::move(gateway)), port_(port), label_(std::move(label)), stop_(stop) {}
    Lease(const Lease&) = delete;
    Lease& operator=(const Lease&) = delete;

    Result acquire() {
        if (attempted_) return seconds_ ? Result::Active : Result::Unavailable;
        if (!barony_lan_port(port_) || !igd::detail::address(local_) || local_ == gateway_ ||
            label_.empty() || label_.size() > 64 || igd::detail::trim(label_) != label_)
            return Result::Unavailable;
        for (unsigned char c : label_) if (c < 32 || c > 126) return Result::Unavailable;
        if (!discover() || stopped()) return Result::Unavailable;
        unsigned ignored = 0;
        const auto before = inspect(ignored);
        if (before == Entry::Free) return add();
        return before == Entry::Unknown ? Result::Unavailable : Result::Busy;
    }

    Result renew() {
        if (stopped() || !seconds_) return Result::Unavailable;
        seconds_ = 0;
        unsigned remaining = 0;
        const auto entry = inspect(remaining);
        if (entry == Entry::Owned) return add();
        if (entry == Entry::Other || entry == Entry::Free) attempted_ = false;
        return entry == Entry::Other ? Result::Busy : Result::Unavailable;
    }

    void release() {
        if (!attempted_) return;
        attempted_ = false;
        seconds_ = 0;
        unsigned ignored = 0;
        const auto entry = inspect(ignored);
        // Some routers silently replace a finite lease with a permanent one.
        // Remove it only if all ownership fields still match this session.
        if (entry == Entry::Owned || entry == Entry::InvalidDuration) call("DeletePortMapping");
    }

    unsigned seconds() const { return seconds_; }
    std::string external() {
        if (!seconds_) return {};
        const auto xml = call("GetExternalIPAddress");
        if (!payload(xml, "GetExternalIPAddressResponse")) return {};
        return igd::field(xml, "NewExternalIPAddress");
    }
};
} // namespace barony::mapping
