cmake_minimum_required(VERSION 3.16)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

message(STATUS "#### StarCitizen-Launcher ####")

# Version of a normal build. Release workflows read this line; keep it a plain number.
set(SC_DEFAULT_VERSION 0.1.0)
# CI sets the release version (e.g. 0.6.0 or 0.6.0-rc1), so no version bump commit is needed
set(SC_VERSION_OVERRIDE "" CACHE STRING "Release version set by CI")
if(SC_VERSION_OVERRIDE)
  set(SC_FULL_VERSION "${SC_VERSION_OVERRIDE}")
else()
  set(SC_FULL_VERSION "${SC_DEFAULT_VERSION}")
  # A local build from a git checkout: the minor version after the newest release tag plus the commit, e.g.
  # 0.9.0-dev+4aec743 after v0.8.0. Newer than that release, so the launcher never offers to "update" back to it.
  # Without git, a tag or a checkout (source archive) the default above stays.
  find_package(Git QUIET)
  if(GIT_FOUND)
    execute_process(COMMAND "${GIT_EXECUTABLE}" describe --tags --abbrev=0 --match "v[0-9]*" --exclude "*-*"
                    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" OUTPUT_VARIABLE SC_GIT_TAG OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    execute_process(COMMAND "${GIT_EXECUTABLE}" rev-parse --short=7 HEAD
                    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" OUTPUT_VARIABLE SC_GIT_COMMIT OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    execute_process(COMMAND "${GIT_EXECUTABLE}" rev-parse --absolute-git-dir
                    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" OUTPUT_VARIABLE SC_GIT_DIR OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    if(SC_GIT_TAG MATCHES "^v([0-9]+)\\.([0-9]+)\\.[0-9]+$" AND SC_GIT_COMMIT)
      math(EXPR SC_NEXT_MINOR "${CMAKE_MATCH_2} + 1")
      set(SC_FULL_VERSION "${CMAKE_MATCH_1}.${SC_NEXT_MINOR}.0-dev+${SC_GIT_COMMIT}")
      # Configure again after a commit or checkout, so the version names the commit that is built
      foreach(SC_GIT_FILE HEAD logs/HEAD)
        if(EXISTS "${SC_GIT_DIR}/${SC_GIT_FILE}")
          set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${SC_GIT_DIR}/${SC_GIT_FILE}")
        endif()
      endforeach()
    endif()
  endif()
endif()
message(STATUS "Version ${SC_FULL_VERSION}")
# project() only accepts numbers; a suffix like -rc1 stays in SC_FULL_VERSION
string(REGEX MATCH "^[0-9]+\\.[0-9]+\\.[0-9]+" SC_NUMERIC_VERSION "${SC_FULL_VERSION}")
if(NOT SC_NUMERIC_VERSION)
  message(FATAL_ERROR "Invalid version '${SC_FULL_VERSION}', expected X.Y.Z or X.Y.Z-suffix")
endif()

project(SC-Localization-Launcher VERSION ${SC_NUMERIC_VERSION} LANGUAGES CXX)

# Lowercase like other Linux programs; also the package name
set(SC_LAUNCHER_BINARY sc-localization-launcher)
set(SC_APP_ID "io.github.xXCrusaderXx.SCLocalizationLauncher")

option(SC_BUILD_APPIMAGE "Add the 'appimage' target to the default build" OFF)
# ON:  FHS layout for distro packages and Flatpak (bin/, share/applications, share/icons, share/metainfo)
# OFF: portable layout in release/ (bin/ with local/settings.json next to the binary)
option(SC_SYSTEM_INSTALL "Install with the FHS layout used by distro packages and Flatpak" OFF)
option(SC_INSTALL_SYSTEMD_UNITS "With SC_SYSTEM_INSTALL: install the daily update timer as a systemd user unit (disabled)" ON)

if(CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT AND NOT SC_SYSTEM_INSTALL)
  set(CMAKE_INSTALL_PREFIX "${CMAKE_SOURCE_DIR}/release" CACHE PATH "Install path prefix." FORCE)
endif()
include(GNUInstallDirs)

# 6.4 is the oldest Qt shipped by current LTS distributions (Ubuntu 24.04, Debian 12)
# Widgets: the system tray of the KDE platform theme builds on QApplication
find_package(Qt6 6.4 REQUIRED COMPONENTS Quick Network Widgets)
message(STATUS "Using Qt ${Qt6_VERSION}")
# Desktop notifications through the freedesktop notification service; without it (Windows) they show at the tray icon
if(NOT WIN32)
  find_package(Qt6 QUIET COMPONENTS DBus)
endif()
if(TARGET Qt6::DBus)
  set(SC_DBUS_TARGET Qt6::DBus)
else()
  message(STATUS "Qt DBus not found, notifications only show at the tray icon")
endif()
if(QT_KNOWN_POLICY_QTP0004)
  qt_policy(SET QTP0004 NEW)
endif()

# 3.11 brings NLOHMANN_DEFINE_TYPE_*_WITH_DEFAULT; older distros (Ubuntu 22.04) get it downloaded
# Version is checked by hand: some setups only allow find_package() without a version request
find_package(nlohmann_json QUIET)
if(NOT nlohmann_json_FOUND OR nlohmann_json_VERSION VERSION_LESS 3.11)
  message(STATUS "nlohmann_json >= 3.11 not found, downloading it")
  include(FetchContent)
  FetchContent_Declare(nlohmann_json
    URL https://github.com/nlohmann/json/releases/download/v3.12.0/json.tar.xz
    URL_HASH SHA256=42f6e95cad6ec532fd372391373363b62a14af6d771056dbfc86160e6dfff7aa
  )
  FetchContent_MakeAvailable(nlohmann_json)
endif()
# Ubuntu 24.04 ships 1.12; older distros (Debian 12, Ubuntu 22.04 for the AppImage) get it downloaded and linked statically.
# The version request keeps an older installed spdlog from defining spdlog::spdlog next to the downloaded one.
find_package(spdlog 1.12 QUIET)
if(NOT spdlog_FOUND)
  message(STATUS "spdlog >= 1.12 not found, downloading it")
  include(FetchContent)
  FetchContent_Declare(spdlog
    URL https://github.com/gabime/spdlog/archive/refs/tags/v1.17.0.tar.gz
    URL_HASH SHA256=d8862955c6d74e5846b3f580b1605d2428b11d97a410d86e2fb13e857cd3a744
  )
  FetchContent_MakeAvailable(spdlog)
endif()
find_package(CURL REQUIRED)

# languages.json is downloaded at runtime; this built-in copy is used on a first start without network
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/languages.json)
file(READ ${CMAKE_SOURCE_DIR}/languages.json SC_BUNDLED_LANGUAGES)
configure_file(${CMAKE_SOURCE_DIR}/include/backend/BundledLanguages.hpp.in ${CMAKE_BINARY_DIR}/generated/BundledLanguages.hpp @ONLY)

