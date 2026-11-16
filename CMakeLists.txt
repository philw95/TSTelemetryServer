#[[
This file is part of TSTelemetryServer.

Copyright (C) 2024 OrkenWhite.

TSTelemetryServer is free software: you can redistribute it and/or modify it 
under the terms of the GNU Lesser General Public License as published by the 
Free Software Foundation, either version 3 of the License, 
or (at your option) any later version.

TSTelemetryServer is distributed in the hope that it will be useful, 
but WITHOUT ANY WARRANTY; without even the implied warranty of 
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. 
See the GNU Lesser General Public License for more details.

You should have received a copy of the 
GNU Lesser General Public License along with TSTelemetryServer. 
If not, see <https://www.gnu.org/licenses/>. 
]]#

cmake_minimum_required(VERSION 3.15)

project(ts_telemetry_server)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED True)

set(JSON_BuildTests OFF CACHE INTERNAL "")

# nlohmann/json: use a local checkout in ./json if present, otherwise download it
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/json/CMakeLists.txt")
    add_subdirectory(json)
else()
    include(FetchContent)
    FetchContent_Declare(json
        GIT_REPOSITORY https://github.com/nlohmann/json.git
        GIT_TAG v3.11.3
        GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(json)
endif()

add_library(TSTelemetryServer SHARED 
    src/json_telemetry_serializer.cpp  
    src/network_handler.cpp  
    src/ts_telemetry_server.cpp
    src/event_queue.cpp 
    src/config_handler.cpp
    src/scs_variable_saver.cpp
)

if(WIN32)
    target_link_libraries(TSTelemetryServer PRIVATE wsock32 ws2_32)
    if (CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        target_link_options(TSTelemetryServer PRIVATE -static -static-libgcc -static-libstdc++)
    elseif (MSVC)
        set_property(TARGET TSTelemetryServer PROPERTY
                     MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        set(CMAKE_LINK_DEF_FILE_FLAG "/DEF:")
        target_sources(TSTelemetryServer PRIVATE src/TSTelemetryServer.def)
    endif()
endif()
if(MSVC)
  target_compile_options(TSTelemetryServer PRIVATE /W4)
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
  target_compile_options(TSTelemetryServer PRIVATE -Wall -Wextra -Wpedantic 
                         -Wcast-align -Wcast-qual -Wctor-dtor-privacy 
                         -Wdisabled-optimization -Wformat=2 -Winit-self 
                         -Wlogical-op -Wmissing-include-dirs -Wnoexcept 
                         -Wold-style-cast -Woverloaded-virtual 
                         -Wredundant-decls -Wshadow -Wsign-promo 
                         -Wstrict-null-sentinel -Wundef 
                         -fdiagnostics-show-option
                         $<$<CONFIG:DEBUG>:-ggdb>)
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
  target_compile_options(TSTelemetryServer PRIVATE
                         -Weverything
                         -Wno-c++98-compat
                         -Wno-c++98-compat-pedantic
                         -Wno-c++98-c++11-compat-pedantic
                         -Wno-documentation
                         -Wno-documentation-unknown-command
                         -Wno-padded
                         -Wno-newline-eof
                         -Wno-double-promotion
                         -Wno-global-constructors
                         -Wno-missing-variable-declarations
                         -Wno-exit-time-destructors
                         -Wno-unsafe-buffer-usage
                         -Wno-missing-prototypes
                         -Wno-covered-switch-default
                         -Wno-zero-as-null-pointer-constant
                         -Wno-weak-vtables
                         $<$<CONFIG:DEBUG>:-ggdb>)
endif()

target_link_libraries(TSTelemetryServer PRIVATE nlohmann_json::nlohmann_json)
if(UNIX)
    # dladdr() for locating TSTelemetryServer_channels.txt
    target_link_libraries(TSTelemetryServer PRIVATE ${CMAKE_DL_LIBS})
endif()
target_include_directories(TSTelemetryServer PRIVATE include)
