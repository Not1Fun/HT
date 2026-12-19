# @brief 真实面板服务与真实DAC请求队列的主机集成测试。
cmake_minimum_required(VERSION 3.20)
if(DEFINED ENV{HOST_CC} AND NOT DEFINED CMAKE_C_COMPILER)
  set(CMAKE_C_COMPILER "$ENV{HOST_CC}" CACHE FILEPATH "Host C compiler")
endif()
project(screen_panel_tests LANGUAGES C)
enable_testing()
add_executable(screen_panel_tests test_screen_panel.c ../../src/app/dds_bench.c
    ../../src/ui/panel.c ../../src/ui/encoder.c ../../src/ui/dgus.c
    ../../src/ui/view.c ../../src/core/event_log.c)
target_include_directories(screen_panel_tests PRIVATE stubs ../../src)
target_compile_definitions(screen_panel_tests PRIVATE CONFIG_HT_SCREEN_TEMPERATURE=1 CONFIG_HT_DDS_BENCH=1)
set_target_properties(screen_panel_tests PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(screen_panel_tests PRIVATE -Wall -Wextra -Werror -pedantic)
endif()
foreach(case IN ITEMS startup four_fields start_parameters stop_confirm frequency_confirm
    power_confirm power_cancel power_bounds
    stop_navigation_right stop_navigation_left permission_io permission_inputs permission_oc permission_ov
    permission_screen permission_deadline permission_temperature_inactive permission_temperature_unseen
    permission_temperature_stale display_error configure_failure false_running expiry)
  add_test(NAME screen_panel_${case} COMMAND screen_panel_tests ${case})
endforeach()

add_executable(screen_output_tests test_screen_output.c
    ../../src/ui/panel.c ../../src/ui/encoder.c ../../src/ui/dgus.c
    ../../src/ui/view.c ../../src/core/event_log.c)
target_include_directories(screen_output_tests PRIVATE stubs ../../src)
target_compile_definitions(screen_output_tests PRIVATE CONFIG_HT_OUTPUT=1)
set_target_properties(screen_output_tests PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(screen_output_tests PRIVATE -Wall -Wextra -Werror -pedantic)
endif()
foreach(case IN ITEMS current_mode automatic_selection clear_controls manual_selection reasons standby measurement_age output_states battery_source)
  add_test(NAME screen_output_${case} COMMAND screen_output_tests ${case})
endforeach()

add_executable(screen_debug_tests test_screen_output.c
    ../../src/ui/panel.c ../../src/ui/encoder.c ../../src/ui/dgus.c
    ../../src/ui/view.c ../../src/core/event_log.c)
target_include_directories(screen_debug_tests PRIVATE stubs ../../src)
target_compile_definitions(screen_debug_tests PRIVATE CONFIG_HT_OUTPUT=1 CONFIG_HT_OUTPUT_BENCH=1)
set_target_properties(screen_debug_tests PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES C_EXTENSIONS NO)
target_compile_options(screen_debug_tests PRIVATE -Wall -Wextra -Werror -pedantic)
add_test(NAME screen_debug_keys COMMAND screen_debug_tests debug_keys)
add_test(NAME screen_debug_current_mode COMMAND screen_debug_tests current_mode)
add_test(NAME screen_debug_automatic_selection COMMAND screen_debug_tests automatic_selection)
add_test(NAME screen_debug_clear_controls COMMAND screen_debug_tests clear_controls)

add_test(NAME screen_debug_dac_keys COMMAND screen_debug_tests dac_keys)

add_test(NAME screen_debug_reasons COMMAND screen_debug_tests reasons)

add_test(NAME screen_debug_manual_selection COMMAND screen_debug_tests manual_selection)

foreach(case IN ITEMS simultaneous_stop idle_protection)
  add_test(NAME screen_output_${case} COMMAND screen_output_tests ${case})
  add_test(NAME screen_debug_${case} COMMAND screen_debug_tests ${case})
endforeach()
add_test(NAME screen_debug_live_status COMMAND screen_debug_tests live_debug_status)
add_test(NAME screen_debug_trial_rearm COMMAND screen_debug_tests trial_rearm)

add_executable(screen_drs_tests test_screen_output.c ../../src/core/drs.c
    ../../src/ui/panel.c ../../src/ui/encoder.c ../../src/ui/dgus.c
    ../../src/ui/view.c ../../src/core/event_log.c)
target_include_directories(screen_drs_tests PRIVATE stubs ../../src)
target_compile_definitions(screen_drs_tests PRIVATE CONFIG_HT_OUTPUT=1 CONFIG_HT_DRS=1)
set_target_properties(screen_drs_tests PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES)
target_compile_options(screen_drs_tests PRIVATE -Wall -Wextra -Werror -pedantic)
add_test(NAME screen_drs_battery COMMAND screen_drs_tests drs_display)
