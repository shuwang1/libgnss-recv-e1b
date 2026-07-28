cmake_minimum_required(VERSION 3.10)
project(libgnss-recv-e1b C)

# Set standard C flags
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_EXTENSIONS ON) # for gnu11
set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -Wall -Wextra")

# Build options
option(FLOAT_CARR_PHASE "Use high-precision floating-point carrier phase instead of fixed-point" OFF)
option(ENABLE_COVERAGE "Enable C++ code coverage reporting" OFF)
option(BUILD_TESTS "Build unit tests" ON)

if(ENABLE_COVERAGE)
    message(STATUS "Coverage reporting enabled")

    # Add flags to GCC/Clang compilers
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        add_compile_options(--coverage -O0 -g)
        add_link_options(--coverage)
    else()
        message(WARNING "Coverage is only supported on GCC/Clang")
    endif()
endif()

#add_compile_options(-Wall -Wextra -O2)
# Build type setup (default to RelWithDebInfo equivalent to -O2 -g)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()


# Directories
set(EPHEME_DIR lib/libgnss-ephemeris)
set(CODING_DIR lib/libgnss-coding)
set(CODES_DIR lib/libgnss-codes)
set(PFFFT_DIR lib/pffft)
set(UNITY_DIR lib/unity)
set(LOG_DIR lib/log)

# ---- Submodule libraries ----
add_subdirectory(lib/pffft)
add_subdirectory(lib/libgnss-codes)
add_subdirectory(lib/libgnss-coding)
add_subdirectory(lib/libgnss-ephemeris)

# ---- Core library ----
add_library(gnss_recv_e1b_core STATIC
    source/dsp.c
    source/bits.c
    source/inav.c
    source/logger.c
    source/signal.c
    source/receiver.c
    source/ephemeris.c
    source/recording.c
    source/mac/channel.c
    source/phy/acquisition.c
    source/phy/tracking.c
)

target_include_directories(gnss_recv_e1b_core PUBLIC
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_SOURCE_DIR}/lib/pffft/
    ${CMAKE_SOURCE_DIR}/lib/libgnss-codes/inc
    ${CMAKE_SOURCE_DIR}/lib/libgnss-coding/inc
    ${CMAKE_SOURCE_DIR}/lib/libgnss-ephemeris/include
)


target_link_libraries(gnss_recv_e1b_core PUBLIC
    gnss-codes
    gnss-coding
    gnss-ephemeris
    m
    Threads::Threads
)

# ---- CLI executable ----
add_executable(libgnss-rev-e1b-cli examples/main_libgnss_recv_e1b.c)
target_link_libraries(libgnss-recv-e1b-cli gnss_recv_e1b_core)

# # --- Vendored Dependencies ---
# file(GLOB_RECURSE CODES_SRCS "${CODES_DIR}/src/*.c")
# # The receiver's source/logger.c is a superset of libgnss-codes/src/logger.c;
# # exclude the codes copy to avoid duplicate-symbol link errors.
# list(FILTER CODES_SRCS EXCLUDE REGEX "logger\\.c$")
# add_library(gnss-codes STATIC ${CODES_SRCS})
# target_include_directories(gnss-codes PUBLIC ${CODES_DIR}/inc)
# set_target_properties(gnss-codes PROPERTIES POSITION_INDEPENDENT_CODE ON)
#
# file(GLOB CODING_SRCS "${CODING_DIR}/src/*.c")
# list(FILTER CODING_SRCS EXCLUDE REGEX "logger\\.c$")
# add_library(gnss-coding STATIC ${CODING_SRCS})
# target_include_directories(gnss-coding PUBLIC ${CODING_DIR}/inc)
# set_target_properties(gnss-coding PROPERTIES POSITION_INDEPENDENT_CODE ON)
#
# add_library(pffft STATIC "${PFFFT_DIR}/pffft.c")
# target_include_directories(pffft PUBLIC ${PFFFT_DIR})
# set_target_properties(pffft PROPERTIES POSITION_INDEPENDENT_CODE ON)
#
# file(GLOB LOG_SRCS "${LOG_DIR}/src/*.c")
# add_library(log STATIC ${LOG_SRCS})
# target_include_directories(log PUBLIC ${LOG_DIR}/inc)
# set_target_properties(log PROPERTIES POSITION_INDEPENDENT_CODE ON)
#
# file(GLOB UNITY_SRCS "${UNITY_DIR}/src/*.c")
# add_library(unity STATIC ${UNITY_SRCS})
# target_include_directories(unity PUBLIC ${UNITY_DIR}/inc)
# set_target_properties(unity PROPERTIES POSITION_INDEPENDENT_CODE ON)
#
# file(GLOB_RECURSE EPHEME_SRCS "${EPHEME_DIR}/source/*.c")
# list(FILTER EPHEME_SRCS EXCLUDE REGEX "logger\\.c$")
# add_library(gnss-ephemeris STATIC ${EPHEME_SRCS})
# target_include_directories(gnss-ephemeris PUBLIC ${EPHEME_DIR}/include)
# set_target_properties(gnss-ephemeris PROPERTIES POSITION_INDEPENDENT_CODE ON)



