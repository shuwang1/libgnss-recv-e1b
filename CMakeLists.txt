cmake_minimum_required(VERSION 3.10)
if(POLICY CMP0079)
    cmake_policy(SET CMP0079 NEW)
endif()
project(libgnss-recv-e1b C)

# Set standard C flags
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_EXTENSIONS ON) # for gnu11
set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -Wall -Wextra")
# A mismatched pointer type is only a warning in C, and the corruption it
# causes is silent: test_gen_recv passed an unpacked chip array into a
# bit-packed field and the receiver tracked nothing for 37 s. Fail here instead.
set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -Werror=incompatible-pointer-types")

# Build options
option(FLOAT_CARR_PHASE "Use high-precision floating-point carrier phase instead of fixed-point" OFF)
option(ENABLE_COVERAGE "Enable C code coverage reporting" OFF)
option(BUILD_TESTS "Build unit tests" ON)
option(USE_KISSFFT "Use KissFFT instead of PFFFT as the 1D acquisition FFT backend" OFF)
if(NOT DEFINED GNSS_FFT_BACKEND)
    if(USE_KISSFFT)
        set(GNSS_FFT_BACKEND "KISSFFT")
    else()
        set(GNSS_FFT_BACKEND "PFFFT")
    endif()
endif()
string(TOUPPER "${GNSS_FFT_BACKEND}" GNSS_FFT_BACKEND_UPPER)