# Verifies the signatures of launcher updates
find_package(PkgConfig REQUIRED)
pkg_check_modules(SODIUM REQUIRED IMPORTED_TARGET libsodium>=1.0.18)

# Public key the release checksums are signed with; without it the launcher never installs updates itself
set(SC_MINISIGN_PUBLIC_KEY_FILE ${CMAKE_SOURCE_DIR}/packaging/minisign.pub)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${SC_MINISIGN_PUBLIC_KEY_FILE})
set(SC_MINISIGN_PUBLIC_KEY "")
if(EXISTS ${SC_MINISIGN_PUBLIC_KEY_FILE})
  file(READ ${SC_MINISIGN_PUBLIC_KEY_FILE} SC_MINISIGN_PUBLIC_KEY)
endif()
configure_file(${CMAKE_SOURCE_DIR}/include/backend/UpdateSigningKey.hpp.in ${CMAKE_BINARY_DIR}/generated/UpdateSigningKey.hpp @ONLY)

#############################################################
# --- BINARY ---
#############################################################

add_executable(${SC_LAUNCHER_BINARY}
  ${CMAKE_CURRENT_SOURCE_DIR}/include/frontend/BackendBridge.hpp
  ${CMAKE_CURRENT_SOURCE_DIR}/include/frontend/CommandLine.hpp
  ${CMAKE_CURRENT_SOURCE_DIR}/include/frontend/SingleInstance.hpp
  ${CMAKE_CURRENT_SOURCE_DIR}/src/main.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/src/logging/logging.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/resources/resources.qrc
)

