cmake_minimum_required(VERSION 3.10)
project(libgnss-recv-e1b C)

# Set standard C flags
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_EXTENSIONS ON) # for gnu11
set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -Wall -Wextra")

# Build type setup (default to RelWithDebInfo equivalent to -O2 -g)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()

# Directories
set(CODES_DIR lib/libgnss-codes)
set(CODING_DIR lib/libgnss-coding)
set(PFFFT_DIR lib/pffft)

# --- Vendored Dependencies ---
file(GLOB_RECURSE CODES_SRCS "${CODES_DIR}/src/*.c")
add_library(gnss-codes STATIC ${CODES_SRCS})
target_include_directories(gnss-codes PUBLIC ${CODES_DIR}/inc)
set_target_properties(gnss-codes PROPERTIES POSITION_INDEPENDENT_CODE ON)

file(GLOB CODING_SRCS "${CODING_DIR}/src/*.c")
add_library(gnss-coding STATIC ${CODING_SRCS})
target_include_directories(gnss-coding PUBLIC ${CODING_DIR}/inc)
set_target_properties(gnss-coding PROPERTIES POSITION_INDEPENDENT_CODE ON)

add_library(pffft STATIC "${PFFFT_DIR}/pffft.c")
target_include_directories(pffft PUBLIC ${PFFFT_DIR})
set_target_properties(pffft PROPERTIES POSITION_INDEPENDENT_CODE ON)

# --- Receiver Library ---
file(GLOB RECV_SRCS "src/*.c")
add_library(gnssrecv STATIC ${RECV_SRCS})
target_include_directories(gnssrecv PUBLIC inc src)
target_link_libraries(gnssrecv PUBLIC gnss-codes gnss-coding pffft m)

# --- Applications ---
file(GLOB APP_SRCS "apps/*.c")

# Enable testing
enable_testing()

foreach(app_src ${APP_SRCS})
    get_filename_component(app_name ${app_src} NAME_WE)
    add_executable(${app_name} ${app_src})
    target_link_libraries(${app_name} PRIVATE gnssrecv)
    
    # Register only hermetic tests for CTest
    if(${app_name} MATCHES "^(selftest|inavtest|synthtest|e2etest)$")
        add_test(NAME ${app_name} COMMAND ${app_name})
    endif()
endforeach()
