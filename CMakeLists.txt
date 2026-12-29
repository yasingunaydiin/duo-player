cmake_minimum_required(VERSION 3.16)
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "")
project(Duo VERSION 0.1.0 LANGUAGES C CXX)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Emulator core only: no Qt frontend, OpenGL or debugger.
set(BUILD_QT_SDL OFF CACHE BOOL "" FORCE)
set(ENABLE_OGLRENDERER OFF CACHE BOOL "" FORCE)
set(ENABLE_GDBSTUB OFF CACHE BOOL "" FORCE)
set(DUO src/ui.cpp src/library.cpp src/emulator.cpp src/platform.cpp src/sound.cpp)
# melonDS's own Switch code is out of date and it can't skip drawing, so a patched copy is built.
# The original stays as it is.
set(MELON ${CMAKE_BINARY_DIR}/melonDS)
file(REMOVE_RECURSE ${MELON})
file(COPY third_party/melonDS DESTINATION ${CMAKE_BINARY_DIR})
execute_process(COMMAND patch -p1 -s -i ${CMAKE_SOURCE_DIR}/switch/melonDS.patch
    WORKING_DIRECTORY ${MELON} RESULT_VARIABLE patched)
if(NOT patched EQUAL 0)
    message(FATAL_ERROR "switch/melonDS.patch doesn't apply")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS switch/melonDS.patch)
if(NINTENDO_SWITCH)
    string(REPLACE "-O2" "-O3" CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE}") # faster drawing
endif()
add_subdirectory(${MELON} ${CMAKE_BINARY_DIR}/core EXCLUDE_FROM_ALL)

if(NINTENDO_SWITCH)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(SDL REQUIRED IMPORTED_TARGET sdl2 SDL2_ttf)

    add_executable(Duo src/main.cpp src/host_switch.cpp ${DUO})
    target_include_directories(Duo PRIVATE third_party)
    target_compile_options(Duo PRIVATE -Wall -Wextra -Wno-unused-parameter)
    target_link_libraries(Duo PRIVATE core ${SDL_STATIC_LDFLAGS})
    target_include_directories(Duo PRIVATE ${SDL_STATIC_INCLUDE_DIRS})
    nx_generate_nacp(OUTPUT Duo.nacp NAME "Duo" AUTHOR "Duo" VERSION "${PROJECT_VERSION}")
    nx_create_nro(Duo OUTPUT ${CMAKE_SOURCE_DIR}/duo.nro NACP Duo.nacp ICON ${CMAKE_SOURCE_DIR}/switch/icon.jpg ROMFS ${CMAKE_SOURCE_DIR}/assets)
    return()
endif()

find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL REQUIRED IMPORTED_TARGET sdl2 SDL2_ttf)

add_executable(Duo MACOSX_BUNDLE
    src/main.cpp src/host_mac.cpp ${DUO})
target_include_directories(Duo PRIVATE third_party)
target_compile_options(Duo PRIVATE -Wall -Wextra -Wno-unused-parameter)
target_link_libraries(Duo PRIVATE core PkgConfig::SDL)

file(GLOB RES RELATIVE ${CMAKE_SOURCE_DIR} CONFIGURE_DEPENDS assets/*.ttf)
if(EXISTS ${CMAKE_SOURCE_DIR}/mac/icon.icns)
    list(APPEND RES mac/icon.icns)
    set_target_properties(Duo PROPERTIES MACOSX_BUNDLE_ICON_FILE icon.icns)
endif()
target_sources(Duo PRIVATE ${RES})
set_source_files_properties(${RES} PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
set_target_properties(Duo PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_SOURCE_DIR}
    MACOSX_BUNDLE_BUNDLE_NAME "Duo"
    MACOSX_BUNDLE_GUI_IDENTIFIER "local.duo.app"
    MACOSX_BUNDLE_BUNDLE_VERSION "0.1.0"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "0.1.0")

# Optional check: cmake --build build --target emutest && ./build/emutest game.nds
add_executable(emutest EXCLUDE_FROM_ALL tests/emutest.cpp src/host_mac.cpp src/library.cpp src/emulator.cpp src/platform.cpp src/sound.cpp)
target_include_directories(emutest PRIVATE src)
target_link_libraries(emutest PRIVATE core PkgConfig::SDL)
set_target_properties(emutest PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
