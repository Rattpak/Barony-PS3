/*-------------------------------------------------------------------------------

	BARONY
	File: prng.hpp
	Desc: prototypes for prng.cpp, pseudo-random number generation

	Copyright 2013-2016 (c) Turning Wheel LLC, all rights reserved.
	See LICENSE for details.

-------------------------------------------------------------------------------*/

#pragma once

#include <stddef.h>
#include <stdint.h>
#include <type_traits>

static uint8_t marker[256];

class BaronyRNG {
public:
    BaronyRNG() = default;
    BaronyRNG(const BaronyRNG&) = default;
    BaronyRNG(BaronyRNG&&) = default;
    ~BaronyRNG() = default;

    void seedTime();                      // seed according to a 32-bit time value
    void seedBytes(const void*, size_t);  // seed given byte buffer (uses 256 bytes at most)
    void getBytes(void*, size_t);         // fill a buffer with pseudo-random bytes

    // fill a buffer of given size with our seed value (for instance to reseed)
    // return the size of the seed or -1 if the buffer was not large enough
    int getSeed(void*, size_t) const;

    // Match the numeric byte streams used by the little-endian desktop game.
    // The separate seedBytes/getSeed API always preserves opaque data.
    template<typename T> void seedInteger(T value) {
        static_assert(std::is_integral<T>::value, "integral seed required");
        using UInt = typename std::make_unsigned<T>::type;
        UInt bits = static_cast<UInt>(value);
        uint8_t bytes[sizeof(T)];
        for (size_t i = 0; i < sizeof(T); ++i) {
            bytes[i] = static_cast<uint8_t>(bits >> (8 * i));
        }
        seedBytes(bytes, sizeof(bytes));
    }

    template<typename T> int getSeedInteger(T& out) const {
        if (!seeded || seed_size != sizeof(T)) {
            return -1;
        }
        out = decodeInteger<T>(seed);
        return seed_size;
    }

    // test function, print quality of the RNG seed to log
    void testSeedHealth() const;

    // test function, set rng marker
    void setMarker() const;

    // check against marker and print to log if they are equal
    void checkMarker() const;

    // report number of bytes read since seeding
    size_t bytesRead() const;

    bool isSeeded() const { return seeded; };

    uint8_t  getU8();   // get number in range [0 - 2^8)
    uint16_t getU16();  // get number in range [0 - 2^16)
    uint32_t getU32();  // get number in range [0 - 2^32)
    uint64_t getU64();  // get number in range [0 - 2^64)
    int8_t   getI8();   // get number in range [-(2^8)/2 - (2^8)/2)
    int16_t  getI16();  // get number in range [-(2^16)/2 - (2^16)/2)
    int32_t  getI32();  // get number in range [-(2^32)/2 - (2^32)/2)
    int64_t  getI64();  // get number in range [-(2^64)/2 - (2^64)/2)
    float    getF32();  // get number in range [0.0 - 1.0)
    double   getF64();  // get number in range [0.0 - 1.0)

    // return number between 0 - RAND_MAX
    int rand();

    // uniform distribution
    // pick a number from a to b (or b to a) inclusive
    int uniform(int a, int b);

    // sampling distribution
    // pick a number using a list of weights to pick each number
    int discrete(const unsigned int* chances, int size);

    // normal distribution
    // given a mean and standard deviation, pick a number
    int normal(int mean, int deviation);

private:
    bool seeded = false; // initialized or not
    uint8_t seed[256];   // seed
    uint16_t seed_size;  // includes the full 256-byte seed
    uint8_t buf[256];    // rng buffer
    uint8_t i1;          // rng index 1
    uint8_t i2;          // rng index 2
    size_t bytes_read;   // number of bytes read since seeding

    void seedImpl(const void*, size_t);

    template<typename T> static T decodeInteger(const uint8_t* bytes) {
        static_assert(std::is_integral<T>::value, "integral result required");
        using UInt = typename std::make_unsigned<T>::type;
        UInt bits = 0;
        for (size_t i = 0; i < sizeof(T); ++i) {
            bits |= static_cast<UInt>(bytes[i]) << (8 * i);
        }
        return static_cast<T>(bits);
    }

    template<typename T> T nextInteger() {
        uint8_t bytes[sizeof(T)];
        getBytes(bytes, sizeof(bytes));
        return decodeInteger<T>(bytes);
    }
};

extern BaronyRNG local_rng; // RNG for anything that does not require client synchronization
extern BaronyRNG net_rng;   // RNG which must always be synchronized among all clients
extern BaronyRNG map_rng;   // used strictly during map generation
extern BaronyRNG map_server_rng; // used during map generation for server only to seed local entity rng
extern BaronyRNG map_sequence_rng; // used to determine the next map seed
