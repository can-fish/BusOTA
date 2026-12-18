cmake_minimum_required(VERSION 3.22)

#
# This file is generated only once,
# and is not re-generated if converter is called multiple times.
#
# User is free to modify the file as much as necessary
#

# Setup compiler settings
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)


# Define the build type
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE "Debug")
endif()

# Set the project name
set(CMAKE_PROJECT_NAME node_a_app_f103)

# Enable compile command to ease indexing with e.g. clangd
set(CMAKE_EXPORT_COMPILE_COMMANDS TRUE)

# Core project settings
project(${CMAKE_PROJECT_NAME})
message("Build type: " ${CMAKE_BUILD_TYPE})

# Enable CMake support for ASM and C languages
enable_language(C ASM)

# Create an executable object type
add_executable(${CMAKE_PROJECT_NAME})

# Add STM32CubeMX generated sources
add_subdirectory(cmake/stm32cubemx)

# 24KB App 区紧张：HAL 驱动在 Debug 下也按 -Os 编译（-Os 位于全局 -O0 之后生效）
target_compile_options(STM32_Drivers PRIVATE -Os)

# Link directories setup
target_link_directories(${CMAKE_PROJECT_NAME} PRIVATE
    # Add user defined library search paths
)

# Add sources to executable
target_sources(${CMAKE_PROJECT_NAME} PRIVATE
    # Add user sources here
        App/Src/bsp_can.c
    App/Src/bsp_encoder.c
    App/Src/app_motor.c
    ../common/Src/ringbuf.c
    ../common/Src/log.c
    ../common/Src/crc16.c
    ../common/Src/can_proto.c
    ../common/Src/app_node_proto.c
    ../common/Src/app_flash.c
    ../common/Src/app_update.c
    ../common/Src/ota_proto.c
    ../node_boot_f103/App/Src/boot_flash.c
    ../node_boot_f103/App/Src/boot_meta.c
)

# OTA 新增模块在 Debug 下也使用 -Os：24KB App 区紧张，其余既有源码保持默认 Debug 优化级
set_source_files_properties(
    App/Src/bsp_encoder.c
    App/Src/app_motor.c
    ../common/Src/app_flash.c
    ../common/Src/app_update.c
    ../common/Src/ota_proto.c
    ../node_boot_f103/App/Src/boot_flash.c
    ../node_boot_f103/App/Src/boot_meta.c
    PROPERTIES COMPILE_OPTIONS "-Os"
)

# Add include paths
target_include_directories(${CMAKE_PROJECT_NAME} PRIVATE
    # Add user defined include paths
        App/Inc
    ../common/Inc
    ../node_boot_f103/App/Inc
)

# 节点固件版本（可用 -DNODE_A_FW_VERSION_MINOR=3 等覆盖，编出 OTA 验收镜像）
set(NODE_A_FW_VERSION_MAJOR 0 CACHE STRING "Node A firmware version major")
set(NODE_A_FW_VERSION_MINOR 2 CACHE STRING "Node A firmware version minor")
set(NODE_A_FW_VERSION_PATCH 0 CACHE STRING "Node A firmware version patch")

# 节点 A 电机默认目标转速（可按镜像覆盖做 OTA 转速差异验收）
set(NODE_A_MOTOR_TARGET_RPM 120 CACHE STRING "Node A default motor target rpm")

# Add project symbols (macros)
target_compile_definitions(${CMAKE_PROJECT_NAME} PRIVATE
    # Add user defined symbols
    BUSOTA_FW_VERSION_MAJOR=${NODE_A_FW_VERSION_MAJOR}U
    BUSOTA_FW_VERSION_MINOR=${NODE_A_FW_VERSION_MINOR}U
    BUSOTA_FW_VERSION_PATCH=${NODE_A_FW_VERSION_PATCH}U
    BUSOTA_MOTOR_DEFAULT_RPM=${NODE_A_MOTOR_TARGET_RPM}U
)

option(BUSOTA_TEST_FAULT_NO_CONFIRM "W6 test: reset before trial confirm" OFF)
if(BUSOTA_TEST_FAULT_NO_CONFIRM)
    target_compile_definitions(${CMAKE_PROJECT_NAME} PRIVATE BUSOTA_TEST_FAULT_NO_CONFIRM)
endif()

# Remove wrong libob.a library dependency when using cpp files
list(REMOVE_ITEM CMAKE_C_IMPLICIT_LINK_LIBRARIES ob)

# Add linked libraries
target_link_libraries(${CMAKE_PROJECT_NAME}
    stm32cubemx

    # Add user defined libraries
)
