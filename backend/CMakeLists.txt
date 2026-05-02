cmake_minimum_required(VERSION 3.16)
project(FamilyLedger CXX C)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_compile_definitions(CPPHTTPLIB_NO_SSL)

# Fix MSVC reading UTF-8 source files on non-UTF-8 systems (e.g. CP950 zh-TW)
if(MSVC)
    add_compile_options(/utf-8)
endif()

include(FetchContent)

FetchContent_Declare(httplib
    GIT_REPOSITORY https://github.com/yhirose/cpp-httplib.git
    GIT_TAG v0.18.1
    GIT_SHALLOW TRUE
)
set(HTTPLIB_COMPILE OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(httplib)

FetchContent_Declare(nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG v3.11.3
    GIT_SHALLOW TRUE
)
set(JSON_BuildTests OFF CACHE BOOL "" FORCE)
set(JSON_Install OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(nlohmann_json)

FetchContent_Declare(sqlite3_src
    URL https://www.sqlite.org/2024/sqlite-amalgamation-3450200.zip
    DOWNLOAD_EXTRACT_TIMESTAMP ON
)
FetchContent_MakeAvailable(sqlite3_src)
add_library(sqlite3_lib STATIC ${sqlite3_src_SOURCE_DIR}/sqlite3.c)
target_include_directories(sqlite3_lib PUBLIC ${sqlite3_src_SOURCE_DIR})
if(UNIX)
    target_link_libraries(sqlite3_lib PUBLIC dl pthread)
endif()

set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
# miniz 2.2.0 declares cmake_minimum_required(VERSION 2.8.x),
# which CMake 4.x no longer supports. Allow older policy defaults.
set(CMAKE_POLICY_VERSION_MINIMUM 3.5 CACHE STRING "" FORCE)
FetchContent_Declare(miniz
    GIT_REPOSITORY https://github.com/richgel999/miniz.git
    GIT_TAG 2.2.0
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(miniz)

add_executable(family_ledger
    src/main.cpp
    src/database.cpp
    src/excel_writer.cpp
    src/excel_reader.cpp
    src/config_manager.cpp
    src/dialogs.cpp
)

target_include_directories(family_ledger PRIVATE src)

target_link_libraries(family_ledger PRIVATE
    httplib::httplib
    nlohmann_json::nlohmann_json
    sqlite3_lib
    miniz
)

if(WIN32)
    target_link_libraries(family_ledger PRIVATE ws2_32)
endif()

# Embed UTF-8 active-code-page manifest so fopen / std::filesystem work with
# Traditional Chinese paths on Windows zh-TW (otherwise narrow strings are
# interpreted as Big5 and miniz/sqlite fail on non-ASCII filenames).
if(MSVC)
    target_sources(family_ledger PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/app.manifest)
endif()
if(UNIX)
    target_link_libraries(family_ledger PRIVATE pthread)
endif()

add_custom_command(TARGET family_ledger POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        ${CMAKE_SOURCE_DIR}/../frontend
        $<TARGET_FILE_DIR:family_ledger>/frontend
    COMMENT "Copying frontend to output directory"
)
