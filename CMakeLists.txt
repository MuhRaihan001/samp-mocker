cmake_minimum_required(VERSION 3.16)
project(pawn-mocker LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# index.cpp already pulls in src/*.cpp via unity-build #includes.
set(PLUGIN_SOURCES
    index.cpp
    sdk/amxplugin.cpp
)

if(WIN32)
    list(APPEND PLUGIN_SOURCES pawn-mocker.def)
endif()

add_library(pawn-mocker SHARED ${PLUGIN_SOURCES})

# Produce pawn-mocker.dll / pawn-mocker.so without a leading "lib" prefix.
set_target_properties(pawn-mocker PROPERTIES
    PREFIX ""
    OUTPUT_NAME "pawn-mocker"
)

target_include_directories(pawn-mocker PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/sdk
    ${CMAKE_CURRENT_SOURCE_DIR}/sdk/amx
)

if(WIN32)
    target_compile_definitions(pawn-mocker PRIVATE WIN32 HAVE_STDINT_H _CRT_SECURE_NO_WARNINGS)
    target_link_libraries(pawn-mocker PRIVATE ws2_32)
    if(MSVC)
        target_compile_options(pawn-mocker PRIVATE /W3)
    else()
        # MinGW 32-bit
        target_compile_options(pawn-mocker PRIVATE -m32 -Wall -Wextra)
        target_link_options(pawn-mocker PRIVATE -m32 -Wl,--enable-stdcall-fixup)
    endif()
else()
    # SA-MP server on Linux is 32-bit x86.
    target_compile_definitions(pawn-mocker PRIVATE LINUX HAVE_STDINT_H)
    target_compile_options(pawn-mocker PRIVATE -m32 -fPIC -fvisibility=hidden -Wall -Wextra)
    target_link_options(pawn-mocker PRIVATE -m32)
endif()
