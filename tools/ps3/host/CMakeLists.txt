cmake_minimum_required(VERSION 3.24)
project(BaronyReference LANGUAGES CXX)

# Only the Windows reference uses this driver. Import the same source lists
# and configuration template as the upstream game, without building the editor.
if(NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "Configure the reference with MSVC x64.")
endif()
get_filename_component(root "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
if(EXISTS "${root}/src/Config.hpp")
    message(FATAL_ERROR "src/Config.hpp would shadow the isolated host header. Use a clean checkout.")
endif()
add_subdirectory("${root}/src" upstream)
list(REMOVE_DUPLICATES GAME_SOURCES)
set(Windows 1)
set(IMGUI 1)
foreach(flag Apple Linux Bsd Haiku PANDORA NOT_DWORD_DEFINED
             STEAMWORKS_ENABLED EOS_ENABLED PLAYFAB_ENABLED THEORAPLAYER_ENABLED
             CURL_ENABLED OPUS_ENABLED FMOD_ENABLED OPENAL_ENABLED FMOD OPENAL TREMOR)
    set(${flag} 0)
    if(DEFINED ENV{${flag}} AND NOT "$ENV{${flag}}" STREQUAL "0")
        message(STATUS "Ignoring environment override for ${flag} in the offline host.")
    endif()
endforeach()
configure_file("${root}/src/Config.hpp.in" generated/Config.hpp @ONLY)

find_package(SDL2 CONFIG REQUIRED)
find_package(SDL2_image CONFIG REQUIRED)
find_package(SDL2_ttf CONFIG REQUIRED)
find_package(SDL2_net CONFIG REQUIRED)
find_package(PhysFS CONFIG REQUIRED)
find_package(OpenGL REQUIRED)
find_package(GLEW REQUIRED)
find_package(PNG REQUIRED)
find_package(ZLIB REQUIRED)
find_path(rapidjson_dir rapidjson/document.h REQUIRED)
find_path(dirent_dir dirent.h REQUIRED)

file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/game-sources.txt" "${GAME_SOURCES}\n")
# Keep the regular Windows executable free of scenario input and keyboard hooks.
set(per_program "${root}/src/game.cpp" "${root}/src/input.cpp"
                "${root}/src/ui/Field.cpp" "${root}/src/ui/Frame.cpp")
list(REMOVE_ITEM GAME_SOURCES ${per_program})
add_library(reference_core OBJECT ${GAME_SOURCES})
set_source_files_properties("${root}/src/game.cpp" PROPERTIES COMPILE_DEFINITIONS BARONY_HOST_DIRECT_LAN)
# Keep SDL_net's packet, byte-order and lifetime APIs. Route every direct
# socket through the dedicated adapter, including retries and lobby traffic.
set_source_files_properties("${root}/src/net.cpp" "${root}/src/ui/MainMenu.cpp"
    "${root}/src/mod_tools.cpp" direct_lan.cpp PROPERTIES COMPILE_DEFINITIONS
    "BARONY_HOST_DIRECT_LAN;SDLNet_ResolveHost=BaronyResolveHost;SDLNet_UDP_Open=BaronyOpenUDP;SDLNet_UDP_Close=BaronyCloseUDP;SDLNet_UDP_Send=BaronySendUDP;SDLNet_UDP_Recv=BaronyReceiveUDP")
target_compile_features(reference_core PUBLIC cxx_std_17)
target_compile_definitions(reference_core PUBLIC BASE_DATA_DIR="./" _CRT_SECURE_NO_WARNINGS)
target_include_directories(reference_core PUBLIC "${CMAKE_CURRENT_BINARY_DIR}/generated"
    "${rapidjson_dir}" "${dirent_dir}" "${root}")
target_link_libraries(reference_core PUBLIC SDL2::SDL2main SDL2::SDL2 SDL2_image::SDL2_image
    SDL2_net::SDL2_net SDL2_ttf::SDL2_ttf PhysFS::PhysFS GLEW::GLEW
    OpenGL::GL OpenGL::GLU PNG::PNG ZLIB::ZLIB ws2_32)
target_compile_options(reference_core PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/MP${BARONY_JOBS}>)
foreach(program barony barony_scenario)
    add_executable(${program} WIN32 ${per_program} direct_lan.cpp)
    target_link_libraries(${program} PRIVATE reference_core)
    target_link_options(${program} PRIVATE /MAP:$<TARGET_FILE_DIR:${program}>/${program}.map)
endforeach()
target_compile_definitions(barony_scenario PRIVATE BARONY_HOST_SCENARIO)
target_sources(barony_scenario PRIVATE scenario.cpp)
target_link_libraries(barony_scenario PRIVATE psapi)
# A separate, opt-in diagnostic program uses no OS network transport. It is
# never linked into the normal Windows game, the scenario peer or the PPU.
add_executable(barony_lan_fixture WIN32 EXCLUDE_FROM_ALL ${per_program} scenario.cpp pair_memory.cpp)
target_compile_definitions(barony_lan_fixture PRIVATE BARONY_HOST_SCENARIO BARONY_MEMORY_LAN)
target_link_libraries(barony_lan_fixture PRIVATE reference_core psapi)
target_link_options(barony_lan_fixture PRIVATE /MAP:$<TARGET_FILE_DIR:barony_lan_fixture>/barony_lan_fixture.map)
# An offline map-analysis process. No scenario controls, LAN pairing,
# player simulation, save handling or recording of gameplay evidence.
add_executable(barony_preview WIN32 EXCLUDE_FROM_ALL ${per_program} preview.cpp direct_lan.cpp)
target_compile_definitions(barony_preview PRIVATE BARONY_HOST_SCENARIO)
target_link_libraries(barony_preview PRIVATE reference_core)
target_link_options(barony_preview PRIVATE /MAP:$<TARGET_FILE_DIR:barony_preview>/barony_preview.map)
get_filename_component(msvc_bin "${CMAKE_CXX_COMPILER}" DIRECTORY)
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/dumpbin.path" "${msvc_bin}/dumpbin.exe")
