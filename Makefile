# Makefile - 零外部依赖构建（不需要 cmake，Linux 下直接 make）
#
#   make              编译 -> ./nova_server
#   make run          编译并以 8080 端口运行
#   make clean        清理
#   make cmake        改用 CMake 构建（支持 zlib / hiredis / 单测）
#
# 说明：源码里的内部头文件都按「相对当前文件」的路径书写
#      （同目录 "x.h"、上级 "../common/x.h"），因此不需要任何 -I 参数，
#      单独 g++ -c 某个 .cpp 也能编译通过。
#      zlib / hiredis 是可选依赖，本 Makefile 走零依赖路径，自动降级。

CXX      ?= g++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wpedantic -pthread -D_GNU_SOURCE
TARGET   := nova_server

# 可选 MySQL：检测到开发库就启用连接池，否则源码自动降级为内存用户表。
# 两种方式都试一遍（不同发行版提供的入口不一样）。
MYSQL_CONFIG := $(shell command -v mysql_config 2>/dev/null)
ifneq ($(MYSQL_CONFIG),)
MYSQL_CFLAGS := $(shell $(MYSQL_CONFIG) --cflags 2>/dev/null)
MYSQL_LIBS   := $(shell $(MYSQL_CONFIG) --libs 2>/dev/null)
else
MYSQL_CFLAGS := $(shell pkg-config --cflags mysqlclient 2>/dev/null)
MYSQL_LIBS   := $(shell pkg-config --libs mysqlclient 2>/dev/null)
endif
ifneq ($(strip $(MYSQL_LIBS)),)
CPPFLAGS += -DNOVA_WITH_MYSQL $(MYSQL_CFLAGS)
LDLIBS   += $(MYSQL_LIBS)
$(info nova: mysqlclient found -> MySQL connection pool ENABLED)
else
$(info nova: mysqlclient NOT found -> in-memory user store (apt install libmysqlclient-dev))
endif

SRCS := $(wildcard nova/*.cpp nova/*/*.cpp)
OBJS := $(SRCS:.cpp=.o)

.PHONY: all run clean cmake

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CXX) $(CXXFLAGS) $(OBJS) -o $(TARGET) $(LDLIBS)

%.o: %.cpp
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

run: $(TARGET)
	./$(TARGET) -p 8080 -r ./www

cmake:
	cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
	cmake --build build -j$$(nproc)

clean:
	rm -f $(OBJS) $(TARGET)
	rm -rf build
