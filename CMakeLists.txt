cmake_minimum_required(VERSION 3.16)
project(keen4_recomp LANGUAGES C CXX)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

option(BUILD_PS4 "Build for PlayStation 4 (OpenOrbis)" OFF)
option(EUTHERPORT "Enable EutherPort (OrbisRecompProvisioner + fflate) for PS4" OFF)
set(EUTHERPORT_ROOT "" CACHE PATH "Path to OrbisRecompProvisioner")

include(${CMAKE_SOURCE_DIR}/generated/chunks.cmake)

set(RUNTIME_SOURCES
    ${CMAKE_SOURCE_DIR}/runtime/dos_runtime.c
    ${CMAKE_SOURCE_DIR}/runtime/dos_int21.c
    ${CMAKE_SOURCE_DIR}/runtime/dos_interp.c
    ${CMAKE_SOURCE_DIR}/runtime/cheat_menu.c
    ${CMAKE_SOURCE_DIR}/runtime/hw_ega.c
    ${CMAKE_SOURCE_DIR}/runtime/hw_pit_kbd.c
    ${CMAKE_SOURCE_DIR}/runtime/hw_audio.c
)

if(BUILD_PS4 OR CMAKE_CROSSCOMPILING)
    set(PS4_SOURCES
        ${CMAKE_SOURCE_DIR}/src/main_ps4.c
        ${CMAKE_SOURCE_DIR}/hal/hal_ps4.c
        ${RUNTIME_SOURCES}
        ${GENERATED_SOURCES}
    )

    if(EUTHERPORT)
        if(NOT EXISTS "${EUTHERPORT_ROOT}/CMakeLists.txt")
            message(FATAL_ERROR "EUTHERPORT=ON requires -DEUTHERPORT_ROOT=/path/to/OrbisRecompProvisioner")
        endif()
        set(ORBIS_PROVISIONER_BUILD_HARNESS OFF CACHE BOOL "" FORCE)
        set(ORBIS_PROVISIONER_BUILD_TESTS OFF CACHE BOOL "" FORCE)
        add_subdirectory("${EUTHERPORT_ROOT}" "${CMAKE_BINARY_DIR}/orbis_provisioner")
        list(APPEND PS4_SOURCES ${CMAKE_SOURCE_DIR}/eutherport/setup.cpp)
    endif()

    add_executable(keen4_recomp ${PS4_SOURCES})

    target_include_directories(keen4_recomp PRIVATE
        ${CMAKE_SOURCE_DIR}/runtime
        ${CMAKE_SOURCE_DIR}/generated
        ${CMAKE_SOURCE_DIR}/hal
        ${CMAKE_SOURCE_DIR}/eutherport
    )

    if(EUTHERPORT)
        target_compile_definitions(keen4_recomp PRIVATE EUTHERPORT_ENABLED=1)
        target_link_libraries(keen4_recomp PRIVATE OrbisRecompProvisioner)
    endif()

    target_compile_options(keen4_recomp PRIVATE
        -O2
        -Wno-unused-label
        -Wno-unused-variable
        -Wno-unused-parameter
    )

    target_link_options(keen4_recomp PRIVATE
        -fuse-ld=lld
        -nostdlib
        "-Wl,-pie,--eh-frame-hdr,-z,max-page-size=0x4000"
        "-Wl,--script=${OO_PS4_TOOLCHAIN}/link.x"
        "-L${OO_PS4_TOOLCHAIN}/lib"
        "${OO_PS4_TOOLCHAIN}/lib/crt1.o"
    )

    target_link_libraries(keen4_recomp PRIVATE
        SceVideoOut
        SceAudioOut
        ScePad
        SceUserService
        SceSystemService
        SceNet
        SceNetCtl
        SceSysmodule
        c m kernel
    )

    set_target_properties(keen4_recomp PROPERTIES SUFFIX ".elf")
else()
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
