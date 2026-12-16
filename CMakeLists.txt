cmake_minimum_required(VERSION 3.22)
if(POLICY CMP0141)
    cmake_policy(SET CMP0141 NEW)
endif()
project(VovaCommander VERSION 0.3.0 LANGUAGES CXX)

if(WIN32 AND NOT MSVC)
    message(FATAL_ERROR "Use MSVC to build VovaCommander on Windows.")
endif()

find_package(Qt6 6.10.3 EXACT REQUIRED COMPONENTS Widgets Concurrent)
qt_standard_project_setup()

set(commander_sources
    src/CommandLine.cpp
    src/CommandLine.h
    src/CommanderWindow.cpp
    src/CommanderWindow.h
    src/DriveBar.cpp
    src/DriveBar.h
    src/DirectoryScan.cpp
    src/DirectoryScan.h
    src/FilePanel.cpp
    src/FilePanel.h
    src/FilePrograms.cpp
    src/FilePrograms.h
    src/FileSize.h
    src/FileSearch.cpp
    src/FileSearch.h
    src/FileConflicts.cpp
    src/FileConflicts.h
    src/FileOperations_p.h
    src/FileRemoval.cpp
    src/OperationProgress.cpp
    src/FileTransfer.cpp
    src/FileTransfer.h
    src/FileNames.h
    src/MultiRename.cpp
    src/MultiRename.h
    src/NetworkTask.cpp
    src/NetworkTask.h
    src/OperationQueue.cpp
    src/OperationQueue.h
    src/PaneIntegration.cpp
    src/PaneIntegration.h
    src/QuickView.cpp
    src/QuickView.h
    src/Terminal.cpp
    src/Terminal.h
    src/UserSettings.h
    src/ZipBrowser.cpp
    src/ZipBrowser.h
)

qt_add_executable(VovaCommander WIN32 src/main.cpp ${commander_sources})
target_compile_features(VovaCommander PRIVATE cxx_std_17)
target_compile_definitions(VovaCommander PRIVATE VOVACOMMANDER_VERSION="${PROJECT_VERSION}")
target_link_libraries(VovaCommander PRIVATE Qt6::Widgets Qt6::Concurrent)
target_precompile_headers(VovaCommander PRIVATE src/Pch.h)

option(VOVACOMMANDER_USE_CCACHE "Use ccache when it is available" ON)
if(VOVACOMMANDER_USE_CCACHE AND NOT DEFINED CMAKE_CXX_COMPILER_LAUNCHER
   AND CMAKE_GENERATOR MATCHES "Ninja|Makefiles")
    find_program(VOVACOMMANDER_CCACHE_EXECUTABLE NAMES ccache
        HINTS "${CMAKE_CURRENT_SOURCE_DIR}/build/tools/ccache")
    if(VOVACOMMANDER_CCACHE_EXECUTABLE)
        if(MSVC)
            # Depend mode tracks the headers reported by MSVC through /showIncludes.
            set(cache_environment CCACHE_DEPEND=1 CCACHE_SLOPPINESS=time_macros)
            if(POLICY CMP0141)
                set_property(TARGET VovaCommander PROPERTY MSVC_DEBUG_INFORMATION_FORMAT
                    "$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>")
            endif()
        else()
            set(cache_environment CCACHE_SLOPPINESS=pch_defines,time_macros)
        endif()
        set_property(TARGET VovaCommander PROPERTY CXX_COMPILER_LAUNCHER
            "${CMAKE_COMMAND}" -E env ${cache_environment} "${VOVACOMMANDER_CCACHE_EXECUTABLE}")
    endif()
endif()

qt_add_resources(VovaCommander app_icon
    PREFIX "/"
    BASE assets
    FILES assets/vovacommander.ico
)
if(MSVC)
    target_compile_options(VovaCommander PRIVATE /utf-8)
endif()

