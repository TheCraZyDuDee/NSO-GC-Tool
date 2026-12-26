cmake_minimum_required(VERSION 3.16)
project(nso-gc VERSION 0.2.0 LANGUAGES C)

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "nso-gc requires Linux and its uinput interface")
endif()

include(GNUInstallDirs)
include(CTest)
find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)
pkg_check_modules(LIBUSB REQUIRED IMPORTED_TARGET libusb-1.0)

add_executable(nso-gc src/main.c src/bridge.c src/usb.c src/protocol.c src/uinput_backend.c src/ff.c)
target_compile_features(nso-gc PRIVATE c_std_11)
target_compile_definitions(nso-gc PRIVATE NSO_GC_VERSION="${PROJECT_VERSION}")
target_compile_options(nso-gc PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Wformat=2)
target_link_libraries(nso-gc PRIVATE PkgConfig::LIBUSB Threads::Threads)

install(TARGETS nso-gc RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES README.md LICENSE DESTINATION ${CMAKE_INSTALL_DOCDIR})
install(FILES udev/70-nso-gc.rules udev/70-nso-gc-uinput.rules modules-load.d/nso-gc.conf
        DESTINATION ${CMAKE_INSTALL_DOCDIR}/linux)

if(BUILD_TESTING)
    add_executable(test-nso-gc tests/test_nso_gc.c src/protocol.c src/ff.c)
    target_include_directories(test-nso-gc PRIVATE src)
    target_compile_features(test-nso-gc PRIVATE c_std_11)
    target_compile_options(test-nso-gc PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Wformat=2)
    add_test(NAME protocol-and-force-feedback COMMAND test-nso-gc)
    add_test(NAME cli-version COMMAND nso-gc --version)
    set_tests_properties(cli-version PROPERTIES PASS_REGULAR_EXPRESSION "nso-gc ${PROJECT_VERSION}")
endif()
