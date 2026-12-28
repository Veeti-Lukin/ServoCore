add_library(serial_communication_framework STATIC
        inc/serial_communication_framework/common.h

        inc/serial_communication_framework/packets.h

        inc/serial_communication_framework/payload_serialization.h

        inc/serial_communication_framework/serialize_deserialize.h
        src/serialize_deserialize.cpp

        inc/serial_communication_framework/SlaveHandler.h
        src/SlaveHandler.cpp

        inc/serial_communication_framework/MasterHandler.h
        src/MasterHandler.cpp


        inc/serial_communication_framework/command_interface.h
        inc/serial_communication_framework/command_hash.h
)

set_target_properties(serial_communication_framework PROPERTIES LINKER_LANGUAGE CXX)

target_include_directories(serial_communication_framework PUBLIC inc)

target_link_libraries(serial_communication_framework PUBLIC drivers_interfaces assert utils math debug_print)


option(SERVO_CORE_DISABLE_SERIAL_COMMUNICATION_FRAMEWORK_TIMEOUTS "Disable serial communication framework timeouts for debugging" off)
if (SERVO_CORE_DISABLE_SERIAL_COMMUNICATION_FRAMEWORK_TIMEOUTS)
    target_compile_definitions(serial_communication_framework PRIVATE SERVO_CORE_DISABLE_SERIAL_COMMUNICATION_FRAMEWORK_TIMEOUTS=1)
endif ()

if (SERVO_CORE_BUILD_TESTS)
    add_executable(serial_communication_framework_tests
            test/payload_serialization_test.cpp
            test/command_hash_test.cpp
            test/command_exchange_test.cpp
    )

    target_link_libraries(serial_communication_framework_tests
            serial_communication_framework
            GTest::gtest_main
    )

    include(GoogleTest)
    gtest_discover_tests(serial_communication_framework_tests)
endif ()
