cmake_minimum_required (VERSION 3.15)
project (fdnytas C CXX)

# Built the same way as BunnymodXT: MSVC, Win32, static CRT, hltas via Rust.
if (NOT MSVC)
	message (FATAL_ERROR "fdnytas must be built with MSVC (VS 2022). Use build.bat.")
endif ()
if (NOT CMAKE_GENERATOR_PLATFORM MATCHES "Win32")
	message (FATAL_ERROR "Only the Win32 platform is supported. Pass -A Win32 to CMake")
endif ()

set (CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_compile_definitions (WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)

# hltas (parser/writer, Rust + C++ wrapper), used unchanged like BunnymodXT does.
# The Rust bridge links the static CRT via external/hltas/.cargo/config.toml.
add_subdirectory (external/hltas EXCLUDE_FROM_ALL)

# MinHook (from SPTLib) built straight from source.
add_library (minhook STATIC
	external/SPTLib/Windows/minhook/src/buffer.c
	external/SPTLib/Windows/minhook/src/hook.c
	external/SPTLib/Windows/minhook/src/trampoline.c
	external/SPTLib/Windows/minhook/src/hde/hde32.c)
target_include_directories (minhook PUBLIC external/SPTLib/Windows/minhook/include)

# SPTLib (memory utilities and detour helpers).
add_library (sptlib STATIC
	external/SPTLib/sptlib.cpp
	external/SPTLib/MemUtils.cpp
	external/SPTLib/Windows/MemUtils_win.cpp
	external/SPTLib/Windows/DetoursUtils.cpp)
set_property (TARGET sptlib PROPERTY CXX_STANDARD 17)
target_include_directories (sptlib PUBLIC external/SPTLib)
target_link_libraries (sptlib PUBLIC minhook psapi)

add_library (fdnytas SHARED
	src/fdnytas.hpp
	src/dllmain.cpp
	src/util.cpp
	src/clock.cpp
	src/game.cpp
	src/tas.cpp
	src/recorder.cpp
	src/statelog.cpp
	src/profiles.cpp
	src/siminput.cpp
	src/speedrun.cpp
	src/dinput8.def)
target_link_options (fdnytas PRIVATE /MAP)
set_target_properties (fdnytas PROPERTIES
	OUTPUT_NAME dinput8
	CXX_STANDARD 17
	CXX_STANDARD_REQUIRED ON)
target_link_libraries (fdnytas PRIVATE hltas-cpp sptlib minhook winmm user32 advapi32)

# Deploy with: cmake --install build --config Release --prefix <game folder>
install (FILES $<TARGET_FILE:fdnytas> DESTINATION .)
