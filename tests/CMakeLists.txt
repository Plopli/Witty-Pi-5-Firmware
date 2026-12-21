cmake_minimum_required(VERSION 3.20)
project(wp5fw_tests C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

enable_testing()

option(WP5_ENABLE_SANITIZERS "Enable ASan and UBSan for host tests" ON)

if(WP5_ENABLE_SANITIZERS)
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer -g)
    add_link_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
endif()

set(WP5_SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../src")
set(WP5_COMPAT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../compat/pico_i2c_slave")

# Third-party Unity library (SYSTEM includes suppress external warnings)
add_library(unity STATIC
    vendor/unity/unity.c
)
target_include_directories(unity SYSTEM PUBLIC
    vendor/unity
)

# Shared host-side Pico SDK / hardware fakes
add_library(wp5_mock_pico STATIC
    unit/mock/mock_pico.c
)
target_include_directories(wp5_mock_pico PUBLIC
    unit/mock
)
target_link_libraries(wp5_mock_pico PUBLIC
    unity
)
target_compile_options(wp5_mock_pico PRIVATE
    -Wall -Wextra
)

function(add_wp5_unit_test TARGET_NAME)
    add_executable(${TARGET_NAME} ${ARGN})
    target_compile_definitions(${TARGET_NAME} PRIVATE
        WP5_PRODUCT=1
    )
    target_include_directories(${TARGET_NAME} PRIVATE
        unit/mock
        ${WP5_SRC_DIR}
        ${WP5_COMPAT_DIR}
    )
    target_include_directories(${TARGET_NAME} SYSTEM PRIVATE
        vendor/unity
        vendor/fff
    )
    target_compile_options(${TARGET_NAME} PRIVATE
        -Wall -Wextra -Wno-unused-function
    )
    target_link_libraries(${TARGET_NAME} PRIVATE
        unity
        wp5_mock_pico
    )
    add_test(NAME ${TARGET_NAME} COMMAND ${TARGET_NAME})
endfunction()

# Existing upstream DST tests (kept compatible with tests/run_dst_tests.sh)
add_executable(dst_time
    ${WP5_SRC_DIR}/dst_time.c
    test_dst_time.c
)
target_include_directories(dst_time PRIVATE ${WP5_SRC_DIR})
target_compile_options(dst_time PRIVATE -Wall -Wextra -Werror)
add_test(NAME dst_time COMMAND dst_time)

add_executable(dst_integration
    ${WP5_SRC_DIR}/dst_time.c
    ${WP5_SRC_DIR}/dst.c
    test_dst_integration.c
)
target_compile_definitions(dst_integration PRIVATE WP5_PRODUCT=1)
target_include_directories(dst_integration PRIVATE mock ${WP5_SRC_DIR})
target_compile_options(dst_integration PRIVATE -Wall -Wextra -Werror)
add_test(NAME dst_integration COMMAND dst_integration)

add_executable(dst_script
    ${WP5_SRC_DIR}/script.c
    ${WP5_SRC_DIR}/dst_time.c
    test_dst_script.c
)
target_compile_definitions(dst_script PRIVATE WP5_PRODUCT=1)
target_include_directories(dst_script PRIVATE mock ${WP5_SRC_DIR})
target_compile_options(dst_script PRIVATE -w -ffunction-sections -fdata-sections)
if(APPLE)
    target_link_options(dst_script PRIVATE -Wl,-dead_strip)
else()
    target_link_options(dst_script PRIVATE -Wl,--gc-sections)
endif()
add_test(NAME dst_script COMMAND dst_script)

# Unity + FFF unit tests
add_wp5_unit_test(unit_harness
    unit/test_harness.c
)

add_wp5_unit_test(unit_power_restart
    unit/test_power_restart.c
    ${WP5_SRC_DIR}/power.c
    ${WP5_SRC_DIR}/hibernate.c
)

add_wp5_unit_test(unit_i2c_isr
    unit/test_i2c_isr.c
    ${WP5_SRC_DIR}/i2c.c
)

add_wp5_unit_test(unit_i2c_slave
    unit/test_i2c_slave.c
    ${WP5_COMPAT_DIR}/wp5_i2c_slave.c
)
target_compile_definitions(unit_i2c_slave PRIVATE
    WP5_UNIT_TEST=1
)

add_wp5_unit_test(unit_button_isr
    unit/test_button_isr.c
    ${WP5_SRC_DIR}/button.c
)

add_wp5_unit_test(unit_ts_isr
    unit/test_ts_isr.c
    ${WP5_SRC_DIR}/ts.c
)

add_wp5_unit_test(unit_action_scheduler
    unit/test_action_scheduler.c
    ${WP5_SRC_DIR}/action_scheduler.c
)

add_wp5_unit_test(unit_file_admin
    unit/test_file_admin.c
    ${WP5_SRC_DIR}/file_admin.c
)

add_wp5_unit_test(unit_log
    unit/test_log.c
    ${WP5_SRC_DIR}/log.c
)

add_wp5_unit_test(unit_conf
    unit/test_conf.c
    ${WP5_SRC_DIR}/conf.c
)

add_wp5_unit_test(unit_usb_msc
    unit/test_usb_msc.c
    ${WP5_SRC_DIR}/usb_msc_device.c
)

add_wp5_unit_test(unit_flash
    unit/test_flash.c
    ${WP5_SRC_DIR}/flash.c
)
target_compile_definitions(unit_flash PRIVATE
    WP5_TEST_FLASH_XIP=1
)

add_wp5_unit_test(unit_rtc
    unit/test_rtc.c
    ${WP5_SRC_DIR}/rtc.c
)

add_wp5_unit_test(unit_adc
    unit/test_adc.c
    ${WP5_SRC_DIR}/adc.c
)

add_wp5_unit_test(unit_script
    unit/test_script.c
    ${WP5_SRC_DIR}/script.c
    ${WP5_SRC_DIR}/dst_time.c
)

add_wp5_unit_test(unit_dst
    unit/test_dst.c
    ${WP5_SRC_DIR}/dst.c
    ${WP5_SRC_DIR}/dst_time.c
)

add_wp5_unit_test(unit_bootsel
    unit/test_bootsel.c
)

add_wp5_unit_test(unit_led_dummy_load
    unit/test_led_dummy_load.c
    ${WP5_SRC_DIR}/led.c
    ${WP5_SRC_DIR}/dummy_load.c
)

add_wp5_unit_test(unit_fatfs_disk
    unit/test_fatfs_disk.c
    ${WP5_SRC_DIR}/fatfs_disk.c
)

add_wp5_unit_test(unit_warm_reboot
    unit/test_warm_reboot.c
    ${WP5_SRC_DIR}/warm_reboot.c
)

add_wp5_unit_test(unit_ota_crypto
    unit/test_ota_crypto.c
    ${WP5_SRC_DIR}/ota_crypto.c
)

add_wp5_unit_test(unit_ota
    unit/test_ota.c
    ${WP5_SRC_DIR}/ota.c
    ${WP5_SRC_DIR}/ota_crypto.c
    ${WP5_SRC_DIR}/file_admin.c
)
target_compile_definitions(unit_ota PRIVATE
    WP5_TEST_FLASH_XIP=1
)
