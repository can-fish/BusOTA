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
set(CMAKE_PROJECT_NAME node_boot_f103)

# Enable compile command to ease indexing with e.g. clangd
set(CMAKE_EXPORT_COMPILE_COMMANDS TRUE)

# Core project settings
project(${CMAKE_PROJECT_NAME})
message("Build type: " ${CMAKE_BUILD_TYPE})

# Bootloader 必须装入 10KB FLASH（W6：Boot 10K + Meta 2K，App A 起始不变）：Debug 构建也使用 -Os
set(CMAKE_C_FLAGS_DEBUG "-Os -g3")

# Enable CMake support for ASM and C languages
enable_language(C ASM)

# Create an executable object type
add_executable(${CMAKE_PROJECT_NAME})

# Add STM32CubeMX generated sources
add_subdirectory(cmake/stm32cubemx)

# Link directories setup
target_link_directories(${CMAKE_PROJECT_NAME} PRIVATE
    # Add user defined library search paths
)

# Add sources to executable
target_sources(${CMAKE_PROJECT_NAME} PRIVATE
    # Add user sources here
    App/Src/boot_log.c
    App/Src/boot_flash.c
    App/Src/boot_meta.c
    App/Src/boot_update.c
    App/Src/boot_main.c
    ../common/Src/crc16.c
)

# Add include paths
target_include_directories(${CMAKE_PROJECT_NAME} PRIVATE
    # Add user defined include paths
    App/Inc
    ../common/Inc
)

# Add project symbols (macros)
# W6 硬件掉电测试 hold 窗口（默认 0=关闭；1=A->scratch 2=B->A 3=scratch->B 4=最终提交前）
set(BUSOTA_TEST_HOLD_STAGE 0 CACHE STRING "W6 test: swap stage to hold (0=off)")
set(BUSOTA_TEST_HOLD_PAGE 0 CACHE STRING "W6 test: swap page to hold")
target_compile_definitions(${CMAKE_PROJECT_NAME} PRIVATE
    # Add user defined symbols
    BUSOTA_TEST_HOLD_STAGE=${BUSOTA_TEST_HOLD_STAGE}U
    BUSOTA_TEST_HOLD_PAGE=${BUSOTA_TEST_HOLD_PAGE}U
)

# Remove wrong libob.a library dependency when using cpp files
list(REMOVE_ITEM CMAKE_C_IMPLICIT_LINK_LIBRARIES ob)

# Add linked libraries
target_link_libraries(${CMAKE_PROJECT_NAME}
    stm32cubemx

    # Add user defined libraries
)
