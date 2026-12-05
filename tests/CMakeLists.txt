# tests/CMakeLists.txt - GoogleTest 单元测试（自包含）
# 系统装了 GTest 就直接用；否则首次配置联网拉取 googletest v1.14.0。
# 由顶层 CMakeLists 在 -DNOVA_BUILD_TESTS=ON 时引入。

find_package(GTest QUIET)
if(NOT GTest_FOUND)
  include(FetchContent)
  FetchContent_Declare(googletest
      GIT_REPOSITORY https://github.com/google/googletest.git
      GIT_TAG        v1.14.0)
  set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
  set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
  FetchContent_MakeAvailable(googletest)
endif()

file(GLOB NOVA_TEST_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")

add_executable(nova_tests ${NOVA_TEST_SOURCES})
target_link_libraries(nova_tests PRIVATE novacore GTest::gtest_main)
target_compile_options(nova_tests PRIVATE -Wall -Wextra -Wpedantic)

include(GoogleTest)
gtest_discover_tests(nova_tests)
