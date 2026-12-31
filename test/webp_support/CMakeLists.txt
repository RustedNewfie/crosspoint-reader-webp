set(LIBWEBP_DIR ${REPO_ROOT}/lib/libwebp)
file(GLOB LIBWEBP_SOURCES
  ${LIBWEBP_DIR}/src/dec/*.c
  ${LIBWEBP_DIR}/src/dsp/*.c
  ${LIBWEBP_DIR}/src/utils/*.c
  ${LIBWEBP_DIR}/src/demux/*.c)
add_library(libwebp_host STATIC ${LIBWEBP_SOURCES})
# HAVE_CONFIG_H with the empty stub config.h keeps every SIMD path off on
# x86/ARM hosts, matching the scalar-only firmware build.
target_compile_definitions(libwebp_host PRIVATE HAVE_CONFIG_H)
target_include_directories(libwebp_host PUBLIC ${LIBWEBP_DIR}/src PRIVATE ${LIBWEBP_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/stub)

add_executable(WebpSupportTest WebpSupportTest.cpp ${REPO_ROOT}/lib/WebpSupport/WebpSupport.cpp)
# The firmware gate compiles WebP out without PSRAM; host tests opt in.
target_compile_definitions(WebpSupportTest PRIVATE BOARD_HAS_PSRAM)
target_include_directories(WebpSupportTest PRIVATE ${REPO_ROOT}/lib/WebpSupport)
target_link_libraries(WebpSupportTest PRIVATE crosspoint_test_common GTest::gtest_main libwebp_host)
gtest_discover_tests(WebpSupportTest)
