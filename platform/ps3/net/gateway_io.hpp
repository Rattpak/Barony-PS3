#pragma once

#include <string>

namespace barony::gateway {
// Worker only. The caller initializes networking and supplies the console's
// current IPv4 address and on-link gateway. Each call has one total deadline.
// Empty results indicate failure. HTTP returns only the XML body (200/500).
std::string query(const std::string& local, const std::string& gateway,
                  const std::string& request, unsigned timeoutMs);
std::string http(const std::string& local, const std::string& gateway,
                 unsigned port, const std::string& request, unsigned timeoutMs);
} // namespace barony::gateway
