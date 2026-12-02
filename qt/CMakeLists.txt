cmake_minimum_required(VERSION 3.19)
project(lucky_kernel LANGUAGES CXX)

include(GNUInstallDirs)
add_subdirectory(decoders)

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Widgets Network)

qt_standard_project_setup()

add_library(capture_decode STATIC decodeddata.cpp decodeddata.h capturedecode.cpp capturedecode.h)
target_link_libraries(capture_decode PUBLIC Qt::Core logic_decoders)
target_include_directories(capture_decode PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_features(capture_decode PUBLIC cxx_std_17)

add_library(capture_network STATIC
    captureprotocol.cpp captureprotocol.h
    captureclient.cpp captureclient.h
)
target_link_libraries(capture_network PUBLIC Qt::Core Qt::Network capture_decode)
target_compile_features(capture_network PUBLIC cxx_std_17)
target_include_directories(capture_network PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

qt_add_executable(lucky_kernel
    WIN32 MACOSX_BUNDLE
    main.cpp
    mainwindow.cpp
    mainwindow.h
    mainwindow.ui
    settingscontroller.h settingscontroller.cpp
    waveformwidget.h waveformwidget.cpp
)

target_link_libraries(lucky_kernel
    PRIVATE
        Qt::Core
        Qt::Widgets
        Qt::Network
        logic_decoders
        capture_network
)

install(TARGETS lucky_kernel
    BUNDLE  DESTINATION .
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
)

qt_generate_deploy_app_script(
    TARGET lucky_kernel
    OUTPUT_SCRIPT deploy_script
    NO_UNSUPPORTED_PLATFORM_ERROR
)
install(SCRIPT ${deploy_script})
