# Nova · 基于 Reactor 模式的 C++17 HTTP/1.1 服务器

一个从零实现的 Linux 高并发 HTTP 服务器：**epoll ET + EPOLLONESHOT + 非阻塞 I/O + 线程池 + 完整 HTTP/1.1 语义 + 路由/中间件/JWT + 限流/缓存**，零必选外部依赖（仅 C++17 标准库 + pthread）。

> ⚠️ **定位说明（重要）**
> 本目录是**完整成品 / 参考实现**，用于对照学习「最终做出来是什么样」。
> 它不是你现在能讲清每一行、能写进简历的项目 —— 简历里请只写 `nova-reactor` 那份 W1/W2 单文件实现。
> 判断标准不变：**写进简历的每个词，都要能在白板上讲清它为什么存在**。

---

## 一、架构

```
                    ┌──────────────────────────────────────────┐
   client  ──TCP──▶ │ listenfd (nonblocking, ET)               │
                    └──────────────┬───────────────────────────┘
                                   │ accept4 收尽循环
                    ┌──────────────▼───────────────────────────┐
                    │ EventLoop (main thread)                  │
                    │   epoll_wait + timerfd + signalfd        │
                    │   只做事件分发，不解析、不写回            │
                    └──────────────┬───────────────────────────┘
                                   │ 每个就绪连接 = 一个任务
                    ┌──────────────▼───────────────────────────┐
                    │ ThreadPool (worker threads)              │
                    │   read → HttpParser(状态机) → Router       │
                    │   → Middleware 洋葱链 → HttpResponse      │
                    │   → 写回 output buffer                    │
                    └──────────────┬───────────────────────────┘
                                   │ rearm(EPOLLONESHOT)
                                   └──────▶ 回到 EventLoop
```

线程模型：主线程是 Reactor（只收事件），worker 是同步业务处理。同一连接用 `EPOLLONESHOT` 保证**任意时刻只有一个线程碰它**，写完后重新武装事件，避免多线程并发读写同一 fd 导致数据交错。连接状态用 `shared_ptr<Connection>` 管理，解决裸 fd 被 close 后复用造成的事件误删。

## 二、已实现功能

| 层 | 功能 |
|---|---|
| 网络 | 非阻塞 socket、`accept4` 收尽循环、`SO_REUSEADDR`/`SO_REUSEPORT`、`TCP_NODELAY`、epoll ET、`EPOLLONESHOT`、`EPOLLRDHUP` |
| 事件 | `EventLoop`：epoll + `timerfd` 周期定时器 + `signalfd` 优雅退出（不用信号处理器、不用 self-pipe） |
| 并发 | 固定大小线程池（`std::queue` + `mutex` + `condition_variable`）、每连接输入/输出缓冲区、非阻塞 `send` 部分写处理 |
| HTTP | 状态机解析（请求行 / 首部 / body）、keep-alive、`Transfer-Encoding: chunked`、`Range` → 206、`ETag`/`If-None-Match` → 304、gzip（可选 zlib）、MIME、静态文件 |
| 框架 | `Router`（含 `:id` 路径参数）、中间件洋葱链（recovery / logger / CORS / 限流 / 压缩）、`Context` 统一封装请求响应 |
| 业务 | 自研 JWT（HS256，不依赖 OpenSSL）、注册/登录/用户 CRUD、KV 缓存接口、健康检查、运行指标 |
| 存储 | `UserStore` 抽象层：进程内内存表（默认）/ MySQL 连接池（可选），业务代码不感知后端 |
| 治理 | 令牌桶按 IP 限流（429）、TTL 缓存（可选 Redis 后端）、连接空闲超时、最大 body 限制 |
| 工程 | CMake + 严格告警 + Werror 选项、GoogleTest/CTest、ASan/UBSan、Docker 多阶段构建、docker-compose、GitHub Actions CI、端到端冒烟脚本 |

## 三、构建与运行

**环境**：Linux（依赖 epoll / timerfd / signalfd）、g++ ≥ 8（C++17）、cmake ≥ 3.16。Windows 请用 WSL Ubuntu，不能直接编译。

最简（零外部依赖，不需要 cmake）：

```bash
make                 # 生成 ./nova_server
./nova_server -p 8080 -r ./www
```

