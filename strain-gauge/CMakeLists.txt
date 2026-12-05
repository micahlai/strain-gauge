# Generated Cmake Pico project file

cmake_minimum_required(VERSION 3.13)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Initialise pico_sdk from installed location
# (note this can come from environment, CMake cache etc)

# == DO NOT EDIT THE FOLLOWING LINES for the Raspberry Pi Pico VS Code Extension to work ==
if(WIN32)
    set(USERHOME $ENV{USERPROFILE})
else()
    set(USERHOME $ENV{HOME})
endif()
set(sdkVersion 2.3.1)
set(toolchainVersion 15_2_Rel1)
set(picotoolVersion 2.3.1)
set(picoVscode ${USERHOME}/.pico-sdk/cmake/pico-vscode.cmake)
if (EXISTS ${picoVscode})
    include(${picoVscode})
endif()
# ====================================================================================
set(PICO_BOARD pico CACHE STRING "Board type")

# Pull in Raspberry Pi Pico SDK (must be before project)
include(pico_sdk_import.cmake)

project(strain-gauge C CXX ASM)

# Initialise the Raspberry Pi Pico SDK
pico_sdk_init()

# Add executable. Default name is the project name, version 0.1

add_executable(strain-gauge strain-gauge.c )

pico_set_program_name(strain-gauge "strain-gauge")
pico_set_program_version(strain-gauge "0.1")

# Modify the below lines to enable/disable output over UART/USB
pico_enable_stdio_uart(strain-gauge 0)
pico_enable_stdio_usb(strain-gauge 1)

# Add the standard library to the build
target_link_libraries(strain-gauge
        pico_stdlib
        hardware_spi)

# Add the standard include files to the build
target_include_directories(strain-gauge PRIVATE
        ${CMAKE_CURRENT_LIST_DIR}
)

pico_add_extra_outputs(strain-gauge)

add_executable(strain-gauge-scope strain-gauge.c)
target_compile_definitions(strain-gauge-scope PRIVATE ADC_SCOPE=1)
target_link_libraries(strain-gauge-scope pico_stdlib hardware_spi pico_multicore)
pico_set_program_name(strain-gauge-scope "strain-gauge-scope")
pico_enable_stdio_uart(strain-gauge-scope 0)
pico_enable_stdio_usb(strain-gauge-scope 1)
pico_add_extra_outputs(strain-gauge-scope)

set(CAN_TX_CLOCK_HZ 0 CACHE STRING "Strain-gauge CAN crystal frequency (0 detects it)")
set(CAN_RX_CLOCK_HZ 0 CACHE STRING "CEVTeensy CAN crystal frequency (0 detects it)")
add_executable(strain-gauge-can strain-gauge.c mcp251863.c)
target_compile_definitions(strain-gauge-can PRIVATE ADC_SCOPE=1 ADC_CAN=1 CAN_CLOCK_HZ=${CAN_TX_CLOCK_HZ})
target_link_libraries(strain-gauge-can pico_stdlib hardware_spi pico_multicore)

add_executable(cevteensy-can-scope can_receiver.c mcp251863.c)
target_compile_definitions(cevteensy-can-scope PRIVATE CAN_CLOCK_HZ=${CAN_RX_CLOCK_HZ})
target_link_libraries(cevteensy-can-scope pico_stdlib hardware_spi)
# Run the receiver test without overwriting the existing CEVTeensy application.
pico_set_binary_type(cevteensy-can-scope no_flash)

foreach(target strain-gauge-can cevteensy-can-scope)
    pico_set_program_name(${target} "${target}")
    pico_enable_stdio_uart(${target} 0)
    pico_enable_stdio_usb(${target} 1)
    pico_add_extra_outputs(${target})
endforeach()
