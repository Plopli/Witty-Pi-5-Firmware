cmake_minimum_required(VERSION 3.20)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

set(PICO_PLATFORM "rp2350" CACHE INTERNAL "")
set(PICO_BOARD "uugear_wittypi5_hat_plus" CACHE INTERNAL "")
set(PICO_BOARD_HEADER_DIRS "${CMAKE_CURRENT_SOURCE_DIR}/src" CACHE INTERNAL "")

set(PICO_SDK_PATH "${CMAKE_CURRENT_SOURCE_DIR}/lib/pico-sdk")
include(pico_sdk_import.cmake)

project(wp5fw C CXX ASM)

execute_process(COMMAND ${CMAKE_C_COMPILER} --version OUTPUT_VARIABLE GCC_VERSION_OUTPUT)
string(REGEX MATCH "([0-9]+\\.[0-9]+)" GCC_MAJOR_MINOR_VERSION "${GCC_VERSION_OUTPUT}")
message(STATUS "Detected GCC Version: ${GCC_MAJOR_MINOR_VERSION}")
if (GCC_MAJOR_MINOR_VERSION VERSION_LESS "14.2")
    message(FATAL_ERROR "GCC version ${GCC_MAJOR_MINOR_VERSION} is too old. Please use GCC 14.2 or newer.")
endif()

if (NOT PICO_SDK_VERSION_STRING VERSION_EQUAL "2.2.0")
    message(FATAL_ERROR
        "This firmware contains a local pico_i2c_slave compatibility layer "
        "based on Pico SDK 2.2.0. Review it before building with SDK "
        "${PICO_SDK_VERSION_STRING}."
    )
endif()

add_compile_definitions(PICO_XOSC_STARTUP_DELAY_MULTIPLIER=64)

pico_sdk_init()

file(GLOB_RECURSE SOURCES "src/*.c")


function(add_wp5_firmware TARGET_NAME PRODUCT)
    set(ENABLE_TBYB OFF)
    if (ARGC GREATER 2)
        set(ENABLE_TBYB ${ARGV2})
    endif()

    add_executable(${TARGET_NAME}
        ${SOURCES}
        ${PICO_SDK_PATH}/lib/tinyusb/lib/fatfs/source/ff.c
    )

    target_compile_definitions(${TARGET_NAME} PRIVATE
        WP5_PRODUCT=${PRODUCT}
    )

    if (ENABLE_TBYB)
        target_compile_definitions(${TARGET_NAME} PRIVATE
            PICO_CRT0_IMAGE_TYPE_TBYB=1
        )
    endif()

    target_sources(${TARGET_NAME} PRIVATE
        ${CMAKE_CURRENT_LIST_DIR}/compat/pico_i2c_slave/wp5_i2c_slave.c
        ${CMAKE_CURRENT_SOURCE_DIR}/src/adc_start2.S
    )

    target_include_directories(${TARGET_NAME} PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${PICO_SDK_PATH}/lib/tinyusb/lib/fatfs/source
        ${CMAKE_CURRENT_LIST_DIR}/compat/pico_i2c_slave
        ${PICO_SDK_PATH}/src/rp2_common/pico_i2c_slave/include
    )

    # Pull in dependencies
    target_link_libraries(${TARGET_NAME}
        pico_stdlib
        tinyusb_board
        tinyusb_device
        hardware_powman
        hardware_watchdog
        hardware_i2c
        hardware_adc
        hardware_irq
    )

    # Enable USB output and UART output
    pico_enable_stdio_usb(${TARGET_NAME} 1)
    pico_enable_stdio_uart(${TARGET_NAME} 1)

    # Create map/bin/hex/uf2 files etc.
    pico_add_extra_outputs(${TARGET_NAME})

endfunction()


add_wp5_firmware(wp5fw_hat_plus 1)
add_wp5_firmware(wp5fw_mini 2)
add_wp5_firmware(wp5fw_hat_plus_ota 1 ON)
add_wp5_firmware(wp5fw_mini_ota 2 ON)

find_program(WP5_PICOTOOL picotool REQUIRED)
find_package(Python3 REQUIRED COMPONENTS Interpreter)

set(WP5_PARTITIONS_JSON "${CMAKE_CURRENT_SOURCE_DIR}/partitions.json")
set(WP5_PT_UF2 "${CMAKE_CURRENT_BINARY_DIR}/pt.uf2")

add_custom_command(
    OUTPUT "${WP5_PT_UF2}"
    COMMAND "${WP5_PICOTOOL}" partition create "${WP5_PARTITIONS_JSON}" "${WP5_PT_UF2}"
    DEPENDS "${WP5_PARTITIONS_JSON}"
    COMMENT "Generating RP2350 A/B partition table UF2 (pt.uf2)"
    VERBATIM
)

add_custom_target(wp5_partition_table ALL
    DEPENDS "${WP5_PT_UF2}"
)

function(add_wp5_factory_uf2 TARGET_NAME APP_TARGET)
    set(APP_BIN "${CMAKE_CURRENT_BINARY_DIR}/${APP_TARGET}.bin")
    set(OUT_UF2 "${CMAKE_CURRENT_BINARY_DIR}/${APP_TARGET}_factory.uf2")
    add_custom_command(
        OUTPUT "${OUT_UF2}"
        COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tools/make_factory_uf2.py"
            --picotool "${WP5_PICOTOOL}"
            --pt-json "${WP5_PARTITIONS_JSON}"
            --app-bin "${APP_BIN}"
            --slot-offset 0x002000
            --slot-size 0x0F7000
            --out-uf2 "${OUT_UF2}"
        DEPENDS "${APP_TARGET}" "${WP5_PARTITIONS_JSON}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/make_factory_uf2.py"
        COMMENT "Generating factory UF2 (${APP_TARGET}_factory.uf2)"
        VERBATIM
    )
    add_custom_target(${TARGET_NAME} ALL
        DEPENDS "${OUT_UF2}"
    )
endfunction()

add_wp5_factory_uf2(wp5fw_hat_plus_factory wp5fw_hat_plus)
add_wp5_factory_uf2(wp5fw_mini_factory wp5fw_mini)