CMake（启用可选依赖与单测）：

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DNOVA_BUILD_TESTS=ON
cmake --build build -j"$(nproc)"
ctest --test-dir build --output-on-failure
./scripts/smoke_test.sh ./build/nova_server 18080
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

命令行参数（`./nova_server --help`）：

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

### 3.1 头文件路径约定（相对当前文件，一眼看出层级）

所有内部头文件都按**相对于当前文件的位置**书写，不依赖任何 `-I` 参数：

| 关系 | 写法 | 真实例子 |
|---|---|---|
| 同目录 | `"cache.h"` | `nova/web/cache.cpp` → `#include "cache.h"` |
| 上一级再进别的目录 | `"../common/logger.h"` | `nova/web/cache.cpp` → `#include "../common/logger.h"` |
| 我下层的子目录 | `"web/server.h"` | `nova/main.cpp` → `#include "web/server.h"` |
| 测试在 `tests/`，源码在 `nova/` | `"../nova/web/jwt.h"` | `tests/test_web.cpp` → `#include "../nova/web/jwt.h"` |

`#include "..."` 的第一查找基准就是**当前文件所在目录**，所以上面每种写法都能就地命中，不需要 `-I.`、也不要求在工程根执行。全工程共 **70 处 include（25 个文件）** 已按此规则重写。

```bash
# 任意一个文件直接编译即可，不挑 cwd、不用额外参数（Linux 下）
g++ -std=c++17 -c nova/web/cache.cpp -o /tmp/cache.o
# 整个工程
g++ -std=c++17 -pthread -D_GNU_SOURCE nova/*.cpp nova/*/*.cpp -o nova_server
```

`Makefile` 与 `compile_flags.txt` 已去掉 `-I.`；`CMakeLists.txt` 的 `target_include_directories` 保留（供 `compile_commands.json` 与外部调用方使用），但源码编译**不再依赖它**。

代价说清楚：文件若挪到别的目录，include 要跟着改。换来的是路径本身表达了目录关系、且每个文件可独立编译 —— 对需要逐文件读、逐文件验证的学习型工程，这个取舍是值的。

### 3.2 数据库（MySQL 连接池，可选）

TinyWebServer 原版用 MySQL 连接池做注册登录。本工程用**同一套抽象层**实现，业务代码不感知后端：

```
UserApi → UserStore（接口）→ MemoryUserStore / MysqlUserStore
                              └→ MysqlPool（固定 N 条长连接 + 空闲队列）
```

**装依赖并初始化（Linux / WSL Ubuntu，一次）**：

```bash
sudo apt install mysql-server libmysqlclient-dev
sudo service mysql start
sudo mysql < deploy/schema.sql          # 建库 nova + 建表 users
sudo mysql -e "CREATE USER 'nova'@'localhost' IDENTIFIED BY '换成你自己的密码';"
sudo mysql -e "GRANT ALL ON nova.* TO 'nova'@'localhost';"
export NOVA_DB_PASS='换成你自己的密码'   # 密码不写死在代码里
```

**重新编译并运行**：

```bash
make clean && make        # 探测到 mysqlclient 会打印 "MySQL connection pool ENABLED"
./nova_server -p 8080 -r ./www
curl -s http://127.0.0.1:8080/api/v1/stats   # 看 "db":"mysql"
```

**验证数据真的落盘**：

```bash
curl -s -X POST http://127.0.0.1:8080/api/v1/auth/register \
  -H 'Content-Type: application/json' \
  -d '{"name":"dbtest","email":"dbtest@example.com","password":"secret123"}'
mysql -u nova -p nova -e "SELECT id,name,email,created_at FROM users;"
# 重启服务后再查一次，数据还在
```

**自动降级（关键）**：没装 `libmysqlclient-dev`、MySQL 没启动、账号密码不对、或显式 `--no-db` —— 都会打印一行日志并回退到 `MemoryUserStore`，服务照常启动，只是 `stats` 里 `"db":"memory"`。所以 `make` 在任何环境都能跑通，连不上数据库不会让服务起不来。

**实现要点 / 面试怎么讲**：

