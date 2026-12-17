cmake_minimum_required(VERSION 3.22)
project(linux-snow VERSION 1.0.0 LANGUAGES CXX C)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

option(BUILD_TESTING "Build unit tests" ON)

find_package(Qt6 REQUIRED COMPONENTS
    Core
    Gui
    Widgets
    OpenGL
    DBus
)

find_package(LayerShellQt REQUIRED)
find_package(PkgConfig QUIET)

set(LINUX_SNOW_HAS_WAYLAND_IDLE 0)
set(LINUX_SNOW_HAS_PIPEWIRE 0)
set(LINUX_SNOW_IDLE_PROTO_SOURCES)
if(PkgConfig_FOUND)
    pkg_check_modules(PIPEWIRE QUIET IMPORTED_TARGET libpipewire-0.3)
    if(PIPEWIRE_FOUND)
        set(LINUX_SNOW_HAS_PIPEWIRE 1)
    endif()
    pkg_check_modules(WAYLAND_CLIENT QUIET IMPORTED_TARGET wayland-client)
    pkg_check_modules(WAYLAND_PROTOCOLS QUIET wayland-protocols)
    find_program(WAYLAND_SCANNER_EXECUTABLE NAMES wayland-scanner)
    if(WAYLAND_CLIENT_FOUND AND WAYLAND_PROTOCOLS_FOUND AND WAYLAND_SCANNER_EXECUTABLE)
        pkg_get_variable(WAYLAND_PROTOCOLS_DIR wayland-protocols pkgdatadir)
        set(EXT_IDLE_XML "${WAYLAND_PROTOCOLS_DIR}/staging/ext-idle-notify/ext-idle-notify-v1.xml")
        if(EXISTS "${EXT_IDLE_XML}")
            set(LINUX_SNOW_HAS_WAYLAND_IDLE 1)
            set(IDLE_PROTO_H "${CMAKE_CURRENT_BINARY_DIR}/wayland-ext-idle-notify-v1-client-protocol.h")
            set(IDLE_PROTO_C "${CMAKE_CURRENT_BINARY_DIR}/wayland-ext-idle-notify-v1-protocol.c")
            add_custom_command(
                OUTPUT "${IDLE_PROTO_H}" "${IDLE_PROTO_C}"
                COMMAND "${WAYLAND_SCANNER_EXECUTABLE}" client-header "${EXT_IDLE_XML}" "${IDLE_PROTO_H}"
                COMMAND "${WAYLAND_SCANNER_EXECUTABLE}" private-code "${EXT_IDLE_XML}" "${IDLE_PROTO_C}"
                DEPENDS "${EXT_IDLE_XML}"
                COMMENT "Generating ext-idle-notify-v1 Wayland protocol bindings"
            )
            set_source_files_properties("${IDLE_PROTO_C}" PROPERTIES COMPILE_FLAGS "-w")
            list(APPEND LINUX_SNOW_IDLE_PROTO_SOURCES "${IDLE_PROTO_H}" "${IDLE_PROTO_C}")
        endif()
    endif()
endif()

add_library(linux_snow_core STATIC
    src/Config.h
    src/Config.cpp
    src/GpuEnv.h
    src/PlatformSupport.h
    src/DBusBridge.h
    src/DBusBridge.cpp
    src/WlrootsBridge.h
    src/WlrootsBridge.cpp
    src/SnowSimulation.h
    src/SnowSimulation.cpp
)

