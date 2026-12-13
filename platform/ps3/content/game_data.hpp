#pragma once
#include <sysutil/game.h>
#include <cstdio>
#include <cstring>
#include "content.hpp"

namespace barony::content {
// This additional game-data record is independent of the executable, save
// slots and development staging. It must be created by the system utility.
inline constexpr char dataName[]="BNYPS3001-DATA";
inline constexpr char dataDirectory[]="/dev_hdd0/game/BNYPS3001-DATA";
inline constexpr char dataUsr[]="/dev_hdd0/game/BNYPS3001-DATA/USRDIR";
inline constexpr char dataRoot[]="/dev_hdd0/game/BNYPS3001-DATA/USRDIR/BaronyData/";
inline constexpr char ownerPath[]="/dev_hdd0/game/BNYPS3001-DATA/USRDIR/owner.txt";
inline constexpr char ownerText[]="Barony PS3 game data v1 48a09191-8bb2-40f4-996a-46bcd07a600f";

inline bool checkOwner() {
    File f(std::fopen(ownerPath,"rb"));
    char text[sizeof ownerText]{};
    return f && std::fread(text,1,sizeof text,f.get())==sizeof ownerText-1 &&
           !std::memcmp(text,ownerText,sizeof text);
}

inline bool permitGameData(bool initialize=false) {
    sysGameContentSize size{};
    char base[256]{},usrdir[256]{};
    const int check=sysGameDataCheck(3,dataName,&size); // general game data
    if(check<0) {
#ifndef NDEBUG
        std::printf("Game data check failed %08x\n",unsigned(check));
#endif
        return false;
    }
    bool ok=check==0 && !initialize;
#ifdef BARONY_DEBUG_HDD
    if(initialize && check==2 && size.hddFreeSizeKB>=820000) {
        sysGameSetInitParams params{};
        std::strcpy(params.title,"Barony - Private Game Data");
        std::strcpy(params.titleId,"BNYPS3001");
        std::strcpy(params.version,"01.00");
        char tmp[256]{},user[256]{};
        const int create=sysGameCreateGameData(&params,tmp,user);
        std::printf("New game data creation rc=%08x\n",unsigned(create));
        ok=create==0;
    }
#endif
    const int permit=sysGameContentPermit(base,usrdir);
    const bool exact=permit==0 && !std::strcmp(base,dataDirectory) && !std::strcmp(usrdir,dataUsr);
#ifndef NDEBUG
    std::printf("Game data check=%08x availableKB=%d permit=%08x exact=%d owner=%d\n",
                unsigned(check),int(size.hddFreeSizeKB),unsigned(permit),int(exact),int(ok));
#endif
#ifdef BARONY_DEBUG_HDD
    if(ok && exact && initialize) {
        // Only a successful creation on the exact new record can reach here.
        auto* dst=std::fopen(ownerPath,"wb");
        if(!dst) return false;
        auto n=std::fwrite(ownerText,1,sizeof ownerText-1,dst);
        if(std::fclose(dst)!=0 || n!=sizeof ownerText-1) return false;
    }
#endif
    return ok && exact && checkOwner();
}
} // namespace barony::content
