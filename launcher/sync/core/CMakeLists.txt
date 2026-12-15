# PrismSync: sync core (Qt Core/Network only, no GUI). Linked into the launcher and the tests.
find_package(zstd CONFIG QUIET)
if(TARGET zstd::libzstd_shared)
    set(PRISMSYNC_ZSTD zstd::libzstd_shared)
elseif(TARGET zstd::libzstd_static)
    set(PRISMSYNC_ZSTD zstd::libzstd_static)
elseif(TARGET zstd::libzstd)
    set(PRISMSYNC_ZSTD zstd::libzstd)
else()
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(prismsync_zstd REQUIRED IMPORTED_TARGET libzstd)
    set(PRISMSYNC_ZSTD PkgConfig::prismsync_zstd)
endif()

set(PRISMSYNC_CORE_SOURCES
    backends/CloudBackend.h
    backends/BlockingHttp.h backends/BlockingHttp.cpp
    backends/LocalFolderBackend.h backends/LocalFolderBackend.cpp
    backends/KoofrBackend.h backends/KoofrBackend.cpp
    backends/WebDavBackend.h backends/WebDavBackend.cpp
    Manifest.h Manifest.cpp
    ManifestBuilder.h ManifestBuilder.cpp
    BlobStore.h BlobStore.cpp
    ModResolver.h ModResolver.cpp
    SyncPlanner.h SyncPlanner.cpp
    PlaytimeLedger.h PlaytimeLedger.cpp
    PlaySessions.h PlaySessions.cpp
    PlaytimeStats.h PlaytimeStats.cpp
    InstanceLock.h InstanceLock.cpp
    CloudCleanup.h CloudCleanup.cpp
    RemoteLayout.h
    SyncEngine.h SyncEngine.cpp
)

add_library(PrismSyncCore STATIC ${PRISMSYNC_CORE_SOURCES})
target_include_directories(PrismSyncCore PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_include_directories(PrismSyncCore PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
set_target_properties(PrismSyncCore PROPERTIES AUTOMOC ON)
target_link_libraries(PrismSyncCore PUBLIC
    Qt${QT_VERSION_MAJOR}::Core
    Qt${QT_VERSION_MAJOR}::Network
    PRIVATE
    Launcher_murmur2
    ${PRISMSYNC_ZSTD}
)
if(TARGET PkgConfig::tomlplusplus)
    target_link_libraries(PrismSyncCore PRIVATE PkgConfig::tomlplusplus)
else()
    target_link_libraries(PrismSyncCore PRIVATE tomlplusplus::tomlplusplus)
endif()
