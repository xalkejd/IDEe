cmake_minimum_required(VERSION 3.20)

if(APPLE)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "12.0" CACHE STRING "Minimum macOS")
endif()

project(IDEe
    VERSION 1.0
    LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Build and run the disk-backed document engine tests without installing GTK.
# Useful on CI and on machines where the full IDE dependencies are unavailable.
option(IDEE_BUILD_CORE_TESTS_ONLY "Build core tests without GTK, GtkSourceView or libuv" OFF)
if(IDEE_BUILD_CORE_TESTS_ONLY)
    enable_testing()
    add_executable(idee_virtual_document_tests
        src/editor/VirtualTextDocument.cpp
        tests/VirtualTextDocumentTests.cpp
    )
    add_executable(idee_structure_tests
        src/editor/Structure.cpp
        tests/StructurePerformanceTests.cpp
    )
    foreach(test_target idee_virtual_document_tests idee_structure_tests)
        target_include_directories(${test_target} PRIVATE ${PROJECT_SOURCE_DIR}/include)
        if(MSVC)
            target_compile_options(${test_target} PRIVATE /W4)
        else()
            target_compile_options(${test_target} PRIVATE -Wall -Wextra -Wpedantic)
        endif()
    endforeach()
    add_test(NAME VirtualTextDocument COMMAND idee_virtual_document_tests)
    add_test(NAME StructurePerformance COMMAND idee_structure_tests)
    return()
endif()

include(FetchContent)
find_package(PkgConfig REQUIRED)

# GtkFileDialog / GtkAlertDialog richiedono GTK >= 4.10
pkg_check_modules(GTK4 REQUIRED IMPORTED_TARGET gtk4>=4.10)
pkg_check_modules(GTKSOURCEVIEW REQUIRED IMPORTED_TARGET gtksourceview-5>=5.16)
pkg_check_modules(LIBUV REQUIRED IMPORTED_TARGET libuv)

# cpp-httplib (header-only), scaricata da CMake
FetchContent_Declare(httplib
    GIT_REPOSITORY https://github.com/yhirose/cpp-httplib.git
    GIT_TAG        v0.18.3
)
set(HTTPLIB_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(httplib)

set(SOURCES
    src/main.cpp
    src/ui/Theme.cpp
    src/app/Application.cpp
    src/app/ActivityLog.cpp
    src/app/I18n.cpp
    src/app/MemoryManager.cpp
    src/ui/FindBar.cpp
    src/ui/HistoryDialog.cpp
    src/ui/OutlinePanel.cpp
    src/editor/Structure.cpp
    src/editor/PagedTextFile.cpp
    src/editor/VirtualTextDocument.cpp
    src/editor/LineNumbers.cpp
    src/app/ApplicationFiles.cpp
    src/editor/Editor.cpp
    src/editor/OutputPanel.cpp
    src/editor/ProjectTree.cpp
    src/compiler/Compiler.cpp
    src/compiler/ProcessRunner.cpp
    src/web/LocalServer.cpp
    src/web/WebSearch.cpp
)

set(IDEE_EXTRA_SOURCES "")
if(WIN32)
    enable_language(RC)
    list(APPEND IDEE_EXTRA_SOURCES resources/windows/idee.rc)
endif()

add_executable(IDEe ${SOURCES} ${IDEE_EXTRA_SOURCES})

target_include_directories(IDEe PRIVATE
    ${PROJECT_SOURCE_DIR}/include
)

target_link_libraries(IDEe PRIVATE
    PkgConfig::GTK4
    PkgConfig::GTKSOURCEVIEW
    PkgConfig::LIBUV
    httplib::httplib
)

if(WIN32)
    target_link_libraries(IDEe PRIVATE ws2_32 psapi)
    target_compile_definitions(IDEe PRIVATE _WIN32_WINNT=0x0A00 NOMINMAX WIN32_LEAN_AND_MEAN)
    # Release: nessuna finestra console dietro l'IDE
    if(NOT CMAKE_BUILD_TYPE STREQUAL "Debug")
        set_target_properties(IDEe PROPERTIES WIN32_EXECUTABLE ON)
        if(MINGW)
            target_link_options(IDEe PRIVATE -mwindows)
        endif()
    endif()
endif()

if(MSVC)
    target_compile_options(IDEe PRIVATE /W4)
else()
    target_compile_options(IDEe PRIVATE -Wall -Wextra -Wpedantic)
endif()

set_target_properties(IDEe PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/bin"
)

# ---- Installazione (Linux) -------------------------------------------------
if(UNIX AND NOT APPLE)
    include(GNUInstallDirs)
    install(TARGETS IDEe RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
    install(FILES packaging/linux/idee.desktop
            DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
    install(FILES resources/icons/idee-256.png
            DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/256x256/apps
            RENAME idee.png)
    install(FILES resources/icons/idee.svg
            DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
endif()
