#pragma once

// Included from src/files.hpp after FileBase. Ordinary data uses bounded
// stdio buffering. Only transaction-managed files have a payload in memory.
#include "profile.hpp"
#ifdef BARONY_PS3_CONTENT_INDEX
#include "../content/index.h"
#endif
#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>
#include <string_view>

class FilePS3 final : public FileBase {
    friend class FileIO;
    FILE* stream = nullptr;
    barony::storage::Bytes payload;
    size_t length = 0;
    size_t position = 0;
    bool failed = false;

    FilePS3(const char* filename, FileMode access) : FileBase(access, filename) {}

    static FilePS3* open(const char* path, FileMode mode) {
        using namespace barony::storage;
        if (mode == FileMode::INVALID) return nullptr;
        std::unique_ptr<FilePS3> file;
        try { file.reset(new FilePS3(path, mode)); }
        catch (const std::bad_alloc&) { errno = ENOMEM; return nullptr; }
        if (managed(path)) {
            if (mode == FileMode::READ) {
                Result status = barony::storage::read(path, file->payload, file->profileTimestamp);
                if (status != Result::ok) {
                    if (status != Result::missing)
                        printlog("[storage] read '%s': %s", path, description(status));
                    errno = status == Result::missing ? ENOENT : status == Result::noMemory ? ENOMEM : EIO;
                    return nullptr;
                }
                file->length = file->payload.size();
            } else file->profileTimestamp = std::time(nullptr);
            return file.release();
        }
        if (mode == FileMode::WRITE) {
#ifdef BARONY_PS3_DEBUG_PROFILE
            // Disposable developer caches only, never a content mount.
            const std::string_view name(path);
            constexpr std::string_view prefix("/app_home/profile/");
            if (name.substr(0, prefix.size()) != prefix || name.find("/.") != name.npos ||
                    name.find('\\') != name.npos || name.find("//") != name.npos ||
                    name.find('/', prefix.size()) == name.npos)
#endif
            {
                errno = EROFS;
                return nullptr;
            }
        }
#ifdef BARONY_PS3_CONTENT_INDEX
        // A verified manifest already supplies the physical spelling and
        // length. Avoid two remote seeks and a tell per mounted asset.
        char actual[1024];
        std::uint32_t bytes = 0;
        if (mode == FileMode::READ) {
            const auto type = barony_lookup(path, actual, sizeof(actual), &bytes);
            if (type == BARONY_MISSING) { errno = ENOENT; return nullptr; }
            if (type == BARONY_FILE) {
                file->stream = std::fopen(actual, "rb");
                if (!file->stream) return nullptr;
                file->length = bytes;
                return file.release();
            }
        }
#endif
        file->stream = std::fopen(path, mode == FileMode::WRITE ? "wb" : "rb");
        if (!file->stream) return nullptr;
        if (mode == FileMode::READ) {
            if (std::fseek(file->stream, 0, SEEK_END)) return nullptr;
            const long end = std::ftell(file->stream);
            if (end < 0 || std::fseek(file->stream, 0, SEEK_SET)) return nullptr;
            file->length = static_cast<size_t>(end);
        }
        return file.release();
    }

    bool finish(bool commit) {
        using namespace barony::storage;
        if (stream) {
            if (std::fclose(stream)) failed = true;
            stream = nullptr;
        } else if (mode == FileMode::WRITE && commit && !failed) {
            Result status = barony::storage::write(path.c_str(), payload, profileTimestamp);
            if (status != Result::ok) {
                printlog("[storage] write '%s': %s", path.c_str(), description(status));
                errno = status == Result::noSpace ? ENOSPC : status == Result::noMemory ? ENOMEM : EIO;
                failed = true;
            }
        }
        mode = FileMode::INVALID;
        return commit && !failed;
    }
    void close() override { finish(true); }

public:
    std::time_t profileTimestamp = 0;
    ~FilePS3() override {
        if (stream) std::fclose(stream);
    }
    size_t write(const void* src, size_t size, size_t count) override {
        if (!size || !count) return 0;
        if (!src || mode != FileMode::WRITE || count > (SIZE_MAX - position) / size) {
            failed = true;
            return 0;
        }
        if (stream) {
            const auto n = std::fwrite(src, size, count, stream);
            if (n < count) failed = true;
            position += n * size;
            length = std::max(length, position);
            return n;
        }
        const size_t end = position + size * count;
        if (end > barony::storage::maxPayload) {
            failed = true;
            return 0;
        }
        try {
            if (end > length) payload.resize(end);
        } catch (const std::bad_alloc&) {
            errno = ENOMEM;
            failed = true;
            return 0;
        }
        std::memcpy(payload.data() + position, src, size * count);
        position = end;
        length = payload.size();
        return count;
    }
    size_t read(void* dst, size_t size, size_t count) override {
        if (!dst || !size || !count || count > SIZE_MAX / size || mode != FileMode::READ)
            return 0;
        const size_t bytes = std::min(length - position, size * count);
        if (!bytes) return 0;
        if (stream) {
            const auto got = std::fread(dst, 1, bytes, stream);
            if (got != bytes) failed = true;
            position += got;
            return got / size;
        }
        std::memcpy(dst, payload.data() + position, bytes);
        position += bytes;
        return bytes / size;
    }
    size_t size() override { return length; }
    bool eof() override { return failed || position >= length; }
    long tell() override { return static_cast<long>(position); }
    int seek(ptrdiff_t offset, SeekMode whence) override {
        const auto base = whence == SeekMode::SET ? 0 : whence == SeekMode::ADD ? position : length;
        if (offset < -static_cast<ptrdiff_t>(base) ||
                offset > static_cast<ptrdiff_t>(length - base)) return -1;
        const auto target = static_cast<size_t>(static_cast<ptrdiff_t>(base) + offset);
        if (stream && std::fseek(stream, static_cast<long>(target), SEEK_SET)) return -1;
        position = target;
        return 0;
    }
};
