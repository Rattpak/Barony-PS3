#pragma once

#include <atomic>
#include <cstdint>
#include <cstring>

namespace barony::dev {
// Fixed-size single-producer/single-consumer queues. There is no wait or
// allocation on overflow. Log producers use a separate, try-only writer flag.
template<class T, unsigned N> class Ring {
    static_assert(N > 1 && (N & (N - 1)) == 0);
    T data[N]{};
    alignas(128) std::atomic<unsigned> head{0};
    alignas(128) std::atomic<unsigned> tail{0};
public:
    bool push(const T& item) {
        const unsigned pos=head.load(std::memory_order_relaxed);
        if (pos-tail.load(std::memory_order_acquire)>=N) return false;
        data[pos & (N-1)]=item;
        head.store(pos+1,std::memory_order_release);
        return true;
    }
    bool pop(T& item) {
        const unsigned pos=tail.load(std::memory_order_relaxed);
        if (pos==head.load(std::memory_order_acquire)) return false;
        item=data[pos & (N-1)];
        tail.store(pos+1,std::memory_order_release);
        return true;
    }
};

struct Command {
    unsigned id=0;
    std::uint64_t received=0;
    char text[97]{};
};

inline bool parseCommand(const char* input, unsigned len, const char* session, Command& cmd) {
    // CMD <16-hex boot identifier> <decimal request id> /command [args]
    if (len<25 || len>128 || std::memcmp(input,"CMD ",4) ||
        std::memcmp(input+4,session,16) || input[20]!=' ') return false;
    unsigned id=0, i=21;
    for (; i<len && input[i]>='0' && input[i]<='9'; ++i) {
        unsigned d=unsigned(input[i]-'0');
        if (i>=31 || id>(UINT32_MAX-d)/10) return false;
        id=10*id+d;
    }
    if (!id || i+2>=len || input[i++]!=' ' || input[i]!='/' || len-i>=sizeof cmd.text) return false;
    for (unsigned j=i;j<len;++j) if (input[j]<' ' || input[j]>'~' || input[j]==';') return false;
    cmd.id=id;
    std::memcpy(cmd.text,input+i,len-i);
    cmd.text[len-i]=0;
    return true;
}

// Escape log messages and map names on the worker. Preserve complete UTF-8
// sequences and replace incomplete sequences at the end of a truncated log.
template<unsigned N> void escape(char (&output)[N], const char* src) {
    auto p=reinterpret_cast<const unsigned char*>(src);
    unsigned n=0;
    while (*p && n+2<N) {
        const auto c=*p++;
        if (c>=128) {
            const unsigned count=c<194 || c>244 ? 0 : c<224 ? 2 : c<240 ? 3 : 4;
            bool valid=count && n+count<N;
            for (unsigned i=1;valid && i<count;++i) valid=(p[i-1]&192)==128;
            if (valid && ((c==224 && *p<160) || (c==237 && *p>=160) ||
                          (c==240 && *p<144) || (c==244 && *p>=144))) valid=false;
            if (!valid) { output[n++]='?'; continue; }
            output[n++]=char(c);
            for (unsigned i=1;i<count;++i) output[n++]=char(*p++);
        } else {
            if (c=='"' || c=='\\') output[n++]='\\';
            output[n++]=c<32 ? ' ' : char(c);
        }
    }
    output[n]=0;
}
}