- `MysqlPool`：启动时一次建好 N 条长连接放空闲队列，`acquire()` 阻塞取、`release()` 归还。与线程池同为生产者消费者结构，避免每个请求都做三次握手 + 认证
- `MysqlConn`：RAII 守卫，出作用域自动归还连接，异常路径不会泄漏
- **防注入**：所有来自 HTTP 的字符串进 SQL 前过 `mysql_real_escape_string`（`q()`），id 一律先转整数；生产更推荐 prepared statement
- `uk_email` 唯一键兜底并发注册，MySQL 错误码 1062 映射为 409，不只靠应用层先查一次
- `stats` 暴露 `db` 字段，属于可观测性：一眼知道当前跑的是哪个后端

> Docker 镜像未内置 MySQL 服务，容器里默认走 `memory`；CI 安装了 `libmysqlclient-dev`，会让 MySQL 路径参与编译验证（但没起数据库，冒烟仍走降级路径）。

## 四、API 一览

| 方法 | 路径 | 说明 |
|---|---|---|
| GET | `/api/v1/health` | 健康检查 |
| GET | `/api/v1/stats` | uptime / 总请求数 / 活跃连接 / 缓存后端 / gzip |
| POST | `/api/v1/auth/register` | 注册（重复 → 409） |
| POST | `/api/v1/auth/login` | 登录，返回 JWT |
| GET | `/api/v1/users/me` | 当前用户（需 `Authorization: Bearer <token>`，无 token → 401） |
| GET | `/api/v1/users` | 用户列表（需鉴权） |
| GET / PUT / DELETE | `/api/v1/users/:id` | 用户详情 / 更新 / 删除（需鉴权） |
| GET/PUT/DELETE | `/api/v1/kv/:key` | KV 缓存读写，`?ttl=` 指定过期秒数 |
| GET | `/` | 静态首页 `www/index.html` |

冒烟脚本 `scripts/smoke_test.sh` 覆盖 13 项：health、注册、409、登录取 token、401、鉴权、keep-alive、ETag→304、Range→206、chunked 请求体、404、stats，外加打印当前用户存储后端（`db` 字段）。

## 五、设计取舍

- **ET + EPOLLONESHOT 而非 LT**：边缘触发减少重复唤醒；ONESHOT 保证同一连接同一时刻只被一个 worker 处理，比「按 fd 分片写锁」更彻底。代价是每次处理完必须显式 `rearm()`，漏了连接就再也不就绪。
- **timerfd / signalfd 而非 SIGALRM + self-pipe**：把定时和信号都变成普通 fd 的可读事件，统一进 epoll，不写信号处理函数，避开异步信号安全那堆坑。
- **固定大小线程池**：线程上限是 CPU 核数量级，空闲线程阻塞在条件变量上不耗 CPU；动态缩容要维护 dying 额度与唤醒匹配，bug 面大于收益（参考 muduo 的固定池做法）。
- **自研 JWT / JSON，不依赖 OpenSSL / nlohmann**：减少外部依赖，便于讲清实现；生产环境应换成成熟库。
- **可选依赖编译期降级**：zlib 没装就自动不压缩，hiredis 没装就用进程内内存缓存，mysqlclient 没装（或连不上）就用进程内内存用户表，业务代码一行不改。
- **存储层做成接口 + 可选 MySQL 连接池**：`UserStore` 抽象让 `UserApi` 完全不感知后端；MySQL 是可选依赖，没装、连不上或显式 `--no-db` 都自动降级到内存表。这样既能讲连接池 / RAII / 唯一键兜底，又不给构建引入硬依赖 —— 比「没 MySQL 就编不过」更适合学习型工程。

## 六、已知限制

- 仅 Linux；无 Windows / macOS 支持
- 未实现 HTTPS/TLS、HTTP/2、WebSocket
- JWT 密钥默认值为开发占位值，生产必须显式指定 `--jwt-secret`
- 未启用 MySQL 时用户数据存内存，进程重启即丢失；MySQL 路径下 `created_at` 用 VARCHAR 存格式化字符串，未用 DATETIME
- 连接池不做断线重连（`mysql_ping`）；MySQL 重启后需重启服务，生产应加探活与重连
- 密码哈希仍是 `sha256(salt+password)` 演示级，生产必须换 bcrypt / argon2
- MySQL 的 `utf8mb4_unicode_ci` 对邮箱大小写不敏感，内存表则敏感，两种后端在边界上略有差异
- 未做优雅关闭时正在处理请求的完整排空
- 压测数据未采集，README 不写 QPS 数字 —— 跑过再填

## 七、目录结构

