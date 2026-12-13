cmake_minimum_required(VERSION 3.24)
project(BaronyPPU LANGUAGES C CXX)
if(NOT CMAKE_CROSSCOMPILING OR NOT CMAKE_SYSTEM_PROCESSOR STREQUAL "powerpc64")
    message(FATAL_ERROR "Configure with ppu.cmake")
endif()
get_filename_component(root "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
if(EXISTS "${root}/src/Config.hpp")
    message(FATAL_ERROR "src/Config.hpp would shadow the target configuration")
endif()
set(sdk /opt/ps3dev)
set(ports "${sdk}/portlibs/ppu")
set(deps /opt/barony/deps)
set(phys "${deps}/physfs/src")
add_subdirectory("${root}/src" upstream)
list(REMOVE_DUPLICATES GAME_SOURCES)
list(FILTER GAME_SOURCES EXCLUDE REGEX "/imgui/")
list(REMOVE_ITEM GAME_SOURCES "${root}/src/shader.cpp")
foreach(flag Apple Windows Linux Bsd Haiku PANDORA IMGUI STEAMWORKS_ENABLED
             EOS_ENABLED PLAYFAB_ENABLED THEORAPLAYER_ENABLED CURL_ENABLED
             OPUS_ENABLED FMOD_ENABLED OPENAL_ENABLED FMOD OPENAL TREMOR)
    set(${flag} 0)
    if(DEFINED ENV{${flag}})
        message(STATUS "Ignoring desktop environment override ${flag}")
    endif()
endforeach()
set(NOT_DWORD_DEFINED 1)
configure_file("${root}/src/Config.hpp.in" generated/Config.hpp @ONLY)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_compile_options(-mcpu=cell -mhard-float -ffunction-sections -fdata-sections -fmax-errors=8)
option(BARONY_OPTIMIZE_DEBUG "Keep symbols, assertions and test scenarios at game speed" ON)
if(BARONY_OPTIMIZE_DEBUG)
    add_compile_options($<$<CONFIG:Debug>:-O2>)
endif()
add_library(barony_physfs STATIC
    "${phys}/physfs.c" "${phys}/physfs_archiver_dir.c" "${phys}/physfs_byteorder.c"
    "${phys}/physfs_unicode.c" "${root}/platform/ps3/physfs.c")
target_include_directories(barony_physfs PUBLIC "${phys}" "${sdk}/ppu/include")
target_compile_definitions(barony_physfs PRIVATE __unix__ PHYSFS_NO_CDROM_SUPPORT=1 PHYSFS_SUPPORTS_DEFAULT=0)
target_compile_definitions(barony_physfs PRIVATE BARONY_PS3_CONTENT_INDEX $<$<CONFIG:Debug>:BARONY_PS3_DEBUG_PROFILE>)
add_subdirectory("${root}/platform/ps3/net" ps3_net)
add_subdirectory("${root}/platform/ps3/gpu" ps3_gpu)
set(platform "${root}/platform/ps3")
set(streams "${CMAKE_CURRENT_BINARY_DIR}/generated/streams.o")
add_custom_command(OUTPUT "${streams}"
    COMMAND bash "${root}/tools/ps3/stream-order.sh" "${CMAKE_CURRENT_BINARY_DIR}/generated"
    DEPENDS "${root}/tools/ps3/stream-order.sh" VERBATIM)
set_source_files_properties("${streams}" PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
# Only intercept puts in the legacy platform driver, preserving SDL errors
# and the original toolchain archive. The game uses its own virtual pads.
set(joystick "${CMAKE_CURRENT_BINARY_DIR}/generated/joystick.o")
add_custom_command(OUTPUT "${joystick}"
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/generated"
    COMMAND ppu-ar x "${ports}/lib/libSDL2.a" SDL_sysjoystick.o
    COMMAND ppu-objcopy --redefine-sym puts=baronyJoystickPuts SDL_sysjoystick.o "${joystick}"
    DEPENDS "${ports}/lib/libSDL2.a" VERBATIM)
set_source_files_properties("${joystick}" PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
add_executable(barony_ppu ${GAME_SOURCES}
    "$<$<CONFIG:Debug>:${root}/tools/ps3/host/scenario.cpp>"
    "$<$<CONFIG:Debug>:${platform}/pad/physical.cpp>"
    "${streams}" "${joystick}"
    "${platform}/game.cpp" "${platform}/pad/pad.cpp"
    "${platform}/content/content.cpp" "${platform}/content/index.cpp"
    "${platform}/storage/profile.cpp" "${platform}/storage/savedata.cpp"
    "${platform}/audio/decoder.cpp"
    "${platform}/audio/music.cpp"
    "${platform}/audio/output.cpp"
    "${platform}/audio/mixer.cpp"
    "${platform}/programs.cpp" "${platform}/resources.cpp"
    "${platform}/draw_backend.cpp" "${platform}/picking/selection.cpp")
option(BARONY_PS3_DEVTOOL "Enable the optional direct-link monitor and game commands" OFF)
if(BARONY_PS3_DEVTOOL)
    target_sources(barony_ppu PRIVATE "${platform}/dev/bridge.cpp" "${platform}/dev/game_adapter.cpp")
    # All translation units that use Entity and Stat must see the same layout.
    target_compile_definitions(barony_ppu PRIVATE BARONY_PS3_POOL_STATS)
    target_compile_definitions(barony_gpu PRIVATE BARONY_PS3_DEVTOOL)
    set_property(SOURCE "${platform}/dev/bridge.cpp" APPEND PROPERTY COMPILE_DEFINITIONS BARONY_PS3_DEVTOOL)
    set_property(SOURCE "${platform}/game.cpp" "${root}/src/game.cpp"
        "${root}/src/init.cpp" "${root}/src/main.cpp" APPEND PROPERTY COMPILE_DEFINITIONS BARONY_PS3_DEVTOOL)
endif()
set_source_files_properties("${platform}/content/content.cpp" "${platform}/content/index.cpp"
    PROPERTIES COMPILE_DEFINITIONS "$<$<CONFIG:Release>:BARONY_PS3_STANDALONE>")
set(debug_root "/app_home/BaronyData/")
function(service_imports service)
    set(work "${CMAKE_CURRENT_BINARY_DIR}/generated/${service}")
    set(obj "${work}/${service}.o")
    set(driver "${root}/tools/ps3/service-imports.sh")
    add_custom_command(OUTPUT "${obj}" COMMAND bash "${driver}" "${work}" "${service}" "${root}/out/ps3/psl1ght"
        DEPENDS "${driver}" VERBATIM)
    set_source_files_properties("${obj}" PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
    target_sources(barony_ppu PRIVATE "${obj}")
    foreach(func IN LISTS ARGN)
        target_link_options(barony_ppu PRIVATE "-Wl,--wrap=${func}")
    endforeach()
endfunction()
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    file(STRINGS "${CMAKE_CURRENT_BINARY_DIR}/generated/ps3_identity.h" dev_hdd
         REGEX "^#define BARONY_DEBUG_HDD 1$")
    if(dev_hdd)
        set(debug_root "/dev_hdd0/game/BNYPS3001-DATA/USRDIR/BaronyData/")
    endif()
endif()
if(CMAKE_BUILD_TYPE STREQUAL "Release" OR dev_hdd)
    service_imports(cellGame sysGameBootCheck sysGameContentPermit sysGameDataCheck sysGameCreateGameData)
endif()
target_compile_definitions(barony_ppu PRIVATE BARONY_PS3 BARONY_PS3_CONTENT_INDEX PATH_MAX=1024
    _GLIBCXX11_USE_C99_STDLIB _GLIBCXX11_USE_C99_STDIO
    $<$<CONFIG:Debug>:BARONY_PS3_DEBUG_PROFILE>
    $<$<CONFIG:Debug>:BASE_DATA_DIR="${debug_root}">)
target_include_directories(barony_ppu PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated"
    "${root}" "${deps}/rapidjson/include" "${deps}/SDL_net" "${ports}/include/SDL2"
    "${ports}/include" "${sdk}/ppu/include" "${phys}")
target_link_directories(barony_ppu PRIVATE "${ports}/lib" "${sdk}/ppu/lib")
target_compile_options(barony_ppu PRIVATE $<$<CONFIG:Release>:-g>
    $<$<CONFIG:Release>:-include${platform}/content/standalone.hpp>)
target_link_options(barony_ppu PRIVATE -Wl,--gc-sections,-Map,barony.map,--wrap=ioPadGetInfo)
target_link_libraries(barony_ppu PRIVATE -Wl,--start-group barony_gpu barony_physfs barony_net SDL2_image SDL2_ttf SDL2
    freetype png jpeg z vorbisfile vorbis ogg mbedcrypto rsx gcm_sys sysutil io audio net sysmodule rt lv2 m -Wl,--end-group)
