cmake_minimum_required(VERSION 3.20)
project(halo1_coop LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")  # sin depender del runtime de VC++
add_compile_options(/utf-8 /W3 /wd4828)
add_compile_definitions(UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WINSOCK_DEPRECATED_NO_WARNINGS)
# Quita la carpeta local de las rutas de __FILE__ (Opus las mete en los binarios).
file(TO_NATIVE_PATH "${CMAKE_SOURCE_DIR}" source_dir_native)
add_compile_options("/d1trimfile:${source_dir_native}")

# Opus (audio). Solo la librería: sin pruebas, programas ni archivos de instalación.
set(OPUS_BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(OPUS_BUILD_PROGRAMS OFF CACHE BOOL "" FORCE)
set(OPUS_INSTALL_PKG_CONFIG_MODULE OFF CACHE BOOL "" FORCE)
set(OPUS_INSTALL_CMAKE_CONFIG_MODULE OFF CACHE BOOL "" FORCE)
add_subdirectory(deps/opus EXCLUDE_FROM_ALL)

add_library(imgui STATIC
    deps/imgui/imgui.cpp
    deps/imgui/imgui_draw.cpp
    deps/imgui/imgui_tables.cpp
    deps/imgui/imgui_widgets.cpp
    deps/imgui/backends/imgui_impl_win32.cpp
    deps/imgui/backends/imgui_impl_dx11.cpp
)
target_include_directories(imgui PUBLIC deps/imgui deps/imgui/backends)

add_library(minhook STATIC
    deps/minhook/src/buffer.c
    deps/minhook/src/hook.c
    deps/minhook/src/trampoline.c
    deps/minhook/src/hde/hde64.c
)
target_include_directories(minhook PUBLIC deps/minhook/include)

# Encabezados de NVENC/NVDEC (las DLL las trae el driver de NVIDIA).
add_library(nvcodec INTERFACE)
target_include_directories(nvcodec INTERFACE deps/nv-codec-headers/include)

# Mod dentro del juego (VERSION.dll en mcc\binaries\win64): captura y codifica los cuadrantes de J2-J4.
add_library(CoOpEvolvedGame SHARED
    src/game/dllmain.cpp
    src/game/proxy_version.cpp
    src/game/video.cpp
    src/game/encoder.cpp
    src/game/halo1_load.cpp
    src/game/halo1_players.cpp
    src/game/coop_follow.cpp
    src/game/friendly_fire.cpp
    src/game/extra_vehicles.cpp
    src/game/armor_colors.cpp
    src/game/name_tags.cpp
    src/game/p1_view.cpp
    src/game/aim.cpp
    src/game/skins.cpp
    src/game/local_players.cpp
    src/game/blit.cpp
    src/game/cinematic.cpp
    src/game/subtitles.cpp
    src/game/subtitle_copy.cpp
    src/game/host_menu.cpp
    src/game/log.cpp
    src/game/version.def
)
set_target_properties(CoOpEvolvedGame PROPERTIES OUTPUT_NAME VERSION)
target_link_libraries(CoOpEvolvedGame PRIVATE imgui minhook nvcodec d3d11 dxgi d3dcompiler ws2_32 ole32)

# Un solo programa para todos: al abrirlo se elige crear partida (host, jugador 1, con MCC) o unirse
# (jugadores 2-4, sin Halo).
add_executable(CoOpEvolved WIN32
    src/app/main.cpp
    src/app/app.rc
    src/app/ui_halo.cpp
    src/launcher/main.cpp
    src/launcher/pads.cpp
    src/launcher/net_server.cpp
    src/launcher/game_install.cpp
    src/launcher/audio_capture.cpp
    src/launcher/log.cpp
    src/client/main.cpp
    src/client/input.cpp
    src/client/net_client.cpp
    src/client/settings.cpp
    src/client/decoder.cpp
    src/client/renderer.cpp
    src/client/audio_player.cpp
)
# El recurso incluye imágenes: que se vuelva a compilar si cambian (ninja no lo detecta solo).
set_source_files_properties(src/app/app.rc PROPERTIES OBJECT_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/app/ui_text.png;${CMAKE_CURRENT_SOURCE_DIR}/src/app/logo.png;${CMAKE_CURRENT_SOURCE_DIR}/src/app/app.ico")
target_link_libraries(CoOpEvolved PRIVATE opus imgui nvcodec d3d11 dxgi d3dcompiler xinput shell32
                                      ws2_32 iphlpapi advapi32 mmdevapi ole32 winmm comctl32 windowscodecs)

# Solo para pruebas: "juego" falso que carga el mod (no se distribuye).
add_executable(CoOpEvolvedTestGame WIN32 tools/test_game.cpp)
target_link_libraries(CoOpEvolvedTestGame PRIVATE d3d11 dxgi winmm)