```
nova-complete/
├── CMakeLists.txt          自包含构建（不依赖任何外部项目的自定义函数）
├── Makefile                零依赖一键 make
├── README.md               本文件
├── FILE-MAP.md             逐文件职责 + 对应 8 周计划的哪一周
├── .gitignore
├── nova/                   全部源码（内部 include 按相对当前文件的层级书写）
│   ├── main.cpp            启动入口
│   ├── common/             json / logger / util / gzip
│   ├── net/                event_loop / thread_pool / buffer
│   ├── http/               http_request / http_response / static_files
│   ├── web/                server / router / context / middlewares / jwt / cache / token_bucket
│   ├── api/                user_api
│   └── db/                 user_store（抽象 + 内存）/ mysql_pool / mysql_user_store
├── www/index.html          静态首页
├── tests/                  3 个 GoogleTest 用例 + CTest
├── deploy/                 Dockerfile + docker-compose.yml + schema.sql（建库建表）
├── scripts/smoke_test.sh   端到端冒烟
└── .github/workflows/ci.yml  CI：构建 / 单测 / ASan / Docker
```

## 八、验证状态（如实说明）

- 源码来自原 `nova/` 完整实现：29 个 `.h/.cpp` 共 4402 行 + `www/index.html`。现有 34 个 `.h/.cpp`（20 `.h` + 14 `.cpp`）。搬到本目录后有三类改动：① 修掉 1 个真实编译错误 —— `nova/http/static_files.cpp:189` 的 `stat_path(gz_path, gz)` 少了取地址符，已改为 `stat_path(gz_path, &gz)`；② 70 处内部 `#include` 由「工程根绝对路径」改为「相对当前文件的层级路径」，消除对 `-I.` 的依赖；③ 新增 `nova/db/`（2 `.h` + 3 `.cpp`），把用户表抽成 `UserStore` 接口并加入可选 MySQL 连接池，`UserApi` 的 HTTP 语义与状态码保持不变。
- 构建层与文档全部重写为自包含：`CMakeLists.txt` / `Makefile` / `tests/CMakeLists.txt` / `deploy/` / `scripts/` / `.github/workflows/ci.yml` 不再引用旧项目的 `TWS_*` 选项和自定义 CMake 函数。
- 已在 Windows 上用 MinGW g++ 15.2 + Linux 头桩完成验证：
  - **14/14** 个 `.cpp`（含新增 db 层 3 个）通过 `-std=c++17 -Wall -Wextra -Wpedantic` 的 `-fsyntax-only`，零告警
  - **20/20** 个 `.h` 通过「单独 include」自包含检查，零告警
  - **14/14** 个 `.cpp` 成功编译为目标文件（`-c`，启用 `NOVA_WITH_MYSQL` 路径）
  - 启用 MySQL 池的路径另用 MySQL C API 头桩做了同样的 14/14 `.cpp` 语法检查，零告警
  - 链接检查：无重复定义的强符号、无未实现的 `nova::` 符号
  - **3/3** 个 `tests/*.cpp` 用最小 GTest 桩通过 `-fsyntax-only`，测试里调用的 API 与头文件一致
  - 内部 include 全部改为相对当前文件的路径（70 处 / 25 个文件），并在**完全不带 `-I.`** 的条件下复验：11/11 `.cpp`、18/18 `.h`、3/3 测试文件单独编译通过，`nova/` 前缀零残留（结论见 3.1）
- 复核后修正的两处文档/构建问题：`README` 用户接口表原先写了代码里并未注册的 `POST /api/v1/users`；`deploy/Dockerfile` 运行阶段把 zlib 包名误写成不存在的 `libzlib1g`、hiredis 用了会随系统版本变化的 soname 包名。
- **未完成**：真实 Linux 上的链接与运行、单测、冒烟、ASan、Docker，**以及真实 MySQL 连接 / 注册落盘 / 重启后持久化**（本机没有 MySQL 服务，MySQL 路径只做了头桩语法与目标文件级验证）。请在 WSL Ubuntu 里按 3.2 装好依赖后执行 `make` + `./scripts/smoke_test.sh` 并查一次 `users` 表；CI 里配了完整流程（构建 → 单测 → 冒烟 → ASan → Docker）。
- 头桩仅用于 Windows 语法检查，放在临时目录，**不在本工程内**；本工程在 Linux 上编译时用的是系统真实头文件。