if(ENABLE_COVERAGE)
    # This is a C-only project (project(... C)), so CMAKE_CXX_COMPILER_ID is empty
    # here. The old guard tested it, never matched, and ENABLE_COVERAGE=ON silently
    # added no instrumentation while still printing "Coverage reporting enabled".
    if(NOT CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        message(FATAL_ERROR "ENABLE_COVERAGE=ON needs GCC or Clang; C compiler id is '${CMAKE_C_COMPILER_ID}'")
    endif()
    # Keep instrumented code at -O2: at -O0 the acquisition test suite exceeds
    # its CTest timeouts on CI without improving coverage.
    add_compile_options(--coverage -O2 -g)
    add_link_options(--coverage)
    message(STATUS "Coverage instrumentation enabled for ${CMAKE_C_COMPILER_ID}: --coverage -O2 -g")

    # Fail the configure rather than ship an uninstrumented "coverage" build, which
    # is exactly how this went unnoticed.
    get_directory_property(_cov_compile_options COMPILE_OPTIONS)
    if(NOT _cov_compile_options MATCHES "--coverage")
        message(FATAL_ERROR "ENABLE_COVERAGE=ON but --coverage is absent from COMPILE_OPTIONS: ${_cov_compile_options}")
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
set(UNITY_DIR lib/libgnss-util)

# ---- Submodule libraries ----
# libgnss-codes, libgnss-coding and libgnss-ephemeris each define global custom
# targets named `deploy` and `package_xcframework` under if(BUILD_DEPLOY), which
# defaults ON in all three, so a build that add_subdirectory's more than one of
# them cannot configure at all (duplicate target names). Packaging belongs to
# each library's own top-level build, not to a consumer's.
#
# option() never overwrites an existing cache entry, so a tree configured before
# this line carries BUILD_DEPLOY=ON forward and still fails; clear it once with
# `cmake -B build -U BUILD_DEPLOY`. -DBUILD_DEPLOY=ON still opts back in.
option(BUILD_DEPLOY "Build the vendored deps' deploy/XCFramework targets" OFF)

# Submodules guard their tests with BUILD_TESTING (not our BUILD_TESTS).
# Force it OFF so their test targets (test_ldpc, test_logger, …) do not
# collide with identically-named targets in sibling submodules or our own
# tests/unit/*.c glob.
set(BUILD_TESTING OFF CACHE BOOL "Disable submodule tests" FORCE)

add_subdirectory(lib/pffft)
add_subdirectory(lib/libgnss-codes)
add_subdirectory(lib/libgnss-coding)
add_subdirectory(lib/libgnss-ephemeris)

# ---- Vendored non-CMake libraries ----
file(GLOB UNITY_SRCS "${UNITY_DIR}/source/unity.c")
add_library(unity STATIC ${UNITY_SRCS})
target_include_directories(unity PUBLIC ${UNITY_DIR}/include)
set_target_properties(unity PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_compile_definitions(unity PUBLIC UNITY_INCLUDE_DOUBLE)

# ---- Core library ----
add_library(libgnss-recv-e1b-core STATIC
    source/dsp.c
    source/receiver_output.c
    source/e1b_statemachine.c
    source/e1b_live_engine.c
    source/e1b_pvt_fallback.c
    source/recording.c
    source/sigmf_meta.c
    source/channel.c
    source/pseudorange.c
    source/pvt_engine.c
    source/output.c
    source/carrier_noise.c
    source/phy/acquisition.c
    source/phy/tracking.c
    source/phy/signal.c
    source/mac/ephemeris.c
    source/mac/inav.c
    source/mac/osnma.c
    lib/libgnss-util/source/bits.c
    lib/libgnss-util/source/logger.c
    lib/libgnss-util/source/coordinates.c
    lib/libgnss-util/source/matrix.c
    lib/libgnss-util/source/range.c
    lib/libgnss-util/source/file_util.c
    lib/libgnss-util/source/cJSON.c
    lib/libgnss-util/source/config_ops/config_reader.c
    lib/libgnss-util/source/config_ops/config_writer.c
    lib/libgnss-util/source/config_ops/gnss_sigmf.c
    lib/libgnss-util/source/gnss_cli.c
    lib/libgnss-util/source/almanac/almanac_downloader.c
    lib/libgnss-util/source/almanac/galileo_almanac.c
    lib/libgnss-util/source/pvt_solver.c
    lib/libgnss-util/source/gnss_recv_json.c
    lib/libgnss-util/source/hatch_filter.c
    lib/libgnss-util/source/crypto/galileo_osnma.c
    lib/libgnss-util/source/gnss_sqm.c
    lib/libgnss-util/source/gnss_rt_ring.c
    lib/libgnss-util/source/concurrency/gnss_spsc_ring.c
    lib/libgnss-util/source/gnss_rxcap_v1.c
    # libgnss-util: carrier/code mixers + P/E/L/N correlator (fixed-point DDS + LUTs)
    lib/libgnss-util/source/mixers.c
    lib/libgnss-util/source/correlation/correlators.c
    lib/libgnss-util/source/correlation/correlators_avx2.c
    lib/libgnss-util/source/correlation/correlators_avx512.c
    lib/libgnss-util/source/lut.c
    # libgnss-util: acquisition subsystem (compute workspace, config, peak search)
    lib/libgnss-util/source/acquisition/acquisition_compute_1d.c
    lib/libgnss-util/source/acquisition/acquisition_config.c
    lib/libgnss-util/source/acquisition/peak_search.c
    lib/libgnss-util/source/acquisition/acquisition_proc_compute_noncoherent.c
    lib/libgnss-util/source/acquisition/acquisition_proc_compute_diff_coherent.c
    lib/libgnss-util/source/acquisition/acquisition_proc_compute_dual_channel.c
    # PFFFT (single and double-precision FFT, SSE2)
    lib/pffft/src/pffft.c
    lib/pffft/src/pffft_double.c
    lib/pffft/src/pffft_common.c
    lib/pffft/src/fftpack.c
    # E1C code helpers (in libgnss-codes but not in its .so)
    lib/libgnss-codes/src/gnss_cmn.c
    lib/libgnss-codes/src/Galileo/galileo_codes.c
    # CRC-24Q and Viterbi from libgnss-coding
    lib/libgnss-coding/src/crc24.c
    lib/libgnss-coding/src/inav_viterbi.c
    # libgnss-ephemeris: I/NAV ephemeris decoder
    lib/libgnss-ephemeris/source/inav2ephemeris.c
    # libgnss-ephemeris: Newton-Raphson satellite PVT
    lib/libgnss-ephemeris/source/satellite_pvt/galileo_satellite_positioning.c
    lib/libgnss-ephemeris/source/satellite_pvt/galileo_satpos.c
    # libgnss-ephemeris: time utilities
    lib/libgnss-ephemeris/source/date_time.c
    # libgnss-ephemeris: Goad-Goodman tropospheric model
    lib/libgnss-ephemeris/source/tropospheric_delays/goad_goodman.c
    # libgnss-ephemeris: Annex-F NeQuick-G ionospheric model
    lib/libgnss-ephemeris/source/ionospheric_delays/nequick_g_model.c
    lib/libgnss-ephemeris/source/ionospheric_delays/nequick_g_tables.c
    lib/libgnss-util/source/gnss_rtklib_bridge.c
    lib/libgnss-util/source/gnss_geo_export.c
    lib/libgnss-util/source/rtklib/rtkcmn.c
    lib/libgnss-util/source/rtklib/ephemeris.c
    lib/libgnss-util/source/rtklib/preceph.c
    lib/libgnss-util/source/rtklib/sbas.c
    lib/libgnss-util/source/rtklib/pntpos.c
    lib/libgnss-util/source/rtklib/rtkpos.c
    lib/libgnss-util/source/rtklib/lambda.c
    lib/libgnss-util/source/rtklib/rinex.c
    lib/libgnss-util/source/rtcm/rtcm.c
    lib/libgnss-util/source/rtcm/rtcm2.c
    lib/libgnss-util/source/rtcm/rtcm3.c
    lib/libgnss-util/source/rtcm/rtcm3e.c
    lib/libgnss-util/source/rtklib/ionex.c
    lib/libgnss-util/source/rtklib/qzslex.c
    lib/libgnss-util/source/rtklib/ppp.c
    lib/libgnss-util/source/rtklib/ppp_ar.c
)
add_definitions(-DENAGPS -DENAGLO -DENAGAL -DENACMP -DENAQZS)

target_include_directories(libgnss-recv-e1b-core PUBLIC
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_SOURCE_DIR}/lib/pffft/include/pffft
    ${CMAKE_SOURCE_DIR}/lib/libgnss-codes/inc
    ${CMAKE_SOURCE_DIR}/lib/libgnss-coding/inc
    ${CMAKE_SOURCE_DIR}/lib/libgnss-ephemeris/include
    ${CMAKE_SOURCE_DIR}/lib/libgnss-util/include
)
if(GNSS_FFT_BACKEND_UPPER STREQUAL "KISSFFT" OR USE_KISSFFT)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/lib/kissfft/kiss_fft.c")
        set(KISSFFT_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/lib/kissfft")
    elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/lib/libgnss-util/lib/kissfft/kiss_fft.c")
        set(KISSFFT_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/lib/libgnss-util/lib/kissfft")
    else()
        include(FetchContent)
        FetchContent_Declare(
            kissfft_fetch
            URL https://github.com/mborgerding/kissfft/archive/f3fd3a58f1b98972d0f06a1db775a984198cb788.tar.gz
            URL_HASH SHA256=eeca93f5f1200f1f1b41722b1b64b48038aa9e24f10d2b3e0d7e9c334513f058
        )
        FetchContent_GetProperties(kissfft_fetch)
        if(NOT kissfft_fetch_POPULATED)
            FetchContent_Populate(kissfft_fetch)
        endif()
        set(KISSFFT_SOURCE_DIR "${kissfft_fetch_SOURCE_DIR}")
    endif()
    target_sources(libgnss-recv-e1b-core PRIVATE "${KISSFFT_SOURCE_DIR}/kiss_fft.c")
    target_include_directories(libgnss-recv-e1b-core PUBLIC "${KISSFFT_SOURCE_DIR}")
    target_compile_definitions(libgnss-recv-e1b-core PUBLIC GNSS_UTIL_FFT_KISSFFT=1)
else()
    target_compile_definitions(libgnss-recv-e1b-core PUBLIC GNSS_UTIL_FFT_PFFFT=1)
endif()

# Compiler flags for AVX2 and AVX-512 accelerated correlators
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    set_source_files_properties(lib/libgnss-util/source/correlation/correlators_avx2.c PROPERTIES COMPILE_FLAGS "-mavx2 -mfma")
    set_source_files_properties(lib/libgnss-util/source/correlation/correlators_avx512.c PROPERTIES COMPILE_FLAGS "-mavx512f -mavx512bw -mavx512dq -mavx512vl -mfma")
elseif(MSVC)
    set_source_files_properties(lib/libgnss-util/source/correlation/correlators_avx2.c PROPERTIES COMPILE_FLAGS "/arch:AVX2")
    set_source_files_properties(lib/libgnss-util/source/correlation/correlators_avx512.c PROPERTIES COMPILE_FLAGS "/arch:AVX512")
endif()



find_package(Threads REQUIRED)
find_package(OpenMP)
target_link_libraries(libgnss-recv-e1b-core PUBLIC
    m
    Threads::Threads
    ${CMAKE_DL_LIBS}
)
if(OpenMP_C_FOUND)
    target_link_libraries(libgnss-recv-e1b-core PUBLIC OpenMP::OpenMP_C)
endif()

# ---- CLI executable ----
add_executable(libgnss-recv-e1b-cli examples/main-cli.c)
target_link_libraries(libgnss-recv-e1b-cli libgnss-recv-e1b-core)



# --- Applications ---
file(GLOB APP_SRCS "examples/*.c")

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
    # e2etest runs a 36 s synthetic end-to-end; the default 30 s ctest timeout
    # is not enough.
    if(${app_name} STREQUAL "e2etest")
        set_tests_properties(e2etest PROPERTIES TIMEOUT 90)
    endif()
endforeach()

# The generator's own fixture must survive I/NAV encode->decode. Without this a
# fixture field the encoder never transmits (sqrtA, once) makes every recording
# gen writes broadcast a zero semi-major axis, and no run of the receiver can
# produce a valid ephemeris -- while every test stays green.
add_test(NAME gen_fixture_ephemeris COMMAND gen --check-eph)

# --- Unit Tests ---
# --- Applications ---
file(GLOB UNIT_TEST_SRCS "tests/unit/*.c")
foreach(test_src ${UNIT_TEST_SRCS})
    get_filename_component(test_name ${test_src} NAME_WE)
    add_executable(${test_name} ${test_src})
    target_link_libraries(${test_name} PRIVATE libgnss-recv-e1b-core unity)
    add_test(NAME ${test_name} COMMAND ${test_name})
endforeach()

# --- Integration Test (generator → receiver) ---
# The gen PHY compiles as a minimal single-file library: awgn.c comes along
# because e1b_signal_waveforms.c uses it; QUARTER_SIN_LUT is provided by the
# receiver core's own libgnss-util lut.c (linked into test_gen_recv), so
# lut.c must NOT be compiled again here.
set(GEN_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../libgnss-gen-e1b)
if(EXISTS ${GEN_DIR}/source/phy/e1b_signal_waveforms.c)
    add_library(gnss-gen-e1b-phy STATIC
        ${GEN_DIR}/source/phy/e1b_signal_waveforms.c
        ${GEN_DIR}/lib/libgnss-channels/source/channel_models/awgn.c
    )
    # libgnss-util/include must precede ${GEN_DIR}/include: the generator's
    # legacy include/lut.h (cosTable era) would otherwise shadow the real one.
    target_include_directories(gnss-gen-e1b-phy PUBLIC
        ${GEN_DIR}/lib/libgnss-util/include
        ${GEN_DIR}/include
        ${GEN_DIR}/lib/libgnss-codes/inc
        ${GEN_DIR}/lib/libgnss-ephemeris/include
        ${GEN_DIR}/lib/libgnss-channels/include
        ${GEN_DIR}/lib/libgnss-channels/include/channel_models
    )
    target_link_libraries(gnss-gen-e1b-phy PUBLIC gnss-codes m)
    set_target_properties(gnss-gen-e1b-phy PROPERTIES POSITION_INDEPENDENT_CODE ON)

    add_executable(test_gen_recv
        tests/validation/test_gen_recv.c
        # e1b_signal_waveforms.c synthesises with the shared multi-BOC kernel,
        # which the receiver core deliberately does not compile.
        lib/libgnss-util/source/waveforms/boc_synthesis.c
    )
    # This repo's libgnss-util headers must win over gnss-gen-e1b-phy's PUBLIC
    # include dirs, which resolve to the generator checkout's own libgnss-util
    # copy; the two are independent submodules and can lag one another.
    target_include_directories(test_gen_recv PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/lib/libgnss-util/include)
    target_link_libraries(test_gen_recv PRIVATE libgnss-recv-e1b-core gnss-gen-e1b-phy)
    add_test(NAME test_gen_recv COMMAND test_gen_recv)
    # test_gen_recv runs a 38 s generator-to-receiver integration; the default
    # 30 s ctest timeout is not enough.
    set_tests_properties(test_gen_recv PROPERTIES TIMEOUT 120)

    # Acquisition must find a satellite at every code phase within the period.
    # RED until the code-phase blind zone is fixed -- see the file header for the
    # two widths the two measurement routes report, and why they disagree.
    add_executable(test_acq_code_phase_sweep
        tests/validation/test_acq_code_phase_sweep.c
        lib/libgnss-util/source/waveforms/boc_synthesis.c
    )
    target_include_directories(test_acq_code_phase_sweep PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/lib/libgnss-util/include)
    target_link_libraries(test_acq_code_phase_sweep PRIVATE
        libgnss-recv-e1b-core gnss-gen-e1b-phy)
    add_test(NAME test_acq_code_phase_sweep COMMAND test_acq_code_phase_sweep)
    set_tests_properties(test_acq_code_phase_sweep PROPERTIES TIMEOUT 900)

    # Same assertion, but measured on a capture the generator itself produced --
    # the path the original field observation came from.  Both routes report the
    # same ~3000-sample blind band, so this is the independent confirmation
    # rather than a replacement; it shells out to the generator binary at run
    # time and fails loudly if that binary is missing.
    # Resolve to a real path first: the generator's path buffers are MAX_CHAR
    # (100) and the un-normalised ${GEN_DIR} form with its ".." segment is 108
    # characters for the RINEX, which it silently truncates and then reports as
    # "Failed to open RINEX file: .../20feb".
    get_filename_component(GEN_ROOT "${GEN_DIR}" REALPATH)
    set(GEN_CLI_BIN "${GEN_ROOT}/build/galileo-sdr-sim" CACHE FILEPATH
        "Generator CLI binary used by validation tests")
    add_executable(test_acq_capture_phase_sweep
        tests/validation/test_acq_capture_phase_sweep.c)
    target_compile_definitions(test_acq_capture_phase_sweep PRIVATE
        GEN_CLI="${GEN_CLI_BIN}"
        GEN_RINEX="${GEN_ROOT}/data/rinex_files/20feb2022.rnx"
        # A 10 s capture at 4.092 MHz is 164 MB; /tmp here is a 16 GB tmpfs that
        # old harness captures have filled, so scratch goes to the build tree.
        TEST_TMP_CAPTURE="${CMAKE_CURRENT_BINARY_DIR}/test_acq_phase_capture.bin")
    target_link_libraries(test_acq_capture_phase_sweep PRIVATE
        libgnss-recv-e1b-core)
    add_test(NAME test_acq_capture_phase_sweep COMMAND test_acq_capture_phase_sweep)
    set_tests_properties(test_acq_capture_phase_sweep PROPERTIES TIMEOUT 900)

    # A replica with no satellite behind it must not be admitted on the residual
    # hump of a neighbouring transmission.  Measured on the generator's own Tokyo
    # capture with both visible satellites on air and no thermal noise -- the
    # condition the ghost was observed under; the file header records the three
    # measurements that rule out near-far cross-correlation.
    add_executable(test_acq_residual_ghost
        tests/validation/test_acq_residual_ghost.c)
    target_compile_definitions(test_acq_residual_ghost PRIVATE
        GEN_CLI="${GEN_CLI_BIN}"
        GEN_RINEX="${GEN_ROOT}/data/rinex_files/20feb2022.rnx"
        TEST_GHOST_CAPTURE="${CMAKE_CURRENT_BINARY_DIR}/test_acq_residual_ghost.bin")
    target_link_libraries(test_acq_residual_ghost PRIVATE
        libgnss-recv-e1b-core)
    add_test(NAME test_acq_residual_ghost COMMAND test_acq_residual_ghost)
    set_tests_properties(test_acq_residual_ghost PROPERTIES TIMEOUT 900)
endif()

# Half-rate monitor live-fire: force a one-step (125 Hz) false lock and
# require the guard - not the loop filters - to restore truth. Complements
# synthtest, which only proves the guard stays silent on healthy locks.
add_executable(test_half_rate_guard tests/validation/test_half_rate_guard.c)
target_link_libraries(test_half_rate_guard PRIVATE libgnss-recv-e1b-core)
add_test(NAME test_half_rate_guard COMMAND test_half_rate_guard)

# Acquisition admission gate: a noise-only stream (no satellite on air) must
# admit none of the 36 channels, and the same stream carrying one real PRN 12
# carrier must admit that one. The 35 dB-Hz "cn0" in acquisition.c is a
# peak-over-surface-mean detection statistic, not a C/N0, and at a 4 ms period
# its threshold sits on the pure-noise distribution - see the file header.
add_executable(test_acq_false_lock tests/validation/test_acq_false_lock.c)
target_link_libraries(test_acq_false_lock PRIVATE libgnss-recv-e1b-core)
add_test(NAME test_acq_false_lock COMMAND test_acq_false_lock)
set_tests_properties(test_acq_false_lock PROPERTIES TIMEOUT 900)

# --- Integration Test (galileo-sdr-sim → receiver, requires pre-generated ishort) ---
add_executable(test_sdr_sim_recv tests/validation/test_sdr_sim_recv.c)
target_link_libraries(test_sdr_sim_recv PRIVATE libgnss-recv-e1b-core)

# --- Test labels ---
# Every test registered in THIS directory belongs to this repo. The vendored deps
# register theirs from their own subdirectories, so they are absent from this
# property and `ctest -L e1b` is the gate over our own suite alone. The set is
# derived rather than listed, so a conditionally-registered test cannot be missed
# and the documented count cannot drift the way the old "13 tests" did:
#     ctest -N -L e1b | tail -1
get_property(_e1b_own_tests DIRECTORY PROPERTY TESTS)
if(_e1b_own_tests)
    set_tests_properties(${_e1b_own_tests} PROPERTIES LABELS e1b)
endif()
# F01-BGD / F05 regression tests are quick unit tests (repo label + unit;fast).
# Must come after the blanket e1b assignment above, which replaces LABELS.
set_tests_properties(test_bgd_workaround test_tracking_kh_dll PROPERTIES LABELS "e1b;unit;fast")
