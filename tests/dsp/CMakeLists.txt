# SPDX-License-Identifier: GPL-3.0-or-later
#
# The DSP tier: LINA's own devices, tested without an engine
# (docs/design/17-built-in-devices.md, "Rules every device follows").
add_library(lina_dsp_testing STATIC
  support/device_testing.cpp
  support/test_devices.cpp)
add_library(lina::dsp_testing ALIAS lina_dsp_testing)
lina_target_defaults(lina_dsp_testing)
target_include_directories(lina_dsp_testing PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/support/include")
target_link_libraries(lina_dsp_testing PUBLIC lina::dsp)

lina_add_catch_test(lina_dsp_tests
  SOURCES
    allocation_count.cpp
    broken_devices.cpp
    device_rules.cpp
    device_rules_test.cpp
    device_runner_test.cpp
    gain_stereo_test.cpp
    parameter_test.cpp
  LIBRARIES lina::dsp_testing)
target_compile_definitions(lina_dsp_tests PRIVATE
  LINA_DEVICE_IDENTITIES="${CMAKE_CURRENT_SOURCE_DIR}/device-identities.txt")

# What the devices cost. A bench, not a test: it reads the clock and is not registered with
# CTest. Its header says how to run it.
add_executable(lina_device_bench device_bench.cpp)
lina_target_defaults(lina_device_bench)
target_link_libraries(lina_device_bench PRIVATE Catch2::Catch2WithMain lina::dsp_testing)
