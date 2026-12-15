// g++ -std=c++17 -I. tools/ps3/validation/check_launch.cpp -o /tmp/check_launch
// Optional arguments: untouched Steam game directory and packaged manifest.
#include "platform/ps3/content/launch.hpp"
#include <cstring>
#include <set>

using namespace barony::content;
#define CHECK(expr) do { if(!(expr)) { std::fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#expr); return 1; } } while(0)

int main(int argc,char** argv) {
    CHECK(argc==1 || argc==3);
    constexpr const char* legacy="/dev_hdd0/game/BNYPS3001-DATA/USRDIR/BaronyData/";
    const auto level=[](const char* root) { return std::string(root)+"maps/levels.txt"; };
    std::set<std::string> files={level(titleRoot),level(legacy),level(usbRoot),packagedIndex};
    std::string last;
    auto open=[&](const std::string& path) {
        last=path;
        return File(files.count(path) ? std::tmpfile() : nullptr);
    };
    unsigned checks=0;
    bool permitted=true;
    auto authorize=[&]() { ++checks; return permitted ? legacy : nullptr; };
    CHECK(selectRoot(true,authorize,open)==titleRoot && !checks);
    CHECK(openIndex(true,titleRoot,open) && last==packagedIndex);
    // A stale loose index must never take precedence over the packaged one.
    files.insert(std::string(titleRoot)+"Barony.manifest");
    CHECK(openIndex(true,titleRoot,open) && last==packagedIndex);
    CHECK(selectRoot(false,authorize,open)==legacy && checks==1);
    CHECK(!openIndex(false,legacy,open) && last!=packagedIndex);
    files.erase(level(titleRoot));
    CHECK(selectRoot(true,authorize,open)==legacy);
    CHECK(openIndex(true,legacy,open) && last==packagedIndex);
    permitted=false;
    CHECK(selectRoot(true,authorize,open)==usbRoot);
    files.erase(packagedIndex);
    files.insert(std::string(usbRoot)+"Barony.manifest");
    CHECK(openIndex(true,usbRoot,open) && last==std::string(usbRoot)+"Barony.manifest");
    files.erase(level(usbRoot));
    CHECK(selectRoot(true,authorize,open)==titleRoot); // destination on the error screen
    CHECK(selectRoot(false,authorize,open)==usbRoot);
    CHECK(std::strcmp(missingInput(titleRoot,open),"gamecontrollerdb.txt")==0);
    files.insert(std::string(titleRoot)+"gamecontrollerdb.txt"); // empty copy
    CHECK(std::strcmp(missingInput(titleRoot,open),"gamecontrollerdb.txt")==0);
    std::puts("PASS title, authorized legacy, USB, missing inputs and manifest precedence");
    if(argc==1) return 0;

    const std::string root=titleRoot;
    auto manual=[&](const std::string& path) -> File {
        if(path==packagedIndex) return File(std::fopen(argv[2],"rb"));
        if(path.compare(0,root.size(),root) || path==root+"Barony.manifest") return {};
        const auto asset=std::string(argv[1])+"/"+path.substr(root.size());
        return File(std::fopen(asset.c_str(),"rb"));
    };
    checks=0;
    CHECK(selectRoot(true,authorize,manual)==titleRoot && !checks);
    CHECK(!missingInput(titleRoot,manual));
    auto index=openIndex(true,titleRoot,manual);
    char header[128]{};
    CHECK(index && std::fgets(header,sizeof header,index.get()));
    CHECK(std::strcmp(header,"BARONY1 13872 8fc5a10016394304e07e7aac1f54c5fccc161e6f9a59c4788c1776fcfa3808fc\n")==0);
    std::puts("PASS unmodified Steam data and separate package manifest");
}
