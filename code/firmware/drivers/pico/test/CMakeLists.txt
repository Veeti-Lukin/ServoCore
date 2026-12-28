# Host-side tests for the Pico drivers that can be exercised against simulated hardware.
#
# Added from the top-level test build, because firmware/drivers/pico/CMakeLists.txt needs the Pico SDK. The driver is
# built unchanged against the stub SDK headers in pico_sdk_stubs/.

set(PICO_DRIVERS_DIR ${CMAKE_CURRENT_SOURCE_DIR}/..)

add_executable(usb_driver_tests
        # Driver under test, compiled unchanged
        ${PICO_DRIVERS_DIR}/src/usb/UsbDevice.cpp
        ${PICO_DRIVERS_DIR}/src/usb/UsbSerialPort.cpp
        ${PICO_DRIVERS_DIR}/src/usb/UsbHwEndpoint.cpp
        ${PICO_DRIVERS_DIR}/src/usb/UsbControlEndpoint.cpp
        ${PICO_DRIVERS_DIR}/src/usb/UsbHwController.cpp
        ${PICO_DRIVERS_DIR}/src/usb/usb_descriptors.cpp
        ${PICO_DRIVERS_DIR}/src/InterruptGuard.cpp

        # Simulated hardware
        pico_sdk_stubs/fake_hardware.cpp

        # Tests
        usb/descriptors_test.cpp
        usb/enumeration_test.cpp
        usb/serial_port_test.cpp
)

# Stubs first so that <hardware/...>, <pico/...> and <assert/assert.h> resolve to the fakes.
#
# utils and drivers_interfaces are header-only, but linking their targets would pull in assert -> debug_print,
# which does not build on a Linux host yet (printType(unsigned int) / printType(uint32_t) collide there). Until
# that is fixed the include directories are used directly.
target_include_directories(usb_driver_tests PRIVATE
        pico_sdk_stubs
        ${PICO_DRIVERS_DIR}/inc
        ${CMAKE_SOURCE_DIR}/common/libs/utils/inc
        ${CMAKE_SOURCE_DIR}/common/drivers/interfaces/inc
        usb
)

target_link_libraries(usb_driver_tests
        GTest::gtest_main
)

include(GoogleTest)
gtest_discover_tests(usb_driver_tests)
