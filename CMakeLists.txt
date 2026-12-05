cmake_minimum_required(VERSION 3.16)
project(Nova LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(Threads REQUIRED)

option(NOVA_BUILD_TESTS "Build GoogleTest unit tests" OFF)
option(NOVA_WERROR      "Treat compiler warnings as errors" OFF)
set(NOVA_SANITIZE "" CACHE STRING "Sanitizers, e.g. address,undefined (empty = off)")

# 收集 nova/ 下所有 .cpp，main.cpp 单独做可执行文件，其余进静态库
file(GLOB_RECURSE NOVA_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/nova/*.cpp")
list(REMOVE_ITEM NOVA_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/nova/main.cpp")

add_library(novacore STATIC ${NOVA_SOURCES})
target_include_directories(novacore PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(novacore PUBLIC _GNU_SOURCE)
target_link_libraries(novacore PUBLIC Threads::Threads)

# 严格告警（本项目要求零告警通过）
set(NOVA_WARNING_FLAGS -Wall -Wextra -Wpedantic)
if(NOVA_WERROR)
  list(APPEND NOVA_WARNING_FLAGS -Werror)
endif()
target_compile_options(novacore PRIVATE ${NOVA_WARNING_FLAGS})

# 可选 sanitizer：cmake -S . -B build-asan -DNOVA_SANITIZE=address,undefined
if(NOVA_SANITIZE)
  target_compile_options(novacore PUBLIC -fsanitize=${NOVA_SANITIZE} -fno-omit-frame-pointer)
  target_link_options(novacore PUBLIC -fsanitize=${NOVA_SANITIZE})
endif()

# 可选依赖 zlib：找到就启用 gzip，找不到自动降级（不压缩）
find_package(ZLIB QUIET)
if(ZLIB_FOUND)
  message(STATUS "nova: zlib found -> gzip ENABLED")
  target_compile_definitions(novacore PUBLIC NOVA_WITH_ZLIB)
  target_link_libraries(novacore PUBLIC ZLIB::ZLIB)
else()
  message(STATUS "nova: zlib NOT found -> gzip disabled (apt install zlib1g-dev)")
endif()

# 可选依赖 hiredis：找到就提供 Redis 缓存后端，找不到用进程内内存缓存
find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
  pkg_check_modules(HIREDIS QUIET hiredis)
  if(HIREDIS_FOUND)
    message(STATUS "nova: hiredis found -> Redis cache ENABLED")
    target_compile_definitions(novacore PUBLIC NOVA_WITH_REDIS)
    target_include_directories(novacore PRIVATE ${HIREDIS_INCLUDE_DIRS})
    target_link_libraries(novacore PUBLIC ${HIREDIS_LIBRARIES})
    target_link_directories(novacore PUBLIC ${HIREDIS_LIBRARY_DIRS})
  else()
    message(STATUS "nova: hiredis NOT found -> in-process memory cache")
  endif()
endif()

# 可选依赖 mysqlclient：找到就启用 MySQL 连接池，找不到用进程内内存用户表。
# 优先 pkg-config（能拿到完整链接参数），回退 find_path/find_library。
set(NOVA_MYSQL_ENABLED OFF)
find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
  pkg_check_modules(MYSQLCLIENT QUIET mysqlclient)
  if(MYSQLCLIENT_FOUND)
    set(NOVA_MYSQL_ENABLED ON)
    target_compile_definitions(novacore PUBLIC NOVA_WITH_MYSQL)
    target_include_directories(novacore PRIVATE ${MYSQLCLIENT_INCLUDE_DIRS})
    target_link_libraries(novacore PUBLIC ${MYSQLCLIENT_LIBRARIES})
    target_link_directories(novacore PUBLIC ${MYSQLCLIENT_LIBRARY_DIRS})
  endif()
endif()
if(NOT NOVA_MYSQL_ENABLED)
  find_path(MYSQLCLIENT_INCLUDE_DIR NAMES mysql.h PATH_SUFFIXES mysql)
  find_library(MYSQLCLIENT_LIBRARY NAMES mysqlclient)
  if(MYSQLCLIENT_INCLUDE_DIR AND MYSQLCLIENT_LIBRARY)
    set(NOVA_MYSQL_ENABLED ON)
    target_compile_definitions(novacore PUBLIC NOVA_WITH_MYSQL)
    target_include_directories(novacore PRIVATE ${MYSQLCLIENT_INCLUDE_DIR})
    target_link_libraries(novacore PUBLIC ${MYSQLCLIENT_LIBRARY})
  endif()
endif()
if(NOVA_MYSQL_ENABLED)
  message(STATUS "nova: mysqlclient found -> MySQL connection pool ENABLED")
else()
  message(STATUS "nova: mysqlclient NOT found -> in-memory user store (apt install libmysqlclient-dev)")
endif()

add_executable(nova_server nova/main.cpp)
target_link_libraries(nova_server PRIVATE novacore)
target_compile_options(nova_server PRIVATE ${NOVA_WARNING_FLAGS})

if(NOVA_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

include(GNUInstallDirs)
install(TARGETS nova_server RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
