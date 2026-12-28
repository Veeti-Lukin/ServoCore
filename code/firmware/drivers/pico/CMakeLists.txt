# Initialize the SDK which has been downloaded by the "firmware_toolchain_setup.cmake"
pico_sdk_init()

add_library(drivers_pico
        inc/drivers/BufferedAsyncUartDriver.h

        inc/drivers/PwmSliceDriver.h
        src/PwmSliceDriver.cpp

        inc/drivers/AnalogRgbLedDriver.h
        src/AnalogRgbLedDriver.cpp

        inc/drivers/TimerDriver.h
        src/TimerDriver.cpp

        inc/drivers/SysClockDriver.h
        src/SysClockDriver.cpp

        inc/drivers/usb/DeviceConfig.h
        inc/drivers/usb/internal/usb_protocol.h
        inc/drivers/usb/internal/usb_descriptors.h
        src/usb/usb_descriptors.cpp
        inc/drivers/usb/UsbDevice.h
        src/usb/UsbDevice.cpp
        inc/drivers/usb/UsbSerialPort.h
        src/usb/UsbSerialPort.cpp
        src/usb/UsbHwEndpoint.cpp
        src/usb/UsbControlEndpoint.cpp
        src/usb/UsbHwController.cpp

        inc/drivers/InterruptGuard.h
        src/InterruptGuard.cpp
)

set_target_properties(drivers_pico PROPERTIES LINKER_LANGUAGE CXX)

target_include_directories(drivers_pico PUBLIC inc)

#Publicly link the driver interfaces so hey are exposed through this library
target_link_libraries(drivers_pico PUBLIC drivers_interfaces)

target_link_libraries(drivers_pico PRIVATE
        utils
        debug_print
        assert
)

#Link privately pico sdk libraries
target_link_libraries(drivers_pico PRIVATE
        pico_stdlib
        hardware_pwm
        hardware_resets
        hardware_irq
        hardware_gpio
        hardware_timer
        pico_unique_id
        hardware_sync
)

target_link_libraries(drivers_pico PUBLIC drivers_interfaces)