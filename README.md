# Nova

Linux 下的 C++17 HTTP/1.1 服务器。主线程用 epoll ET + EPOLLONESHOT 做事件分发，业务交给固定大小的线程池；HTTP 解析、路由、中间件、限流、缓存、静态文件和用户存储都在 `nova/` 里。

只依赖 C++17 标准库和 pthread。zlib、hiredis、mysqlclient 为可选依赖：缺失或连不上时自动降级（不压缩 / 内存缓存 / 内存用户表），构建和运行都不受影响。

## 编译与运行

需要 Linux（epoll / timerfd / signalfd）、g++ >= 8、cmake >= 3.16。Windows 请用 WSL。

```bash
make
./nova_server -p 8080 -r ./www
```

不需要 cmake 也能编。启用单测与可选依赖：

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DNOVA_BUILD_TESTS=ON
cmake --build build -j"$(nproc)"
ctest --test-dir build --output-on-failure
bash ./scripts/smoke_test.sh ./build/nova_server 18080
```

Sanitizer：

```bash
cmake -S . -B build-asan -DNOVA_BUILD_TESTS=ON -DNOVA_SANITIZE=address,undefined
cmake --build build-asan -j"$(nproc)"
ctest --test-dir build-asan --output-on-failure
```

Docker：

```bash
docker build -f deploy/Dockerfile -t nova-server .
docker run --rm -p 8080:8080 nova-server
# 或 docker compose -f deploy/docker-compose.yml up --build
```

CI 在 Ubuntu 22.04 上执行 Werror 构建、单测、端到端冒烟、ASan/UBSan 和 Docker 健康检查。

## 命令行参数

```
-p/--port <n>          监听端口（默认 8080）      -b/--bind <ip>      绑定地址
-t/--threads <n>       工作线程数（默认 CPU 核数） -r/--root <dir>     静态文件根目录
--jwt-secret <s>       JWT 签名密钥                --jwt-ttl <n>       有效期秒数
--rate <n>             每 IP 每秒令牌数             --burst <n>         突发上限
--redis <host:port>    Redis 缓存后端               --no-cors           关闭 CORS
--no-ratelimit         关闭限流                     --log <level>       日志级别
--db-host <ip>         MySQL 地址（默认 127.0.0.1）  --db-port <n>       MySQL 端口（默认 3306）
--db-user <s>          MySQL 用户名（默认 nova）      --db-name <s>       库名（默认 nova）
--db-pass <s>         密码（优先读 NOVA_DB_PASS）     --db-pool <n>       连接池大小（默认 4）
--no-db               强制使用内存用户表，不连 MySQL
```

## 功能

| 层 | 内容 |
|---|---|
| 网络 | 非阻塞 socket、`accept4` 收尽循环、`SO_REUSEADDR` / `SO_REUSEPORT`、`TCP_NODELAY`、epoll ET、`EPOLLONESHOT`、`EPOLLRDHUP` |
| 事件 | epoll + `timerfd` 定时器 + `signalfd` 处理 SIGINT/SIGTERM |
| 并发 | 固定大小线程池、每连接输入/输出缓冲区、非阻塞 `send` 部分写处理 |
| HTTP | 状态机解析请求行/首部/body、keep-alive、chunked 请求体、`Range` -> 206、`ETag`/`If-None-Match` -> 304、gzip、MIME、静态文件、路径穿越防护 |
| 框架 | `Router`（`:id` 路径参数）、中间件链（recovery / logger / CORS / 限流 / 压缩）、`Context` |
| 业务 | HS256 JWT、注册/登录/用户 CRUD、KV 缓存、健康检查、运行指标 |
| 存储 | `UserStore` 接口：内存表（默认）/ MySQL 连接池（可选）；`Cache` 接口：内存 TTL 缓存 / Redis（可选） |
| 治理 | 令牌桶按 IP 限流、连接空闲超时、请求体大小限制 |
| 工程 | CMake / Makefile、CTest、ASan/UBSan、Docker 多阶段构建、GitHub Actions、端到端冒烟脚本 |

## API

| 方法 | 路径 | 说明 |
|---|---|---|
| GET | `/api/v1/health` | 健康检查 |
| GET | `/api/v1/stats` | uptime / 总请求数 / 活跃连接 / 存储与缓存后端 |
| POST | `/api/v1/auth/register` | 注册，重复邮箱返回 409 |
| POST | `/api/v1/auth/login` | 登录，返回 JWT |
| GET | `/api/v1/users/me` | 当前用户，需 `Authorization: Bearer <token>` |
| GET | `/api/v1/users` | 用户列表，需鉴权 |
| GET / PUT / DELETE | `/api/v1/users/:id` | 用户详情 / 更新 / 删除，需鉴权 |
| GET / PUT / DELETE | `/api/v1/kv/:key` | KV 缓存，`?ttl=` 指定过期秒数 |
| GET | `/` | 静态首页 `www/index.html` |

`scripts/smoke_test.sh` 覆盖 health、注册、409、登录取 token、401、鉴权、keep-alive、304、206、chunked、404、stats 共 13 项检查。

## MySQL（可选）

```bash
sudo apt install mysql-server libmysqlclient-dev
sudo service mysql start
sudo mysql < deploy/schema.sql
sudo mysql -e "CREATE USER 'nova'@'localhost' IDENTIFIED BY '<password>';"
sudo mysql -e "GRANT ALL ON nova.* TO 'nova'@'localhost';"
export NOVA_DB_PASS='<password>'

make clean && make
./nova_server -p 8080 -r ./www
curl -s http://127.0.0.1:8080/api/v1/stats   # "db":"mysql"
```

未安装 mysqlclient、MySQL 未启动、认证失败或指定 `--no-db` 时，服务会打印日志并回退到内存用户表，`stats` 中显示 `"db":"memory"`。Docker 镜像不含 MySQL，容器内默认走内存表。

## 目录

```
nova/
├── main.cpp            启动入口与路由注册
├── common/             json / logger / util / gzip
├── net/                event_loop / thread_pool / buffer
├── http/               http_request / http_response / static_files
├── web/                server / router / context / middlewares / jwt / cache / token_bucket
├── api/                user_api
└── db/                 user_store / mysql_pool / mysql_user_store
www/                   静态首页
tests/                 单测
deploy/                Dockerfile / docker-compose.yml / schema.sql
scripts/               smoke_test.sh
.github/workflows/     CI
```

内部头文件按相对当前文件的路径书写，不需要额外的 `-I` 参数。

## 已知限制

- 仅支持 Linux（epoll / timerfd / signalfd）
- 未实现 HTTPS/TLS、HTTP/2、WebSocket
- JWT 密钥有开发用默认值，部署时应通过 `--jwt-secret` 显式指定
- 未启用 MySQL 时用户数据存于内存，进程重启后丢失；MySQL 路径下 `created_at` 存格式化字符串而非 DATETIME
- 连接池不做断线重连，MySQL 重启后需重启服务
- 密码哈希为 `sha256(salt + password)`，部署前应换成 bcrypt / argon2
- MySQL 的 `utf8mb4_unicode_ci` 对邮箱大小写不敏感，内存表敏感，两种后端在边界上略有差异
- 关闭时未排空正在处理的请求
