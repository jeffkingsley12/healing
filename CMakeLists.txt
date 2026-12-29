cmake_minimum_required(VERSION 3.18)
project(hbme VERSION 0.1.1 LANGUAGES C)

include(GNUInstallDirs)

option(HBME_ENABLE_WARNINGS "Enable strict ISO C11 compiler warnings" ON)
option(HBME_BUILD_CLI "Build the hbme command-line executable" ON)
option(HBME_BUILD_TESTS "Build the HBME test suite" ON)
option(HBME_ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(HBME_ALLOW_UNVERIFIED_LIBPNG "Allow configuring against an unverified libpng < 1.6.59" OFF)

set(HBME_WARNING_FLAGS "")
if(HBME_ENABLE_WARNINGS)
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        list(APPEND HBME_WARNING_FLAGS
            -Wall
            -Wextra
            -Wpedantic
            -Wconversion
            -Wshadow
            -Wstrict-prototypes
        )
    endif()
endif()

set(HBME_SAN_COMPILE_FLAGS "")
set(HBME_SAN_LINK_FLAGS "")
if(HBME_ENABLE_SANITIZERS)
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        list(APPEND HBME_SAN_COMPILE_FLAGS -fsanitize=address,undefined -fno-omit-frame-pointer)
        list(APPEND HBME_SAN_LINK_FLAGS -fsanitize=address,undefined)
    else()
        message(WARNING "HBME_ENABLE_SANITIZERS is only supported for GCC and Clang.")
    endif()
endif()

function(hbme_apply_flags target)
    if(HBME_WARNING_FLAGS)
        target_compile_options(${target} PRIVATE ${HBME_WARNING_FLAGS})
    endif()
    if(HBME_SAN_COMPILE_FLAGS)
        target_compile_options(${target} PRIVATE ${HBME_SAN_COMPILE_FLAGS})
    endif()
    if(HBME_SAN_LINK_FLAGS)
        target_link_options(${target} PRIVATE ${HBME_SAN_LINK_FLAGS})
    endif()
endfunction()

find_library(HBME_MATH_LIB m)

# Vendored KissFFT (compiled with double precision and without HBME strict warnings).
add_library(hbme_kissfft OBJECT
    third_party/kissfft/kiss_fft.c
    third_party/kissfft/kiss_fftr.c
)
target_include_directories(hbme_kissfft PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/kissfft"
)
target_compile_definitions(hbme_kissfft PUBLIC kiss_fft_scalar=double)
target_compile_features(hbme_kissfft PUBLIC c_std_11)
set_target_properties(hbme_kissfft PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(HBME_SAN_COMPILE_FLAGS)
    target_compile_options(hbme_kissfft PRIVATE ${HBME_SAN_COMPILE_FLAGS})
endif()
if(HBME_SAN_LINK_FLAGS)
    target_link_options(hbme_kissfft PRIVATE ${HBME_SAN_LINK_FLAGS})
endif()

# Core HBME C11 library (honors BUILD_SHARED_LIBS).
add_library(hbme
    $<TARGET_OBJECTS:hbme_kissfft>
    src/core/checked_math.c
    src/core/context.c
    src/core/error.c
    src/core/hbme_experiment.c
    src/core/hbme_metadata.c
    src/core/hbme_quality.c
    src/core/hbme_synth.c
    src/core/version.c
    src/fft/kissfft_backend.c
    src/image/fft2d.c
    src/image/grayscale.c
    src/image/image_validate.c
    src/image/patch.c
    src/image/ridge_features.c
    src/image/segmentation.c
    src/signal/detrend.c
    src/signal/signal_validate.c
    src/signal/spectrum.c
    src/signal/statistics.c
    src/signal/welch.c
    src/signal/window.c
)
target_include_directories(hbme
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/kissfft
)
target_compile_definitions(hbme PRIVATE kiss_fft_scalar=double)
target_compile_features(hbme PUBLIC c_std_11)
set_target_properties(hbme PROPERTIES C_EXTENSIONS OFF)
if(HBME_MATH_LIB)
    target_link_libraries(hbme PRIVATE ${HBME_MATH_LIB})
endif()
hbme_apply_flags(hbme)

# I/O library (PNG, PGM, CSV, JSON/CSV writers, manifest I/O, SHA-256).
find_package(PNG REQUIRED)
set(HBME_LIBPNG_SECURITY_STATUS "unverified")
if(PNG_VERSION_STRING VERSION_GREATER_EQUAL "1.6.59")
    set(HBME_LIBPNG_SECURITY_STATUS "verified-upstream (${PNG_VERSION_STRING} >= 1.6.59, CVE-2026-46675 fixed)")
    message(STATUS "libpng security check: ${HBME_LIBPNG_SECURITY_STATUS}")
else()
    find_program(HBME_DPKG_QUERY dpkg-query)
    find_program(HBME_DPKG dpkg)
    set(HBME_DISTRO_VERIFIED OFF)
    if(HBME_DPKG_QUERY AND HBME_DPKG)
        execute_process(
            COMMAND ${HBME_DPKG_QUERY} -W -f=\${Version} libpng16-16t64
            OUTPUT_VARIABLE HBME_DPKG_LIBPNG_VER
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET
            RESULT_VARIABLE HBME_DPKG_QUERY_RC
        )
        if(HBME_DPKG_QUERY_RC EQUAL 0 AND HBME_DPKG_LIBPNG_VER)
            execute_process(
                COMMAND ${HBME_DPKG} --compare-versions "${HBME_DPKG_LIBPNG_VER}" ge "1.6.48-1+deb13u6"
                RESULT_VARIABLE HBME_DPKG_CMP_RC
            )
            if(HBME_DPKG_CMP_RC EQUAL 0)
                set(HBME_DISTRO_VERIFIED ON)
                set(HBME_LIBPNG_SECURITY_STATUS "patched-distro (${HBME_DPKG_LIBPNG_VER}, CVE-2026-46675 fixed)")
                message(STATUS "libpng security check: ${HBME_LIBPNG_SECURITY_STATUS}")
            endif()
        endif()
    endif()
    if(NOT HBME_DISTRO_VERIFIED)
        if(HBME_ALLOW_UNVERIFIED_LIBPNG)
            set(HBME_LIBPNG_SECURITY_STATUS "unverified (${PNG_VERSION_STRING}; override enabled)")
            message(WARNING "libpng ${PNG_VERSION_STRING} is below 1.6.59 and not a verified patched package (CVE-2026-46675).")
        else()
            message(FATAL_ERROR
                "libpng ${PNG_VERSION_STRING} is below 1.6.59 and could not be verified as patched for CVE-2026-46675. "
                "Upgrade libpng to >= 1.6.59 (or a verified patched distribution package), "
                "or pass -DHBME_ALLOW_UNVERIFIED_LIBPNG=ON to override for local development.")
        endif()
    endif()
endif()

add_library(hbme_io STATIC
    src/io/csv_reader.c
    src/io/csv_writer.c
    src/io/json_writer.c
    src/io/manifest_io.c
    src/io/pgm_reader.c
    src/io/png_reader.c
    src/io/sha256.c
    src/io/wav_writer.c
)
target_compile_definitions(hbme_io PRIVATE
    "HBME_LIBPNG_SECURITY_STATUS=\"${HBME_LIBPNG_SECURITY_STATUS}\""
)
target_include_directories(hbme_io
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_compile_features(hbme_io PUBLIC c_std_11)
set_target_properties(hbme_io PROPERTIES C_EXTENSIONS OFF)
target_link_libraries(hbme_io
    PUBLIC hbme
    PRIVATE PNG::PNG
)
if(HBME_MATH_LIB)
    target_link_libraries(hbme_io PRIVATE ${HBME_MATH_LIB})
endif()
hbme_apply_flags(hbme_io)

# CLI executable.
if(HBME_BUILD_CLI)
    add_executable(hbme-cli
        apps/hbme-cli/main.c
        src/cli/command_exp.c
        src/cli/command_fp.c
        src/cli/command_info.c
        src/cli/command_synth.c
        src/cli/command_vib.c
        src/cli/main.c
    )
    set_target_properties(hbme-cli PROPERTIES
        OUTPUT_NAME hbme
        C_EXTENSIONS OFF
    )
    target_include_directories(hbme-cli PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_compile_features(hbme-cli PRIVATE c_std_11)
    target_link_libraries(hbme-cli PRIVATE hbme_io hbme)
    if(HBME_MATH_LIB)
        target_link_libraries(hbme-cli PRIVATE ${HBME_MATH_LIB})
    endif()
    hbme_apply_flags(hbme-cli)
endif()

# Install rules.
install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(TARGETS hbme EXPORT HBMETargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
install(EXPORT HBMETargets
    NAMESPACE HBME::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/HBME
)
if(HBME_BUILD_CLI)
    install(TARGETS hbme-cli RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()

# Tests and example consumer program.
if(HBME_BUILD_TESTS)
    enable_testing()

    function(hbme_add_test name src)
        add_executable(${name} ${src})
        target_include_directories(${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
        target_compile_features(${name} PRIVATE c_std_11)
        set_target_properties(${name} PROPERTIES C_EXTENSIONS OFF)
        target_link_libraries(${name} PRIVATE hbme_io hbme)
        if(HBME_MATH_LIB)
            target_link_libraries(${name} PRIVATE ${HBME_MATH_LIB})
        endif()
        hbme_apply_flags(${name})
        add_test(NAME ${name} COMMAND ${name})
    endfunction()

    hbme_add_test(test_core tests/unit/test_core.c)
    hbme_add_test(test_fft tests/unit/test_fft.c)
    hbme_add_test(test_fingerprint tests/unit/test_fingerprint.c)
    hbme_add_test(test_vibration tests/unit/test_vibration.c)
    hbme_add_test(test_io_and_cli tests/integration/test_io_and_cli.c)
    hbme_add_test(test_regression tests/regression/test_regression.c)
    hbme_add_test(test_phase2_subsystems tests/unit/test_phase2_subsystems.c)
    hbme_add_test(test_synth tests/unit/test_synth.c)

    if(HBME_BUILD_CLI)
        target_compile_definitions(test_io_and_cli PRIVATE
            HBME_CLI_PATH="$<TARGET_FILE:hbme-cli>"
        )
        add_dependencies(test_io_and_cli hbme-cli)
    endif()

    add_executable(api_example examples/api_example.c)
    target_compile_features(api_example PRIVATE c_std_11)
    set_target_properties(api_example PROPERTIES C_EXTENSIONS OFF)
    target_link_libraries(api_example PRIVATE hbme)
    if(HBME_MATH_LIB)
        target_link_libraries(api_example PRIVATE ${HBME_MATH_LIB})
    endif()
    hbme_apply_flags(api_example)
    add_test(NAME api_example COMMAND api_example)
endif()
