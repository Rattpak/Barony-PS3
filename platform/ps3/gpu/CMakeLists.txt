find_program(BARONY_CGCOMP cgcomp HINTS /opt/ps3dev/bin REQUIRED NO_CMAKE_FIND_ROOT_PATH)
find_program(BARONY_PYTHON python3 REQUIRED NO_CMAKE_FIND_ROOT_PATH)
set(src "${CMAKE_CURRENT_SOURCE_DIR}")
set(gen "${CMAKE_CURRENT_BINARY_DIR}")
add_custom_command(
    OUTPUT "${gen}/barony_programs.h"
    BYPRODUCTS "${gen}/clip.vpo" "${gen}/mesh.vpo" "${gen}/mesh_identity.vpo" "${gen}/mesh_direct.vpo"
               "${gen}/mesh_modulate.vpo"
               "${gen}/solid.fpo" "${gen}/modulate.fpo"
               "${gen}/lit.vpo" "${gen}/compose.fpo"
               "${gen}/scene_solid.fpo" "${gen}/scene_modulate.fpo" "${gen}/scene_compose.fpo"
    COMMAND "${BARONY_CGCOMP}" -a -v "${src}/clip.vp" "${gen}/clip.vpo"
    COMMAND "${BARONY_CGCOMP}" -a -v "${src}/mesh.vp" "${gen}/mesh.vpo"
    COMMAND "${BARONY_CGCOMP}" -a -v "${src}/mesh_identity.vp" "${gen}/mesh_identity.vpo"
    COMMAND "${BARONY_CGCOMP}" -a -v "${src}/mesh_direct.vp" "${gen}/mesh_direct.vpo"
    COMMAND "${BARONY_CGCOMP}" -a -v "${src}/mesh_modulate.vp" "${gen}/mesh_modulate.vpo"
    COMMAND "${BARONY_CGCOMP}" -a -f "${src}/solid.fp" "${gen}/solid.fpo"
    COMMAND "${BARONY_CGCOMP}" -a -f "${src}/modulate.fp" "${gen}/modulate.fpo"
    COMMAND "${BARONY_CGCOMP}" -a -v "${src}/lit.vp" "${gen}/lit.vpo"
    COMMAND "${BARONY_CGCOMP}" -a -f "${src}/compose.fp" "${gen}/compose.fpo"
    COMMAND "${BARONY_CGCOMP}" -a -f "${src}/scene_solid.fp" "${gen}/scene_solid.fpo"
    COMMAND "${BARONY_CGCOMP}" -a -f "${src}/scene_modulate.fp" "${gen}/scene_modulate.fpo"
    COMMAND "${BARONY_CGCOMP}" -a -f "${src}/scene_compose.fp" "${gen}/scene_compose.fpo"
    COMMAND "${BARONY_PYTHON}" "${src}/embed.py" "${gen}"
    DEPENDS clip.vp mesh.vp mesh_identity.vp mesh_direct.vp mesh_modulate.vp solid.fp "modulate.fp" lit.vp compose.fp embed.py
            scene_solid.fp scene_modulate.fp scene_compose.fp
    VERBATIM)
add_library(barony_gpu STATIC gpu.cpp "${gen}/barony_programs.h")
target_compile_features(barony_gpu PRIVATE cxx_std_17)
target_compile_options(barony_gpu PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
target_include_directories(barony_gpu PRIVATE "${gen}" /opt/ps3dev/ppu/include)
target_link_directories(barony_gpu PUBLIC /opt/ps3dev/ppu/lib)
target_link_libraries(barony_gpu PUBLIC rsx gcm_sys sysutil rt lv2 m)
