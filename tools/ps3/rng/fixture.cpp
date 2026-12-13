#include "prng.hpp"
#include <cstdio>
#include <cstring>
#include <ctime>
#include <initializer_list>
#include <utility>

time_t getTime() { return 0x12345678; }
void printlog(const char*, ...) {}

// These values were measured using the unmodified v5.0.2 implementation
// on Win64. Compare at the first difference, including the stream position.
#define CHECK(expression) do { if (!(expression)) { \
    std::printf("RNG FAIL line=%d bytes=%u check=%s\n", __LINE__, \
        static_cast<unsigned>(rng.bytesRead()), #expression); return 1; \
    } } while (0)

#ifdef BARONY_RNG_PROBE
int checkBaronyRng() {
#else
int main() {
#endif
    BaronyRNG rng;
    const uint32_t seed = 0x12345678;
    const uint8_t littleEndian[] = {0x78, 0x56, 0x34, 0x12};
    const uint8_t expected[] = {
        0x81, 0xb2, 0xa9, 0x97, 0x99, 0xa0, 0x1b, 0x91,
        0x62, 0xd6, 0xf7, 0xb7, 0x31, 0x0c, 0x7a, 0x0e,
        0xf3, 0x73, 0x26, 0xc8, 0xb8, 0x9c, 0xcf, 0x31,
        0x6b, 0x44, 0x1f, 0x69, 0xba, 0x9e, 0x84, 0x3a
    };
    uint8_t bytes[257]{};
    uint32_t restored = 0;
    CHECK(!rng.isSeeded() && rng.getSeedInteger(restored) == -1);
    rng.seedBytes(littleEndian, sizeof(littleEndian));
    rng.getBytes(bytes + 1, sizeof(expected));
    CHECK(std::memcmp(bytes + 1, expected, sizeof(expected)) == 0);
    rng.seedInteger(seed);
    CHECK(rng.getSeed(bytes + 1, 4) == 4);
    CHECK(std::memcmp(bytes + 1, littleEndian, sizeof(littleEndian)) == 0);
    CHECK(rng.getSeedInteger(restored) == 4 && restored == seed);
    CHECK(rng.getU8() == 129);
    CHECK(rng.getU16() == 43442);
    CHECK(rng.getU32() == 463509911u);
    CHECK(rng.getU64() == 8794458838554534545ull);
    CHECK(rng.getI8() == 14);
    CHECK(rng.getI16() == 29683);
    CHECK(rng.getI32() == -1665611738);
    CHECK(rng.getI64() == -7009174287035977265ll);
    const auto f = rng.getF32();
    const auto d = rng.getF64();
    uint32_t fBits;
    uint64_t dBits;
    std::memcpy(&fBits, &f, sizeof(fBits));
    std::memcpy(&dBits, &d, sizeof(dBits));
    CHECK(fBits == 0x3f0f5c3bu && dBits == 0x3fde72e390400000ull);
    CHECK(rng.rand() == 191980169);
    CHECK(rng.uniform(-50, 60) == 34);
    const unsigned chances[] = {10, 20, 35, 1};
    CHECK(rng.discrete(chances, 4) == 1);
    CHECK(rng.normal(89, 50) == 87);
    CHECK(rng.bytesRead() == 58);
    rng.seedTime();
    CHECK(rng.getSeedInteger(restored) == 4 && restored == seed);
    CHECK(rng.getU32() == 0x97a9b281u);
    rng.seedInteger(uint64_t(0x0123456789abcdefull));
    CHECK(rng.getSeedInteger(restored) == -1 && restored == seed);
    uint64_t wide = 0;
    CHECK(rng.getSeedInteger(wide) == 8 && wide == 0x0123456789abcdefull);
    CHECK(rng.getSeed(bytes, 8) == 8 && bytes[0] == 0xef && bytes[7] == 0x01);
    for (unsigned i = 0; i < sizeof(bytes); ++i) { bytes[i] = static_cast<uint8_t>(i); }
    rng.seedBytes(bytes, sizeof(bytes));
    uint8_t raw[256];
    CHECK(rng.getSeed(raw, 256) == 256 && std::memcmp(bytes, raw, 256) == 0);
    // Floor 1 consumes one discarded draw from map_sequence_rng before the seed.
    for (const auto& run : { std::pair<uint32_t, int>{371970, 784521445}, {123456, 191371954} }) {
        rng.seedInteger(run.first);
        rng.rand();
        CHECK(rng.rand() == run.second);
    }
    std::puts("RNG PASS numeric/raw seeds, stream, sampling and floor 1");
    return 0;
}