set(SC_QML_FILES
  qml/Main.qml
  qml/ChannelRow.qml
  qml/LanguagePicker.qml
  qml/LauncherUpdateDialog.qml
  qml/CustomSourceDialog.qml
  qml/DialogButton.qml
  qml/IconButton.qml
  qml/PathRow.qml
  qml/SettingsPanel.qml
  qml/Theme.qml
  qml/Toggle.qml
  qml/WhatsNewDialog.qml
  qml/CacheDialog.qml
  qml/ChannelsDialog.qml
  qml/DiagnosticsDialog.qml
  qml/BackupDialog.qml
  qml/GameSettingsDialog.qml
  qml/TextOverridesDialog.qml
  qml/ProgramsDialog.qml
  qml/InterfaceLanguageBox.qml
  qml/SetupAssistant.qml
  qml/StatisticsDialog.qml
  qml/Dashboard.qml
  qml/DashboardDialog.qml
  qml/SystemInfoDialog.qml
  qml/TranslationChangesDialog.qml
  qml/LiveSettingsDialog.qml
  qml/FocusRing.qml
  qml/LinkButton.qml
  qml/LinkText.qml
  qml/PillButton.qml
)
# Drop the qml/ folder from the resource path, so Main.qml is at qrc:/qt/qml/SCLauncher/Main.qml
foreach(qml_file ${SC_QML_FILES})
  get_filename_component(qml_name ${qml_file} NAME)
  set_source_files_properties(${qml_file} PROPERTIES QT_RESOURCE_ALIAS ${qml_name})