if(WIN32)
    set_source_files_properties(assets/vovacommander.rc PROPERTIES
        OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/assets/vovacommander.ico")
    target_sources(VovaCommander PRIVATE assets/vovacommander.rc)
    target_link_libraries(VovaCommander PRIVATE ole32 shell32 shlwapi comctl32 uuid mpr)
    set(framework "$ENV{WINDIR}/Microsoft.NET/Framework64/v4.0.30319")
    set(zip_reader "${CMAKE_CURRENT_BINARY_DIR}/ZipReader.exe")
    file(TO_NATIVE_PATH "${framework}" references)
    file(TO_NATIVE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/src/ZipReader.cs" zip_source)
    add_custom_command(OUTPUT "${zip_reader}"
        COMMAND "${framework}/csc.exe" /nologo /optimize+ /platform:x64
            "/reference:${references}\\System.IO.Compression.dll"
            "/reference:${references}\\System.IO.Compression.FileSystem.dll"
            /out:ZipReader.exe "${zip_source}"
        DEPENDS src/ZipReader.cs VERBATIM)
    add_custom_target(BuildZipReader DEPENDS "${zip_reader}")
    add_dependencies(VovaCommander BuildZipReader)
    set(local_install_dir "${CMAKE_CURRENT_SOURCE_DIR}/install")
    if(CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
        set(CMAKE_INSTALL_PREFIX "${local_install_dir}" CACHE PATH "Install directory" FORCE)
    endif()

    # Deploy the compiler runtime DLLs beside the executable for app-local use.
    file(TO_CMAKE_PATH "$ENV{VCToolsRedistDir}" msvc_redist_dir)
    string(TOLOWER "${MSVC_CXX_ARCHITECTURE_ID}" msvc_arch)
    if(msvc_redist_dir)
        file(GLOB msvc_runtime_dlls "${msvc_redist_dir}/${msvc_arch}/Microsoft.VC*.CRT/*.dll")
    endif()
    if(NOT msvc_runtime_dlls)
        message(FATAL_ERROR "The MSVC runtime DLLs were not found. Configure from an x64 Native Tools Command Prompt with the MSVC redistributable files installed.")
    endif()

    install(CODE [[
        if(CMAKE_INSTALL_CONFIG_NAME MATCHES "^[Dd][Ee][Bb][Uu][Gg]$")
            message(STATUS "Skipping the portable package for the Debug configuration.")
            return()
        endif()
    ]])
    install(SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/cmake/CleanLocalInstall.cmake")
    install(TARGETS VovaCommander RUNTIME DESTINATION ".")
    install(FILES "${zip_reader}" LICENSE ${msvc_runtime_dlls} DESTINATION ".")
    qt_generate_deploy_app_script(
        TARGET VovaCommander
        OUTPUT_SCRIPT deploy_app
        NO_COMPILER_RUNTIME
        NO_TRANSLATIONS
    )
    install(CODE [[
        set(QT_DEPLOY_BIN_DIR ".")
        set(QT_DEPLOY_LIB_DIR ".")
    ]])
    install(SCRIPT "${deploy_app}")

    add_custom_target(VovaCommanderPackage ALL
        COMMAND "${CMAKE_COMMAND}" --install "${CMAKE_CURRENT_BINARY_DIR}"
            --config "$<CONFIG>" --prefix "${local_install_dir}"
        DEPENDS VovaCommander
        COMMENT "Refreshing the portable install folder"
        VERBATIM
    )
endif()

option(VOVACOMMANDER_TESTS "Build Qt regression tests" OFF)
if(VOVACOMMANDER_TESTS)
    enable_testing()
    find_package(Qt6 6.10.3 EXACT REQUIRED COMPONENTS Test)
    qt_add_executable(CommanderTests tests/CommanderTests.cpp ${commander_sources})
    set_target_properties(CommanderTests PROPERTIES WIN32_EXECUTABLE FALSE)
    target_compile_features(CommanderTests PRIVATE cxx_std_17)
    target_include_directories(CommanderTests PRIVATE src)
    target_link_libraries(CommanderTests PRIVATE Qt6::Test Qt6::Widgets Qt6::Concurrent)
    target_precompile_headers(CommanderTests PRIVATE src/Pch.h)
    if(WIN32)
        add_dependencies(CommanderTests BuildZipReader)
        target_compile_options(CommanderTests PRIVATE /utf-8)
        target_link_libraries(CommanderTests PRIVATE ole32 shell32 shlwapi comctl32 uuid mpr)
    endif()
    add_test(NAME CommanderTests COMMAND CommanderTests)
    set_tests_properties(CommanderTests PROPERTIES TIMEOUT 60)
endif()
