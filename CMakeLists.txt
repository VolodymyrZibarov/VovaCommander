cmake_minimum_required(VERSION 3.22)
project(VovaCommander VERSION 0.1.0 LANGUAGES CXX)

if(WIN32 AND NOT MSVC)
    message(FATAL_ERROR "Use MSVC to build VovaCommander on Windows.")
endif()

find_package(Qt6 6.10.3 EXACT REQUIRED COMPONENTS Widgets)
qt_standard_project_setup()

qt_add_executable(VovaCommander WIN32
    src/main.cpp
    src/CommandLine.cpp
    src/CommandLine.h
    src/CommanderWindow.cpp
    src/CommanderWindow.h
    src/FilePanel.cpp
    src/FilePanel.h
    src/FilePrograms.cpp
    src/FilePrograms.h
    src/Terminal.cpp
    src/Terminal.h
)

target_compile_features(VovaCommander PRIVATE cxx_std_17)
target_link_libraries(VovaCommander PRIVATE Qt6::Widgets)
if(MSVC)
    target_compile_options(VovaCommander PRIVATE /utf-8)
endif()
