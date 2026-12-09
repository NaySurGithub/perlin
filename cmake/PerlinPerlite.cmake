include_guard(GLOBAL)

set(PERLITE_SOURCE_DIR "" CACHE PATH "Local Perlite checkout to embed instead of fetching it")
set(PERLITE_TAG "main" CACHE STRING "Perlite revision fetched when PERLITE_SOURCE_DIR is empty")

set(PERLITE_EMBED ON CACHE BOOL "" FORCE)
set(PERLITE_BUILD_EXE OFF CACHE BOOL "" FORCE)
set(PERLITE_BUILD_SHARED OFF CACHE BOOL "" FORCE)
set(PERLITE_BUILD_TESTS OFF CACHE BOOL "" FORCE)
if(EMSCRIPTEN)
    set(PERLITE_NETHERNET OFF CACHE BOOL "" FORCE)
    set(PERLITE_LEVELDB OFF CACHE BOOL "" FORCE)
endif()

# When both source archives are extracted side by side, build the updated server directly.
if(NOT PERLITE_SOURCE_DIR AND EXISTS "${CMAKE_CURRENT_LIST_DIR}/../../perlite-main/include/perlite/perlite.h")
    set(PERLITE_SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}/../../perlite-main")
endif()
if(PERLITE_SOURCE_DIR)
    get_filename_component(_perlite_dir "${PERLITE_SOURCE_DIR}" ABSOLUTE)
    set(_perlite_source "${_perlite_dir}")
    add_subdirectory("${_perlite_dir}" "${CMAKE_BINARY_DIR}/_deps/perlite-build")
else()
    include(FetchContent)
    FetchContent_Declare(perlite
        GIT_REPOSITORY https://github.com/theperlinproject/perlite.git
        GIT_TAG ${PERLITE_TAG}
        GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(perlite)
    set(_perlite_source "${perlite_SOURCE_DIR}")
    if(PERLITE_TAG STREQUAL "main")
        message(WARNING "Perlite is tracking the moving 'main' branch; set PERLITE_TAG to a tag or commit for reproducible builds")
    endif()
endif()

unset(_native_contract)
if(EXISTS "${_perlite_source}/include/perlite/perlite.h")
    file(STRINGS "${_perlite_source}/include/perlite/perlite.h" _native_contract REGEX "^#define PERLITE_NATIVE_GAMEPLAY_AND_HOST_PLUGINS 1$")
endif()
if(NOT _native_contract)
    message(FATAL_ERROR "Perlin requires the updated BDS-independent Perlite with host-plugin support. Set PERLITE_SOURCE_DIR to its checkout or update PERLITE_TAG.")
endif()

# Keep Bedrock-format world storage on Xbox. Only LevelDB needs the
# compatibility include; do not weaken WINAPI_FAMILY_APP or edit CPM files.
if(PERLIN_UWP AND TARGET leveldb)
    target_compile_options(leveldb PRIVATE
        "$<$<COMPILE_LANGUAGE:CXX>:/FI${CMAKE_CURRENT_LIST_DIR}/../packaging/xbox/LevelDbAppFileApi.hpp>")
    target_link_libraries(leveldb windowsapp)
endif()

# ServerIdentity persists the NetherNet identity using the desktop CreateFileW
# spelling. Compile just this source against the AppContainer-safe adapter.
if(PERLIN_UWP AND TARGET perlite_objects)
    set(_identity "${_perlite_source}/src/network/nethernet/ServerIdentity.cpp")
    if(EXISTS "${_identity}")
        set_property(SOURCE "${_identity}" TARGET_DIRECTORY perlite_objects APPEND PROPERTY
            COMPILE_OPTIONS "/FI${CMAKE_CURRENT_LIST_DIR}/../packaging/xbox/PerliteAppFileApi.hpp")
    endif()
endif()

# The singleplayer server speaks its own protocol, which can be older than Perlin's. Read it from
# Perlite's sources so Perlin logs in with that protocol instead of being turned away as too new.
set(_perlite_session "${_perlite_source}/src/network/session/SessionInternal.hpp")
if(EXISTS "${_perlite_session}")
    file(STRINGS "${_perlite_session}" _perlite_protocol REGEX "kProtocol = [0-9]+")
    file(STRINGS "${_perlite_session}" _perlite_version REGEX "kGameVersion = \"[0-9.]+\"")
    string(REGEX MATCH "[0-9]+" _perlite_protocol "${_perlite_protocol}")
    string(REGEX MATCH "[0-9][0-9.]*" _perlite_version "${_perlite_version}")
    if(_perlite_protocol AND _perlite_version)
        message(STATUS "Perlite speaks protocol ${_perlite_protocol} (${_perlite_version})")
        set_property(SOURCE "${CMAKE_CURRENT_LIST_DIR}/../src/client/features/singleplayer/EmbeddedServer.cpp"
            APPEND PROPERTY COMPILE_DEFINITIONS
            "PERLIN_PERLITE_PROTOCOL=${_perlite_protocol}" "PERLIN_PERLITE_VERSION=\"${_perlite_version}\"")
    endif()
endif()