endforeach()
set_source_files_properties(qml/Theme.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
qt_add_qml_module(${SC_LAUNCHER_BINARY}
  URI SCLauncher
  VERSION 1.0
  # Fixed prefix, so main.cpp finds Main.qml on every Qt version
  RESOURCE_PREFIX /qt/qml
  QML_FILES ${SC_QML_FILES}
)

# UI translations, picked in the settings or by the system language. Without Qt Linguist the UI is English only.
set(SC_TS_FILES
  translations/sc-localization-launcher_de.ts
  translations/sc-localization-launcher_en.ts
  translations/sc-localization-launcher_es.ts
  translations/sc-localization-launcher_fr.ts
  translations/sc-localization-launcher_it.ts
  translations/sc-localization-launcher_nl.ts
  translations/sc-localization-launcher_pl.ts
  translations/sc-localization-launcher_pt.ts
)
find_package(Qt6 QUIET COMPONENTS LinguistTools)
if(Qt6LinguistTools_FOUND)
  qt_add_translations(${SC_LAUNCHER_BINARY}
    # _en only translates the English plural forms of %n texts; everything else stays unfinished and uses the source text
    TS_FILES ${SC_TS_FILES}
    RESOURCE_PREFIX /i18n
    # No line numbers in the .ts files, otherwise every QML change touches them and PRs conflict
    LUPDATE_OPTIONS -locations none
  )
else()
  message(STATUS "Qt LinguistTools not found, the UI will be English only")
endif()

target_link_libraries(${SC_LAUNCHER_BINARY} PRIVATE
  Qt6::Quick
  Qt6::Network
  Qt6::Widgets
  ${SC_DBUS_TARGET}
  PkgConfig::SODIUM
  nlohmann_json::nlohmann_json
  CURL::libcurl
  spdlog::spdlog
)

target_include_directories(${SC_LAUNCHER_BINARY} PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/include
  ${CMAKE_BINARY_DIR}/generated
)

target_compile_definitions(${SC_LAUNCHER_BINARY} PRIVATE
  SC_APP_ID="${SC_APP_ID}"
  SC_VERSION="${SC_FULL_VERSION}"
  $<$<BOOL:${SC_DBUS_TARGET}>:SC_HAVE_DBUS>
)

configure_file(
  "${CMAKE_SOURCE_DIR}/misc/settings.json"
  "${CMAKE_BINARY_DIR}/local/settings.json"
  COPYONLY
)

option(SC_BUILD_TESTS "Build the backend and GUI tests (run with ctest)" OFF)
if(SC_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

set(SC_DESKTOP_FILE "${CMAKE_SOURCE_DIR}/packaging/${SC_APP_ID}.desktop")
set(SC_ICON_FILE "${CMAKE_SOURCE_DIR}/resources/icon.png")
# The release entry carries the version being built, so the metainfo never names an outdated release
string(TIMESTAMP SC_RELEASE_DATE "%Y-%m-%d" UTC)
set(SC_METAINFO_FILE "${CMAKE_BINARY_DIR}/${SC_APP_ID}.metainfo.xml")
configure_file("${CMAKE_SOURCE_DIR}/packaging/${SC_APP_ID}.metainfo.xml.in" "${SC_METAINFO_FILE}" @ONLY)

#############################################################
# --- INSTALL ---
#############################################################

if(SC_SYSTEM_INSTALL)
  install(TARGETS ${SC_LAUNCHER_BINARY} DESTINATION ${CMAKE_INSTALL_BINDIR})
  install(FILES ${SC_DESKTOP_FILE} DESTINATION ${CMAKE_INSTALL_DATADIR}/applications RENAME ${SC_APP_ID}.desktop)
  install(FILES ${SC_ICON_FILE} DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/256x256/apps RENAME ${SC_APP_ID}.png)
  install(FILES ${SC_METAINFO_FILE} DESTINATION ${CMAKE_INSTALL_DATADIR}/metainfo)
  if(EXISTS "${CMAKE_SOURCE_DIR}/LICENSE")
    install(FILES "${CMAKE_SOURCE_DIR}/LICENSE" DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/${SC_LAUNCHER_BINARY})
  endif()
  # Users enable the timer themselves; no package enables it. The service runs the binary installed here.
  if(SC_INSTALL_SYSTEMD_UNITS)
    file(READ "${CMAKE_SOURCE_DIR}/packaging/systemd/sc-localization-launcher-update.service" SC_UPDATE_SERVICE)
    string(REPLACE "/usr/bin/sc-localization-launcher" "${CMAKE_INSTALL_FULL_BINDIR}/${SC_LAUNCHER_BINARY}" SC_UPDATE_SERVICE "${SC_UPDATE_SERVICE}")
    file(WRITE "${CMAKE_BINARY_DIR}/sc-localization-launcher-update.service" "${SC_UPDATE_SERVICE}")
    install(FILES "${CMAKE_BINARY_DIR}/sc-localization-launcher-update.service"
                  "${CMAKE_SOURCE_DIR}/packaging/systemd/sc-localization-launcher-update.timer"
            DESTINATION lib/systemd/user)
  endif()
else()
  install(TARGETS ${SC_LAUNCHER_BINARY} DESTINATION bin)
  install(FILES "${CMAKE_SOURCE_DIR}/misc/settings.json" DESTINATION bin/local)
  install(FILES ${SC_DESKTOP_FILE} DESTINATION bin)
endif()

#############################################################
# --- APPIMAGE ---
#############################################################
# linuxdeploy copies the binary and all libraries it needs, including Qt and its QML modules,
# so the AppImage runs without Qt installed. For broad glibc compatibility build it on an old
# distro (the CI uses Ubuntu 22.04). At runtime paths.hpp finds the AppDir via $APPDIR.

# The final release name: the .zsync file refers to it, so the AppImage must not be renamed afterwards
set(APPIMAGE_FILE ${CMAKE_BINARY_DIR}/${PROJECT_NAME}-${SC_FULL_VERSION}-x86_64.AppImage)
# Lets AppImageUpdate and the launcher find newer releases; the pattern must match APPIMAGE_FILE
set(SC_APPIMAGE_UPDATE_INFORMATION
    "gh-releases-zsync|xXCrusaderXx|SC-Localization-Launcher|latest|${PROJECT_NAME}-*-x86_64.AppImage.zsync"
    CACHE STRING "Update information embedded in the AppImage (empty: none)")

# linuxdeploy-plugin-qt needs qmake; distro builds without it simply get no appimage target
if(NOT TARGET Qt6::qmake)
  message(STATUS "qmake not found, the appimage target is not available")
else()
  set(APPDIR ${CMAKE_BINARY_DIR}/AppDir)
  set(TOOLS_DIR ${CMAKE_BINARY_DIR}/tools)
  set(LINUXDEPLOY ${TOOLS_DIR}/linuxdeploy-x86_64.AppImage)
  set(LINUXDEPLOY_QT ${TOOLS_DIR}/linuxdeploy-plugin-qt-x86_64.AppImage)

  set(LINUXDEPLOY_URL "https://github.com/linuxdeploy/linuxdeploy/releases/download/continuous/linuxdeploy-x86_64.AppImage"
      CACHE STRING "Download URL for linuxdeploy")
  set(LINUXDEPLOY_QT_URL "https://github.com/linuxdeploy/linuxdeploy-plugin-qt/releases/download/continuous/linuxdeploy-plugin-qt-x86_64.AppImage"
      CACHE STRING "Download URL for linuxdeploy-plugin-qt")

  add_custom_command(
    OUTPUT ${LINUXDEPLOY}
    COMMAND ${CMAKE_COMMAND} -DURL=${LINUXDEPLOY_URL} -DDEST=${LINUXDEPLOY} -P ${CMAKE_SOURCE_DIR}/misc/download.cmake
    COMMENT "Download linuxdeploy"
  )
  add_custom_command(
    OUTPUT ${LINUXDEPLOY_QT}
    COMMAND ${CMAKE_COMMAND} -DURL=${LINUXDEPLOY_QT_URL} -DDEST=${LINUXDEPLOY_QT} -P ${CMAKE_SOURCE_DIR}/misc/download.cmake
    COMMENT "Download linuxdeploy-plugin-qt"
  )

  if(SC_BUILD_APPIMAGE)
    set(APPIMAGE_ALL ALL)
  endif()

  # The Wayland platform plugin is libqwayland.so since Qt 6.10, libqwayland-{generic,egl}.so before
  get_target_property(SC_QMAKE Qt6::qmake IMPORTED_LOCATION)
  execute_process(COMMAND ${SC_QMAKE} -query QT_INSTALL_PLUGINS OUTPUT_VARIABLE SC_QT_PLUGIN_DIR OUTPUT_STRIP_TRAILING_WHITESPACE)
  file(GLOB SC_WAYLAND_PLUGINS RELATIVE ${SC_QT_PLUGIN_DIR}/platforms ${SC_QT_PLUGIN_DIR}/platforms/libqwayland*.so)
  string(JOIN "$<SEMICOLON>" SC_WAYLAND_PLUGINS ${SC_WAYLAND_PLUGINS})

  # Qt 6 links the GLVND dispatcher libOpenGL.so.0, which linuxdeploy treats as a system library.
  # Minimal installs often lack it; it only dispatches to the system's GL driver, so bundling it is safe.
  find_library(SC_LIBOPENGL NAMES libOpenGL.so.0 OpenGL)
  if(SC_LIBOPENGL)
    set(SC_LINUXDEPLOY_EXTRA_LIBS --library ${SC_LIBOPENGL})
  endif()

  add_custom_target(appimage ${APPIMAGE_ALL}
    DEPENDS ${SC_LAUNCHER_BINARY} ${LINUXDEPLOY} ${LINUXDEPLOY_QT}
    COMMAND ${CMAKE_COMMAND} -E rm -rf ${APPDIR}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${APPDIR}/local
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_SOURCE_DIR}/misc/settings.json ${APPDIR}/local/settings.json
    # linuxdeploy needs the icon file named like the desktop file's Icon= entry
    COMMAND ${CMAKE_COMMAND} -E copy ${SC_ICON_FILE} ${TOOLS_DIR}/${SC_APP_ID}.png
    COMMAND ${CMAKE_COMMAND} -E copy ${SC_DESKTOP_FILE} ${TOOLS_DIR}/${SC_APP_ID}.desktop
    COMMAND ${CMAKE_COMMAND} -E env
              ARCH=x86_64
              APPIMAGE_EXTRACT_AND_RUN=1
              QMAKE=$<TARGET_FILE:Qt6::qmake>
              QML_SOURCES_PATHS=${CMAKE_SOURCE_DIR}/qml
              EXTRA_PLATFORM_PLUGINS=${SC_WAYLAND_PLUGINS}
              EXTRA_QT_MODULES=waylandclient
            ${LINUXDEPLOY}
              --appdir ${APPDIR}
              --executable $<TARGET_FILE:${SC_LAUNCHER_BINARY}>
              --desktop-file ${TOOLS_DIR}/${SC_APP_ID}.desktop
              --icon-file ${TOOLS_DIR}/${SC_APP_ID}.png
              ${SC_LINUXDEPLOY_EXTRA_LIBS}
              --plugin qt
    # OpenGL on Wayland needs Qt's EGL client integration plugin, which linuxdeploy-plugin-qt does not deploy.
    # Without it Qt Quick aborts at startup on every Wayland desktop ("Failed to initialize graphics backend").
    COMMAND ${CMAKE_COMMAND} -E copy_directory
              ${SC_QT_PLUGIN_DIR}/wayland-graphics-integration-client
              ${APPDIR}/usr/plugins/wayland-graphics-integration-client
    COMMAND ${CMAKE_COMMAND} -E env
              ARCH=x86_64
              APPIMAGE_EXTRACT_AND_RUN=1
              LDAI_OUTPUT=${APPIMAGE_FILE}
              LDAI_UPDATE_INFORMATION=${SC_APPIMAGE_UPDATE_INFORMATION}
            ${LINUXDEPLOY}
              --appdir ${APPDIR}
              --deploy-deps-only ${APPDIR}/usr/plugins/wayland-graphics-integration-client
              --output appimage
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
    COMMENT "Create AppImage"
    VERBATIM
  )
endif()

if(NOT SC_SYSTEM_INSTALL)
  # The AppImage is only installed when it was built (cmake --build . --target appimage)
  install(FILES ${APPIMAGE_FILE} DESTINATION appimage RENAME ${PROJECT_NAME}.AppImage OPTIONAL)
  install(FILES
    "${CMAKE_SOURCE_DIR}/misc/AppImageIntegration.sh"
    "${CMAKE_SOURCE_DIR}/misc/install.sh"
    "${CMAKE_SOURCE_DIR}/misc/uninstall.sh"
    "${CMAKE_SOURCE_DIR}/resources/logo.png"
    DESTINATION appimage
  )
endif()

#############################################################
# --- DEB / RPM (cpack) ---
#############################################################
# cmake -B build -DSC_SYSTEM_INSTALL=ON -DCMAKE_INSTALL_PREFIX=/usr && cmake --build build
# cd build && cpack -G DEB   (or -G RPM)

set(CPACK_PACKAGE_NAME "${SC_LAUNCHER_BINARY}")
set(CPACK_PACKAGE_VENDOR "Marko Klein")
set(CPACK_PACKAGE_CONTACT "Marko Klein <55139200+xXCrusaderXx@users.noreply.github.com>")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Installs community translations for Star Citizen on Linux")
set(CPACK_PACKAGE_HOMEPAGE_URL "https://github.com/xXCrusaderXx/SC-Localization-Launcher")
set(CPACK_PACKAGING_INSTALL_PREFIX "/usr")
set(CPACK_STRIP_FILES ON)

set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
set(CPACK_DEBIAN_PACKAGE_SECTION "games")
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
# QML modules are loaded at runtime, shlibdeps cannot see them
set(CPACK_DEBIAN_PACKAGE_DEPENDS
  "qml6-module-qtquick, qml6-module-qtquick-controls, qml6-module-qtquick-dialogs, qml6-module-qtquick-layouts, qml6-module-qtquick-templates, qml6-module-qtquick-window, qml6-module-qtqml-workerscript, qml6-module-qt-labs-folderlistmodel, qml6-module-qt-labs-platform, qt6-wayland")

set(CPACK_RPM_FILE_NAME RPM-DEFAULT)
set(CPACK_RPM_PACKAGE_LICENSE "GPL-3.0-or-later")
set(CPACK_RPM_PACKAGE_GROUP "Amusements/Games")
set(CPACK_RPM_PACKAGE_AUTOREQ ON)
set(CPACK_RPM_PACKAGE_REQUIRES "qt6-qtdeclarative, qt6-qtwayland")
# Owned by systemd, not by this package
set(CPACK_RPM_EXCLUDE_FROM_AUTO_FILELIST_ADDITION /usr/lib/systemd /usr/lib/systemd/user)

include(CPack)
