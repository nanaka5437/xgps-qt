cmake_minimum_required(VERSION 3.16)

project(xgps_qt VERSION 0.1 LANGUAGES CXX)

set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(CMAKE_INCLUDE_CURRENT_DIR ON)
include_directories(${PROJECT_SOURCE_DIR})

find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Widgets Network)
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Widgets Network)
if(EMSCRIPTEN)
    find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS WebSockets)
    set(XGPS_HAS_WEBSOCKETS TRUE)
else()
    find_package(Qt${QT_VERSION_MAJOR} QUIET COMPONENTS WebSockets)
    if(Qt${QT_VERSION_MAJOR}WebSockets_FOUND)
        set(XGPS_HAS_WEBSOCKETS TRUE)
    endif()
endif()

set(PROJECT_SOURCES
        main.cpp
        mainwindow.cpp
        mainwindow.h
        mainwindow.ui
        qgpsskyview.h
        qgpsskyview.cpp
        qgpssatitem.h
        qgpssatitem.cpp
        qgpsdclient.h
        qgpsdclient.cpp
        resources.qrc
)

if(${QT_VERSION_MAJOR} GREATER_EQUAL 6)
    qt_add_executable(xgps_qt
        MANUAL_FINALIZATION
        ${PROJECT_SOURCES}
    )
# Define target properties for Android with Qt 6 as:
#    set_property(TARGET xgps_qt APPEND PROPERTY QT_ANDROID_PACKAGE_SOURCE_DIR
#                 ${CMAKE_CURRENT_SOURCE_DIR}/android)
# For more information, see https://doc.qt.io/qt-6/qt-add-executable.html#target-creation
else()
    if(ANDROID)
        add_library(xgps_qt SHARED
            ${PROJECT_SOURCES}
        )
# Define properties for Android with Qt 5 after find_package() calls as:
#    set(ANDROID_PACKAGE_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/android")
    else()
        add_executable(xgps_qt
            ${PROJECT_SOURCES}
        )
    endif()
endif()

target_link_libraries(xgps_qt PRIVATE
    Qt${QT_VERSION_MAJOR}::Widgets
    Qt${QT_VERSION_MAJOR}::Network
)

if(XGPS_HAS_WEBSOCKETS)
    target_link_libraries(xgps_qt PRIVATE Qt${QT_VERSION_MAJOR}::WebSockets)
    target_compile_definitions(xgps_qt PRIVATE XGPS_HAS_WEBSOCKETS=1)
endif()

if(WIN32)
    target_sources(xgps_qt PRIVATE app-icon.rc)
endif()

# Qt for iOS sets MACOSX_BUNDLE_GUI_IDENTIFIER automatically since Qt 6.1.
# If you are developing for iOS or macOS you should consider setting an
# explicit, fixed bundle identifier manually though.
if(${QT_VERSION} VERSION_LESS 6.1.0)
  set(BUNDLE_ID_OPTION MACOSX_BUNDLE_GUI_IDENTIFIER com.example.xgps-qt)
endif()
set_target_properties(xgps_qt PROPERTIES
    ${BUNDLE_ID_OPTION}
    OUTPUT_NAME "xgps-qt"
    MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION}
    MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}
    MACOSX_BUNDLE TRUE
    WIN32_EXECUTABLE TRUE
)

include(GNUInstallDirs)
install(TARGETS xgps_qt
    BUNDLE DESTINATION .
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

if(EMSCRIPTEN)
    # Only PNG images are used, and QtGui reads those itself, so leave out the
    # other image format, icon engine and TLS plugins (the browser handles wss://).
    # Optimise the link for size.
    qt_import_plugins(xgps_qt
        EXCLUDE_BY_TYPE imageformats iconengines vectorimageformats tls)
    target_link_options(xgps_qt PRIVATE -Oz)
endif()

if(QT_VERSION_MAJOR EQUAL 6)
    qt_finalize_executable(xgps_qt)
endif()
