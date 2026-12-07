# =============================================================================
#  Process Monitoring Dashboard - Build configuration
#  A Linux-based C++17 web application that monitors real processes and
#  system resources through the /proc filesystem and displays them in a
#  modern web dashboard.
#
#  Build:
#      mkdir -p build && cd build
#      cmake .. && cmake --build . -j$(nproc)
# =============================================================================

cmake_minimum_required(VERSION 3.16)
project(ProcessMonitoringDashboard VERSION 1.0.0 LANGUAGES CXX)

# ---- Language / build settings ----------------------------------------------
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

add_compile_options(-Wall -Wextra)

# ---- Threads (POSIX pthreads) ------------------------------------------------
find_package(Threads REQUIRED)

# ---- SQLite3 ------------------------------------------------------------------
# Prefer the built-in FindSQLite3 module (CMake >= 3.14); fall back to a
# manual lookup for older CMake versions. Both paths link libsqlite3.
find_package(SQLite3 QUIET)
if(SQLite3_FOUND)
    set(PMD_SQLITE_LIB SQLite::SQLite3)
else()
    find_path(SQLITE3_INCLUDE_DIR sqlite3.h)
    find_library(SQLITE3_LIBRARY NAMES sqlite3)
    if(NOT SQLITE3_INCLUDE_DIR OR NOT SQLITE3_LIBRARY)
        message(FATAL_ERROR
            "SQLite3 development files not found.\n"
            "Install them with:  sudo apt install -y libsqlite3-dev")
    endif()
    add_library(SQLite3_manual UNKNOWN IMPORTED)
    set_target_properties(SQLite3_manual PROPERTIES
        IMPORTED_LOCATION "${SQLITE3_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${SQLITE3_INCLUDE_DIR}")
    set(PMD_SQLITE_LIB SQLite3_manual)
endif()

# ---- Core library sources (shared by the app and the unit tests) ---------------
set(PMD_LIBRARY_SOURCES
    src/Utils.cpp
    src/Config.cpp
    src/HttpServer.cpp
    src/SystemMonitor.cpp
    src/ProcessMonitor.cpp
    src/ProcessManager.cpp
    src/DatabaseManager.cpp
)

# ---- Main application ----------------------------------------------------------
add_executable(ProcessMonitoringDashboard
    main.cpp
    ${PMD_LIBRARY_SOURCES}
    src/MonitorService.cpp
    src/ApiRoutes.cpp
)
target_include_directories(ProcessMonitoringDashboard PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(ProcessMonitoringDashboard PRIVATE
    ${PMD_SQLITE_LIB} Threads::Threads)

# ---- Unit tests -----------------------------------------------------------------
option(PMD_BUILD_TESTS "Build the unit test executables" ON)
if(PMD_BUILD_TESTS)
    enable_testing()
    foreach(PMD_TEST test_system_monitor test_process_monitor test_process_manager)
        add_executable(${PMD_TEST} tests/${PMD_TEST}.cpp ${PMD_LIBRARY_SOURCES})
        target_include_directories(${PMD_TEST} PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/include)
        target_link_libraries(${PMD_TEST} PRIVATE
            ${PMD_SQLITE_LIB} Threads::Threads)
        add_test(NAME ${PMD_TEST} COMMAND ${PMD_TEST})
    endforeach()
endif()

# ---- Frontend assets -------------------------------------------------------------
# Copy templates/ and static/ into the build directory so the server finds them
# whether it is launched from the build directory or the project root. An
# ALWAYS-running custom target guarantees assets are refreshed even when only
# frontend files changed since the last build.
add_custom_target(copy_frontend_assets ALL
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            ${CMAKE_CURRENT_SOURCE_DIR}/templates ${CMAKE_BINARY_DIR}/templates
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            ${CMAKE_CURRENT_SOURCE_DIR}/static ${CMAKE_BINARY_DIR}/static
    COMMENT "Copying frontend assets into build directory"
    VERBATIM)
