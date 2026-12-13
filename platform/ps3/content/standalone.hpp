#pragma once
// Force-included only for the standalone game. Readers consult the selected
// physical directory after GameData has authorized the title at boot.
#ifdef __cplusplus
namespace barony::content {
inline constexpr char usbRoot[] = "/dev_usb000/BaronyData/";
inline constexpr char titleRoot[] = "/dev_hdd0/game/BNYPS3001/USRDIR/BaronyData/";
inline const char* standaloneRoot = usbRoot;
}
#define BASE_DATA_DIR (::barony::content::standaloneRoot)
#endif
