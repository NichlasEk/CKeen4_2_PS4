cmake_minimum_required(VERSION 3.16)
project(keen4_recomp C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)

option(BUILD_PS4 "Build for PlayStation 4 (OpenOrbis)" OFF)
option(EUTHERPORT "Enable EutherPort (OrbisRecompProvisioner + fflate) for PS4" OFF)

include(${CMAKE_SOURCE_DIR}/generated/chunks.cmake)

set(RUNTIME_SOURCES
    ${CMAKE_SOURCE_DIR}/runtime/dos_runtime.c
    ${CMAKE_SOURCE_DIR}/runtime/dos_int21.c
    ${CMAKE_SOURCE_DIR}/runtime/dos_interp.c
    ${CMAKE_SOURCE_DIR}/runtime/hw_ega.c
    ${CMAKE_SOURCE_DIR}/runtime/hw_pit_kbd.c
    ${CMAKE_SOURCE_DIR}/runtime/hw_audio.c
)

if(NOT BUILD_PS4)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(SDL2 REQUIRED sdl2)

    add_executable(keen4_recomp
        ${CMAKE_SOURCE_DIR}/src/main_linux.c
        ${CMAKE_SOURCE_DIR}/hal/hal_sdl2.c
        ${RUNTIME_SOURCES}
        ${GENERATED_SOURCES}
    )

    target_include_directories(keen4_recomp PRIVATE
        ${CMAKE_SOURCE_DIR}/runtime
        ${CMAKE_SOURCE_DIR}/generated
        ${CMAKE_SOURCE_DIR}/hal
        ${SDL2_INCLUDE_DIRS}
    )

    target_compile_options(keen4_recomp PRIVATE
        -O2
        -Wall
        -Wno-unused-label
        -Wno-infinite-recursion
    )

    target_link_libraries(keen4_recomp PRIVATE
        ${SDL2_LIBRARIES}
        m
    )
endif()