# # --- Receiver Library ---
# file(GLOB RECV_SRCS "source/*.c")
# add_library(libgnss-recv-e1b-core STATIC ${RECV_SRCS})
# target_include_directories(libgnss-recv-e1b-core PUBLIC include)
# target_link_libraries(libgnss-recv-e1b-core PUBLIC gnss-codes gnss-coding gnss-ephemeris pffft log m)
#
# # --- Applications ---
# file(GLOB APP_SRCS "examples/*.c")



# Enable testing
enable_testing()
foreach(app_src ${APP_SRCS})
    get_filename_component(app_name ${app_src} NAME_WE)
    add_executable(${app_name} ${app_src})
    target_link_libraries(${app_name} PRIVATE libgnss-recv-e1b-core)

    # Register only hermetic tests for CTest
    if(${app_name} MATCHES "^(selftest|inavtest|synthtest|e2etest)$")
        add_test(NAME ${app_name} COMMAND ${app_name})
        target_link_libraries(${app_name} PRIVATE unity)
    endif()
endforeach()

# --- Unit Tests ---
file(GLOB UNIT_TEST_SRCS "tests/unit/*.c")
foreach(test_src ${UNIT_TEST_SRCS})
    get_filename_component(test_name ${test_src} NAME_WE)
    add_executable(${test_name} ${test_src})
    target_link_libraries(${test_name} PRIVATE libgnss-recv-e1b-core unity)
    add_test(NAME ${test_name} COMMAND ${test_name})
endforeach()

# --- Integration Test (generator → receiver) ---
set(GEN_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../libgnss-gen-e1b)
if(EXISTS ${GEN_DIR}/source/phy/e1b_synth.c)
    add_library(gnss-gen-e1b-phy STATIC
        ${GEN_DIR}/source/phy/e1b_synth.c
    )
    target_include_directories(gnss-gen-e1b-phy PUBLIC
        ${GEN_DIR}/include
        ${GEN_DIR}/lib/libgnss-codes/inc
    )
    target_link_libraries(gnss-gen-e1b-phy PUBLIC gnss-codes m)
    set_target_properties(gnss-gen-e1b-phy PROPERTIES POSITION_INDEPENDENT_CODE ON)

    add_executable(test_gen_recv tests/validation/test_gen_recv.c)
    target_link_libraries(test_gen_recv PRIVATE libgnss-recv-e1b-core gnss-gen-e1b-phy)
    add_test(NAME test_gen_recv COMMAND test_gen_recv)
endif()

# --- Integration Test (galileo-sdr-sim → receiver, requires pre-generated ishort) ---
add_executable(test_sdr_sim_recv tests/validation/test_sdr_sim_recv.c)
target_link_libraries(test_sdr_sim_recv PRIVATE libgnss-recv-e1b-core)
