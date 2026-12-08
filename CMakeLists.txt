cmake_minimum_required(VERSION 3.20)
project(MrReckoMR303 VERSION 1.0.0 LANGUAGES CXX C)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(MR303_CORE_SOURCES
    third_party/shine_mp3.c
    src/core/third_party_impl.cpp
    src/core/audio_io.cpp
    src/core/midi_mapper.cpp
    src/core/sp303_machine.cpp
    src/dsp/sp303_effects.cpp
    src/dsp/voice_engine.cpp
    src/ui/sp303_renderer.cpp
)

add_library(mr303_core STATIC ${MR303_CORE_SOURCES})
target_include_directories(mr303_core PUBLIC src third_party)

if(WIN32)
    enable_language(RC)
    add_executable(MrRecko-MR303 WIN32
        src/platform/win32_main.cpp
        src/platform/asio_host.cpp
        src/platform/settings_dialog.cpp
        src/platform/song_arranger_window.cpp
        src/platform/sample_browser_dialog.cpp
        src/platform/mr303.rc
    )
    target_link_libraries(MrRecko-MR303 PRIVATE
        mr303_core
        winmm
        comdlg32
        comctl32
        shell32
        dwmapi
        gdi32
        user32
        ole32
        uuid
    )
    if(MINGW)
        target_compile_definitions(MrRecko-MR303 PRIVATE MR303_EMBED_MANIFEST)
        target_link_options(MrRecko-MR303 PRIVATE -static -static-libgcc -static-libstdc++ -municode)
    endif()
    if(MSVC)
        target_sources(MrRecko-MR303 PRIVATE src/platform/mr303.manifest)
        target_compile_options(MrRecko-MR303 PRIVATE /W3 /utf-8 /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS)
        target_compile_options(mr303_core PRIVATE /W3 /utf-8 /D_CRT_SECURE_NO_WARNINGS)
    endif()
else()
    target_link_libraries(mr303_core PUBLIC pthread m dl)
endif()

add_executable(mr303_tests tests/sp303_tests.cpp)
target_link_libraries(mr303_tests PRIVATE mr303_core)
if(MINGW)
    target_link_options(mr303_tests PRIVATE -static -static-libgcc -static-libstdc++)
endif()
