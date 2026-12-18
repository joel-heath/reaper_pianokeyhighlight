cmake_minimum_required(VERSION 3.20)
project(reaper_pianokeyhighlight LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(reaper_pianokeyhighlight SHARED
    reaper_pianokeyhighlight/src/reaper_api.cpp
    reaper_pianokeyhighlight/src/settings.cpp
    reaper_pianokeyhighlight/src/note_cache.cpp
    reaper_pianokeyhighlight/src/piano_geometry.cpp
    reaper_pianokeyhighlight/src/theme_sprites.cpp
    reaper_pianokeyhighlight/src/overlay_renderer.cpp
    reaper_pianokeyhighlight/src/vblank_pacer.cpp
    reaper_pianokeyhighlight/src/dllmain.cpp
)

target_include_directories(reaper_pianokeyhighlight PRIVATE
    reaper_pianokeyhighlight/src
)

target_compile_definitions(reaper_pianokeyhighlight PRIVATE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    UNICODE
    _UNICODE
    REAPER_PIANOKEYHIGHLIGHT_EXPORTS
)

if(MSVC)
    target_compile_options(reaper_pianokeyhighlight PRIVATE /W4 /permissive- /utf-8)
endif()

target_link_libraries(reaper_pianokeyhighlight PRIVATE
    user32
    gdi32
    comctl32
    msimg32
    dwmapi
    dxgi
    winmm
    comdlg32
    windowscodecs
    shlwapi
    ole32
)

set_target_properties(reaper_pianokeyhighlight PROPERTIES
    PREFIX ""
    OUTPUT_NAME "reaper_pianokeyhighlight"
)