target_include_directories(linux_snow_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(linux_snow_core PUBLIC
    Qt6::Core
    Qt6::Gui
    Qt6::DBus
)
target_compile_definitions(linux_snow_core PUBLIC
    LINUX_SNOW_HAS_PIPEWIRE=${LINUX_SNOW_HAS_PIPEWIRE}
)
target_compile_options(linux_snow_core PRIVATE
    -Wall
    -Wextra
    -Wpedantic
)

set(LINUX_SNOW_SETTINGS_SOURCES
    src/SettingsDialog.h
    src/SettingsDialog.cpp
    src/ui/SettingsWidgets.h
    src/ui/SettingsWidgets.cpp
    src/ui/SettingsTheme.h
    src/ui/SettingsTheme.cpp
    src/ui/SettingsSnowTab.cpp
    src/ui/SettingsPilingTab.cpp
    src/ui/SettingsDecorTab.cpp
    src/ui/SettingsSleighTab.cpp
    src/ui/SettingsPerfTab.cpp
)

qt_add_executable(linux-snow
    src/main.cpp
    src/CachedShaderProgram.h
    src/TextureManager.h
    src/TextureManager.cpp
    src/GpuComputeBackend.h
    src/GpuComputeBackend.cpp
    src/IdleMonitor.h
    src/IdleMonitor.cpp
    src/AudioReactiveMonitor.h
    src/AudioReactiveMonitor.cpp
    ${LINUX_SNOW_IDLE_PROTO_SOURCES}
    src/GiftHitWindow.h
    src/GiftHitWindow.cpp
    src/OverlayWindow.h
    src/OverlayWindow.cpp
    ${LINUX_SNOW_SETTINGS_SOURCES}
    src/TrayController.h
    src/TrayController.cpp
    src/AppController.h
    src/AppController.cpp
    resources/resources.qrc
)

qt_add_resources(linux-snow "kwin_bridge_res"
    PREFIX "/kwin-bridge"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/kwin-bridge/contents/code"
    FILES "${CMAKE_CURRENT_SOURCE_DIR}/kwin-bridge/contents/code/main.js"
)

target_link_libraries(linux-snow PRIVATE
    linux_snow_core
    Qt6::Widgets
    Qt6::OpenGL
    LayerShellQt::Interface
)
target_compile_definitions(linux-snow PRIVATE
    LINUX_SNOW_HAS_WAYLAND_IDLE=${LINUX_SNOW_HAS_WAYLAND_IDLE}
)
if(LINUX_SNOW_HAS_WAYLAND_IDLE)
    target_include_directories(linux-snow PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
    target_link_libraries(linux-snow PRIVATE PkgConfig::WAYLAND_CLIENT)
endif()
if(LINUX_SNOW_HAS_PIPEWIRE)
    target_link_libraries(linux-snow PRIVATE PkgConfig::PIPEWIRE)
endif()

target_compile_options(linux-snow PRIVATE
    -Wall
    -Wextra
    -Wpedantic
)

if(LayerShellQt_VERSION VERSION_GREATER_EQUAL "6.6.0")
    target_compile_definitions(linux-snow PRIVATE LINUX_SNOW_LAYERSHELL_6_6=1)
else()
    target_compile_definitions(linux-snow PRIVATE LINUX_SNOW_LAYERSHELL_6_6=0)
endif()

install(TARGETS linux-snow RUNTIME DESTINATION bin)
install(DIRECTORY assets kwin-bridge DESTINATION share/linux-snow)
install(FILES resources/linux-snow.desktop DESTINATION share/applications)
install(FILES resources/linux-snow.svg DESTINATION share/icons/hicolor/scalable/apps)
install(FILES resources/io.github.linuxsnow.Overlay.metainfo.xml DESTINATION share/metainfo)
install(FILES packaging/linux-snow.service DESTINATION lib/systemd/user)

if(BUILD_TESTING)
    enable_testing()
    find_package(Qt6 REQUIRED COMPONENTS Test)
    qt_add_executable(linux-snow-tests tests/test_snow.cpp)
    target_link_libraries(linux-snow-tests PRIVATE
        linux_snow_core
        Qt6::Test
    )
    target_compile_options(linux-snow-tests PRIVATE
        -Wall
        -Wextra
        -Wpedantic
    )
    add_test(NAME linux-snow-tests COMMAND linux-snow-tests)

    qt_add_executable(linux-snow-density-tests tests/test_density.cpp)
    target_link_libraries(linux-snow-density-tests PRIVATE
        linux_snow_core
        Qt6::Test
    )
    target_compile_options(linux-snow-density-tests PRIVATE
        -Wall
        -Wextra
        -Wpedantic
    )
    add_test(NAME linux-snow-density-tests COMMAND linux-snow-density-tests)

    qt_add_executable(linux-snow-platform-tests tests/test_platform.cpp)
    target_link_libraries(linux-snow-platform-tests PRIVATE
        linux_snow_core
        Qt6::Test
    )
    target_compile_options(linux-snow-platform-tests PRIVATE
        -Wall
        -Wextra
        -Wpedantic
    )
    add_test(NAME linux-snow-platform-tests COMMAND linux-snow-platform-tests)

    qt_add_executable(linux-snow-gui-tests
        tests/test_gui.cpp
        ${LINUX_SNOW_SETTINGS_SOURCES}
        src/TrayController.h
        src/TrayController.cpp
    )
    target_link_libraries(linux-snow-gui-tests PRIVATE
        linux_snow_core
        Qt6::Widgets
        Qt6::Test
    )
    target_compile_options(linux-snow-gui-tests PRIVATE
        -Wall
        -Wextra
        -Wpedantic
    )
    add_test(NAME linux-snow-gui-tests COMMAND linux-snow-gui-tests)
    set_tests_properties(linux-snow-gui-tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()
