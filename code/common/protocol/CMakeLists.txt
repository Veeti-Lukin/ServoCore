add_library(protocol
        inc/protocol/parameter_ids.h
        inc/protocol/parameters.h
        inc/protocol/parameter_value.h
        inc/protocol/result_code.h

        # -------- commands --------
        inc/protocol/commands.h
        inc/protocol/commands/internal/op_codes.h
        inc/protocol/commands/internal/app_command.h

        inc/protocol/commands/ping_command.h

        inc/protocol/commands/get_registered_param_ids_command.h

        inc/protocol/commands/get_param_metadata_command.h

        inc/protocol/commands/read_parm_value_command.h

        inc/protocol/commands/write_param_value_command.h
)

set_target_properties(protocol PROPERTIES LINKER_LANGUAGE CXX)

target_include_directories(protocol PUBLIC inc)

target_link_libraries(protocol PUBLIC
        utils
        parameter_system
        serial_communication_framework
)

if (SERVO_CORE_BUILD_TESTS)
    add_executable(protocol_tests
            test/commands_test.cpp
    )

    target_link_libraries(protocol_tests
            protocol
            GTest::gtest_main
    )

    include(GoogleTest)
    gtest_discover_tests(protocol_tests)
endif ()
