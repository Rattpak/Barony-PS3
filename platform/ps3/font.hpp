#pragma once
#include <SDL_ttf.h>
#include <cstdio>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace barony::platform {
// FreeType seeks repeatedly for individual glyph metrics. Loading each font
// file once also avoids keeping scarce LV2 descriptors open per point size.
struct FontData {
    using Buffer=std::vector<unsigned char>;
    std::unordered_map<std::string,std::weak_ptr<Buffer>> files;
    std::unordered_map<TTF_Font*,std::shared_ptr<Buffer>> faces;
};
inline FontData& fonts(){static FontData data;return data;}
inline TTF_Font* openFont(const char* path,int size) {
    auto& cache=fonts();
    auto& slot=cache.files[path];
    auto bytes=slot.lock();
    if(!bytes) {
        std::unique_ptr<FILE,decltype(&std::fclose)> f(std::fopen(path,"rb"),std::fclose);
        if(!f || std::fseek(f.get(),0,SEEK_END)) return nullptr;
        const long len=std::ftell(f.get());
        if(len<=0 || len>2*1024*1024 || std::fseek(f.get(),0,SEEK_SET)) return nullptr;
        bytes=std::make_shared<FontData::Buffer>(len);
        if(std::fread(bytes->data(),1,len,f.get())!=size_t(len)) return nullptr;
        slot=bytes;
    }
    auto* source=SDL_RWFromConstMem(bytes->data(),int(bytes->size()));
    if(!source) return nullptr;
    auto* face=TTF_OpenFontRW(source,1,size);
    if(face) cache.faces.emplace(face,std::move(bytes));
    return face;
}
inline void closeFont(TTF_Font* face) {
    if(!face) return;
    TTF_CloseFont(face);
    fonts().faces.erase(face);
}
}
