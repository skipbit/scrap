# Provides scrap_zlib, the zlib the code reading gzip files links against.
#
# On macOS that is the one the operating system carries. Elsewhere it is built
# from source and linked in, so that the binary needs no library at run time
# beyond the C library.

add_library(scrap_zlib INTERFACE)

if(APPLE)
    target_link_libraries(scrap_zlib INTERFACE z)
    return()
endif()

enable_language(C)
include(FetchContent)

# The options stay in this function's scope, away from the rest of the build.
function(scrap_fetch_zlib)
    set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)

    # CMake before 3.24 takes this option as part of the hash, and keeps the
    # timestamps of an archive without being asked.
    set(keep_archive_timestamps "")
    if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.24)
        set(keep_archive_timestamps DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    endif()

    FetchContent_Declare(zlib
        URL https://github.com/madler/zlib/releases/download/v1.4/zlib-1.4.tar.gz
        URL_HASH SHA256=02dd159783677a749c04adbdd02b55b8a2bcc7e054f51b76b549199a916ad584
        ${keep_archive_timestamps}
    )

    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
    set(ZLIB_BUILD_SHARED OFF)
    set(ZLIB_BUILD_STATIC ON)
    set(ZLIB_BUILD_TESTING OFF)
    set(ZLIB_INSTALL OFF)
    FetchContent_MakeAvailable(zlib)
endfunction()

scrap_fetch_zlib()
FetchContent_GetProperties(zlib)

target_link_libraries(scrap_zlib INTERFACE zlibstatic)

# Its headers are system headers here, as they are for every other dependency.
# zconf.h is generated into the build tree.
target_include_directories(scrap_zlib SYSTEM INTERFACE "${zlib_SOURCE_DIR}" "${zlib_BINARY_DIR}")
