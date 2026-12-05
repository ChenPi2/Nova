# deploy/Dockerfile - 多阶段构建（构建阶段装 zlib/hiredis，运行阶段只带运行时库）
FROM ubuntu:22.04 AS builder

RUN apt-get update && apt-get install -y --no-install-recommends \
        build-essential cmake ca-certificates git pkg-config \
        zlib1g-dev libhiredis-dev \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /src
COPY . .

RUN cmake -S . -B build \
        -DCMAKE_BUILD_TYPE=Release \
        -DNOVA_WERROR=ON \
    && cmake --build build -j"$(nproc)"

# ---------------------------------------------------------------------------
FROM ubuntu:22.04

# 注意：Ubuntu/Debian 的 zlib 运行时包名是 zlib1g（不存在 libzlib1g）。
# hiredis 运行时的 soname 包名在不同 Ubuntu 版本上会变（0.14 / 1.1.0 ...），
# 猜名字容易让 apt 直接失败；这里复用构建阶段已验证存在的 libhiredis-dev，最稳。
RUN apt-get update && apt-get install -y --no-install-recommends \
        zlib1g libhiredis-dev curl ca-certificates \
    && rm -rf /var/lib/apt/lists/* \
    && useradd -r -u 10001 nova

WORKDIR /app
COPY --from=builder /src/build/nova_server /app/nova_server
COPY --from=builder /src/www /app/www
RUN chown -R nova:nova /app

USER nova
EXPOSE 8080

HEALTHCHECK --interval=10s --timeout=3s --start-period=3s \
    CMD curl -fsS http://127.0.0.1:8080/api/v1/health || exit 1

ENTRYPOINT ["/app/nova_server"]
CMD ["-p", "8080", "-r", "/app/www", "--jwt-secret", "docker-dev-secret-change-me"]
