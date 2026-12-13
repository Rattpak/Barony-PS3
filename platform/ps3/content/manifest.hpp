#pragma once
#include "content.hpp"

namespace barony::content::detail {
// A consumer receives provisional records, which must remain private until
// parse() successfully authenticates the last byte of metadata. A null
// consumer performs full physical file verification instead.
using Record = bool (*)(void*, std::string_view name, std::uint64_t size);
bool parse(const Root& root, std::FILE* manifest, std::string_view fingerprint,
           Result& result, Record record, Pump pump, void* user);
}
