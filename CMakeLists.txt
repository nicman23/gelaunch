cmake_minimum_required(VERSION 3.22)
project(gelaunch VERSION 1.0.3 LANGUAGES CXX)

set(QT_MIN_VERSION 6.6.0)
set(KF_MIN_VERSION 6.0.0)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(ECM ${KF_MIN_VERSION} REQUIRED NO_MODULE)
set(CMAKE_MODULE_PATH ${ECM_MODULE_PATH})

include(KDEInstallDirs)
include(KDECMakeSettings)
include(KDECompilerSettings NO_POLICY_SCOPE)
include(KDEClangFormat)
include(FeatureSummary)

find_package(Qt6 ${QT_MIN_VERSION} REQUIRED COMPONENTS Widgets)
find_package(KF6 ${KF_MIN_VERSION} REQUIRED COMPONENTS ColorScheme Config ConfigWidgets CoreAddons I18n IconThemes JobWidgets KIO WidgetsAddons XmlGui)

add_executable(gelaunch
    src/main.cpp
    src/ui/mainwindow.cpp
    src/ui/dialogs.cpp
    src/helpers/launcher.cpp
    src/helpers/steam.cpp
    src/helpers/icons.cpp
    src/helpers/reshade.cpp
    src/helpers/amethyst.cpp
    src/gelaunch.qrc
)
target_include_directories(gelaunch PRIVATE src)
target_link_libraries(gelaunch PRIVATE Qt6::Gui KF6::ConfigCore KF6::ColorScheme Qt6::Widgets KF6::ConfigWidgets KF6::CoreAddons KF6::I18n KF6::IconThemes KF6::JobWidgets KF6::KIOCore KF6::WidgetsAddons KF6::XmlGui)

install(TARGETS gelaunch ${KDE_INSTALL_TARGETS_DEFAULT_ARGS})
install(FILES data/gelaunch.desktop DESTINATION ${KDE_INSTALL_APPDIR})
# Dolphin "Adopt with gelaunch" action for archives: a service menu, never a default handler.
install(FILES data/gelaunch-adopt.desktop DESTINATION ${KDE_INSTALL_DATADIR}/kio/servicemenus)


file(GLOB_RECURSE ALL_CLANG_FORMAT_SOURCE_FILES src/*.cpp src/*.h)
kde_clang_format(${ALL_CLANG_FORMAT_SOURCE_FILES})

feature_summary(WHAT ALL INCLUDE_QUIET_PACKAGES FATAL_ON_MISSING_REQUIRED_PACKAGES)
