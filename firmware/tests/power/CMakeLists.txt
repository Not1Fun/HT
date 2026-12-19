cmake_minimum_required(VERSION 3.20)
project(power_tests C)
enable_testing()
add_executable(power_tests test_power.c ../../src/core/power.c ../../src/core/rms.c ../../src/drivers/tca9539_safe.c)
target_include_directories(power_tests PRIVATE ../../src)
set_target_properties(power_tests PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES)
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(power_tests PRIVATE -Wall -Wextra -Werror -pedantic)
  target_link_libraries(power_tests PRIVATE m)
endif()
foreach(case IN ITEMS constant_current current_limits measured_target_tolerance capacity_feedback_priority target_preserves_limits best_effort_loads
    high_relay_route high_relay_no_feedback transformer_rematch
    low_current low_current_noise channel_loss missing_feedback low_impedance_ramp
    startup_diagnosis capacity_rematch saturation_tolerance unstable_impedance zero_requires_new_window
    gain_conversion auto_power_matrix auto_noise_gain auto_capacity auto_quantized_regulation sequence timing all_ranges stop_stages interlock_stages io_failure stale
    regulation limits open_short continuous rms_scaling rms_clipping relay_mutex
    auto_nominal auto_quantized auto_boundaries auto_no_signal auto_timeout auto_stop auto_rematch auto_stale
    auto_settle_protection auto_interlock)
  add_test(NAME power_${case} COMMAND power_tests ${case})
endforeach()
