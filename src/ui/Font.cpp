// Font.cpp

#include "../main.hpp"
#include "Font.hpp"
#ifdef BARONY_PS3_CONTENT_INDEX
#include "platform/ps3/content/index.hpp"
#endif
#ifdef BARONY_PS3
#include "platform/ps3/font.hpp"
#include "platform/ps3/ui/lookup.hpp"
#endif

const char* Font::defaultFont = "lang/en.ttf#24";

#ifdef BARONY_PS3
// Limit additional SDL_ttf glyph caches to the small HUD faces.
static unsigned outlineFaces = 0;
static constexpr unsigned maxOutlineFaces = 12;
#endif

Font::Font(const char* _name) {
	name = _name;
	size_t index = name.find('#');
	std::string path;
	if (index != std::string::npos) {
		size_t nindex = name.find('#', index + 1);
		path = name.substr(0, index);
		if (nindex != std::string::npos) {
			pointSize = std::stoi(name.substr(index + 1, nindex));
			outlineSize = std::stoi(name.substr(nindex + 1, name.length()));
		} else {
			pointSize = std::stoi(name.substr(index + 1, name.length()));
		}
	} else {
		path = name;
	}
	if ( PHYSFS_getRealDir(path.c_str()) )
	{
		std::string realPath = PHYSFS_getRealDir(path.c_str());
		path.insert(0, PHYSFS_getDirSeparator());
		path.insert(0, realPath);
	}
	else {
#ifdef NINTENDO
		path.insert(0, PHYSFS_getDirSeparator());
		path.insert(0, BASE_DATA_DIR);
#endif
	}
#ifdef BARONY_PS3_CONTENT_INDEX
    barony::content::resolve(path);
#endif
#ifdef BARONY_PS3
    font = barony::platform::openFont(path.c_str(), pointSize);
#else
    font = TTF_OpenFont(path.c_str(), pointSize);
#endif
	if (font == NULL) {
		printlog("failed to load '%s': %s", path.c_str(), TTF_GetError());
		return;
	}
	//TTF_SetFontHinting(font, TTF_HINTING_MONO);
	TTF_SetFontKerning(font, 1);
#ifdef BARONY_PS3
	// SDL_ttf flushes all glyphs on every outline change. A second face
	// shares the open font's bytes but keeps its own outlined glyphs.
	if (outlineSize > 0 && outlineSize <= 2 && pointSize <= 32 && outlineFaces < maxOutlineFaces) {
		outlineFont = barony::platform::openFont(path.c_str(), pointSize);
		if (outlineFont) {
			TTF_SetFontKerning(outlineFont, 1);
			TTF_SetFontOutline(outlineFont, outlineSize);
			++outlineFaces;
		}
	}
#endif
}

Font::~Font() {
#ifdef BARONY_PS3
	if (outlineFont) {
		barony::platform::closeFont(outlineFont);
		--outlineFaces;
	}
#endif
	if (font) {
#ifdef BARONY_PS3
        barony::platform::closeFont(font);
#else
		TTF_CloseFont(font);
#endif
	}
}

int Font::sizeText(const char* str, int* out_w, int* out_h) const {
	if (out_w) {
		*out_w = 0;
	}
	if (out_h) {
		*out_h = 0;
	}
	if (font && str) {
		int result = TTF_SizeUTF8(font, str, out_w, out_h);
		if (out_w) {
			*out_w += outlineSize * 2;
		}
		if (out_h) {
			*out_h += outlineSize * 2;
		}
		return result;
	} else {
		return -1;
	}
}

int Font::height(bool withOutline) const {
	if (font) {
		if (withOutline) {
			return TTF_FontHeight(font) + outlineSize * 2;
		} else {
			return TTF_FontHeight(font);
		}
	} else {
		return 0;
	}
}

#ifdef BARONY_PS3
static barony::ui::Lookup<Font> hashed_fonts;
#else
static std::unordered_map<std::string, Font*> hashed_fonts;
#endif
static const int FONT_BUDGET = 50;

Font* Font::get(const char* name) {
	if (!name) {
		return nullptr;
	}
#ifdef BARONY_PS3
	// Widgets repeatedly request the same font by C string. Reuse the
	// immutable resource name instead of allocating a string for each hit.
	const auto hash = barony::ui::keyHash(name);
	if (auto* cached = barony::ui::findCached(hashed_fonts, hash, name)) return cached;
	if (hashed_fonts.size() > FONT_BUDGET) dumpCache();
	auto* result = new Font(name);
	hashed_fonts.emplace(hash, result);
	return result;
#else
	Font* font = nullptr;
	auto search = hashed_fonts.find(name);
	if (search == hashed_fonts.end()) {
        // NOTE: We have no idea how to size this data because TTF_Font is opaque!!
		if (hashed_fonts.size() > FONT_BUDGET) {
			dumpCache();
		}
		font = new Font(name);
		hashed_fonts.insert(std::make_pair(name, font));
	} else {
		font = search->second;
	}
	return font;
#endif
}

void Font::dumpCache() {
	for (auto font : hashed_fonts) {
		delete font.second;
	}
	hashed_fonts.clear();
}

#ifndef EDITOR
#include "../net.hpp"
#include "../interface/consolecommand.hpp"
static ConsoleCommand size("/fonts_cache_size", "measure font cache",
    [](int argc, const char** argv){
    messagePlayer(clientnum, MESSAGE_MISC, "cache size is: %d fonts", (int)hashed_fonts.size());
    });
static ConsoleCommand dump("/fonts_cache_dump", "dump font cache",
    [](int argc, const char** argv){
    Font::dumpCache();
    messagePlayer(clientnum, MESSAGE_MISC, "dumped cache");
    });
#endif
