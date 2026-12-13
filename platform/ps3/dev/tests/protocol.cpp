#include "../protocol.hpp"
#include <cassert>
#include <cstdio>
#include <string>
#include <thread>

int main() {
    using namespace barony::dev;
    const std::string session = "0123456789abcdef";
    const auto start = "CMD " + session + " ";
    Command c;
    auto read = [&](const std::string& s) {
        return parseCommand(s.data(),unsigned(s.size()),session.c_str(),c);
    };
    assert(read(start+"1 /status") && c.id==1 && std::string(c.text)=="/status");
    assert(read(start+"4294967295 /fov 80") && c.id==UINT32_MAX);
    assert(!read(start+"4294967296 /status"));
    assert(!read(start+"0 /status"));
    assert(!read("CMD 123456789abcdef0 5 /status"));
    assert(!read(start+"1 /status;more"));
    assert(!read(start+"1 /status\n"));
    assert(!read(start+"1 /status"+std::string(1,'\0')));
    assert(!read(start+"1 status"));
    assert(read(start+"3 /"+std::string(95,'a')));
    assert(!read(start+"3 /"+std::string(96,'a')));
    char buf[100];
    escape(buf,"Abc\"\\\n\xC3\xA9\xE2");
    assert(std::string(buf)=="Abc\\\"\\\\ \xC3\xA9?");
    Ring<unsigned,8> ring;
    unsigned value;
    for (unsigned i=0;i<8;++i) assert(ring.push(i));
    assert(!ring.push(123));
    for (unsigned i=0;i<8;++i) assert(ring.pop(value) && value==i);
    assert(!ring.pop(value));
    constexpr unsigned count=250000;
    std::thread producer([&] {
        for (unsigned i=0;i<count;) if (ring.push(i)) ++i;
    });
    for (unsigned i=0;i<count;) if (ring.pop(value)) { assert(value==i); ++i; }
    producer.join();
    std::puts("PASS packet limits, escapes, overflow and 250000 concurrent queue transfers");
}
