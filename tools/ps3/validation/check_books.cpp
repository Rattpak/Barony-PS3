#include "src/ui/Frame.hpp"
#include "src/ui/Field.hpp"
#include "src/ui/Font.hpp"
#include "src/ui/Text.hpp"
#include "src/player.hpp"
#include <rapidjson/document.h>
#include <fstream>
#include <iterator>

// Exercise the real PPU line wrapper and font loader. No Text or GL object
// files are linked, so rasterization from the measured path fails the build.
void printlog(const char*, ...) {}
#include "field_reflow.inl"

#define CHECK(expr) do { if (!(expr)) { std::printf("FAIL books line=%d\n", __LINE__); return 1; } } while (0)
int main(int argc, char** argv) {
    CHECK(argc == 2 || argc == 3);
    CHECK(PHYSFS_init(argv[0]) && PHYSFS_mount("out/ps3/host/content", nullptr, 0));
    SDL_SetMainReady();
    CHECK(SDL_Init(0) == 0 && TTF_Init() == 0);
    constexpr auto fontName = "fonts/pixel_maz.ttf#32";
    auto* font = Font::get(fontName);
    CHECK(font && font->getTTF() && font->height() > 0);
    std::ifstream input(argv[1], std::ios::binary);
    std::string bytes{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    rapidjson::Document reference;
    CHECK(!reference.Parse(bytes.c_str()).HasParseError() && reference.HasMember("books"));
    unsigned books = 0, pages = 0, lines = 0;
    for (const auto& book : reference["books"].GetObject()) {
        ++books;
        std::string text;
        for (const char c : std::string(book.value["raw_text"].GetString())) {
            if (c == '\r') continue;
            if (c == '\t') text += "   ";
            else text += c;
        }
        // Replay the page boundaries in BookParser_t::createBook, including
        // the line that first exceeds the available height and an empty tail.
        std::vector<std::string> actual;
        std::string page;
        bool first = true;
        char* next = nullptr;
        for (char* token = text.data(); token; token = next) {
            next = Field::tokenize(token, "\n");
            std::string line(token);
            std::vector<std::string> wrapped;
            reflowTextLine(line, Player::BookGUI_t::BOOK_PAGE_WIDTH, fontName, wrapped);
            for (const auto& part : wrapped) {
                ++lines;
                if (!page.empty() || (part.empty() && !first)) page.push_back('\n');
                first = false;
                page += part;
                const auto end = std::find(page.begin(), page.end(), char(Text::fontBreak));
                const auto count = 1 + std::count(page.begin(), end, '\n');
                if (count * font->height() > Player::BookGUI_t::BOOK_PAGE_HEIGHT) {
                    actual.push_back(page);
                    page.clear();
                }
            }
        }
        actual.push_back(page);
        const auto& expected = book.value["pages"];
        CHECK(expected.IsArray() && actual.size() == expected.Size());
        for (rapidjson::SizeType i = 0; i < expected.Size(); ++i) {
            CHECK(actual[i] == expected[i].GetString());
            ++pages;
        }
    }
    CHECK(books == 34 && pages == 291);
    std::printf("PASS reference pages books=%u lines=%u pages=%u\n", books, lines, pages);
    if (argc == 3) {
        std::ifstream target(argv[2], std::ios::binary);
        std::string contents{std::istreambuf_iterator<char>(target), std::istreambuf_iterator<char>()};
        CHECK(contents == bytes);
        std::printf("PASS target compiled books bytes=%zu\n", bytes.size());
    }
    Font::dumpCache();
    TTF_Quit();
    SDL_Quit();
    CHECK(PHYSFS_deinit());
    return 0;
}
