# FILE-MAP · 每个文件是干什么的

> 用法：**不要通读**。按 8 周计划做到哪一周，才打开那一周对应的文件；卡住了查完就关。
> 这份表解决的是「看不懂每个文件是做什么的」，不是让你按顺序读一遍。

## 一、先看这张总表

| 目录 | 一句话职责 | 对应计划 |
|---|---|---|
| `nova/net/` | 网络和并发地基：epoll 事件循环、线程池、读写缓冲区 | W1 / W2 |
| `nova/http/` | 把字节流变成 HTTP 请求、把请求变成响应、读静态文件 | W3 / W4 |
| `nova/web/` | 框架层：路由、中间件、上下文、JWT、限流、缓存、服务器主体 | W5 / W6 |
| `nova/common/` | 通用工具：JSON、日志、字符串/时间工具、gzip | 随时查，不用系统学 |
| `nova/api/` | 用上面的框架写的一个业务示例（注册/登录/用户 CRUD/KV） | W5 之后看 |
| `nova/main.cpp` | 组装所有部件并启动 | 最后看 |
| `www/` | 静态首页 | 只是个测试文件 |
| `tests/ deploy/ scripts/ .github/` | 工程化配套 | W7 / W8 |

## 二、逐文件清单（34 个源码文件：20 个 .h + 14 个 .cpp）

### net/ — W1 / W2 的地基

| 文件 | 行数 | 干什么 | 什么时候看 |
|---|---:|---|---|
| `net/event_loop.h` | 61 | `EventLoop` 类声明：epoll + timerfd + signalfd，回调注册接口 | W1 先看 |
| `net/event_loop.cpp` | 156 | epoll_wait 循环、定时器、信号处理、add/mod/del_fd 实现 | W1 |
| `net/thread_pool.h` | 91 | 固定大小线程池（header-only）：任务队列 + 条件变量 | **W2 核心** |
| `net/buffer.h` | 88 | 读/写缓冲区，解决非阻塞 send 部分写和粘包 | W3 |

### http/ — W3 / W4

| 文件 | 行数 | 干什么 | 什么时候看 |
|---|---:|---|---|
| `http/http_request.h` | 101 | `HttpRequest` 结构 + 解析状态机声明 | W3 |
| `http/http_request.cpp` | 344 | 请求行/首部/chunked body 的状态机解析 | W3 |
| `http/http_response.h` | 40 | `HttpResponse` 结构（状态码、首部、body） | W3 |
| `http/http_response.cpp` | 157 | 序列化响应报文、常见状态码、Content-Type 推断 | W3 |
| `http/static_files.h` | 35 | 静态文件处理器声明 | W3 |
| `http/static_files.cpp` | 269 | 读文件、Range 206、ETag 304、MIME、路径穿越防护 | **W4 核心** |

### web/ — W5 / W6，也是最难的一层

| 文件 | 行数 | 干什么 | 什么时候看 |
|---|---:|---|---|
| `web/context.h` | 114 | `Context`：把 request/response/参数/中间件链打包成一个对象 | W5 先看这个 |
| `web/router.h` | 64 | 路由表声明，支持 `/users/:id` 路径参数 + 每路由中间件 | W5 |
| `web/router.cpp` | 103 | 路由匹配与分发 | W5 |
| `web/middlewares.h` | 34 | 内置中间件声明 | W5 |
| `web/middlewares.cpp` | 147 | recovery / logger / CORS / 限流 / gzip 五个中间件实现 | W5 |
| `web/jwt.h` | 41 | JWT 接口 | W5 |
| `web/jwt.cpp` | 99 | 自研 HS256 签名与校验（不依赖 OpenSSL） | W5 |
| `web/token_bucket.h` | 96 | 令牌桶限流（header-only），按 IP 计数 | W6 |
| `web/cache.h` | 31 | 缓存抽象接口（内存 / Redis 两种实现共用） | W6 |
| `web/cache.cpp` | 225 | 内存 TTL 缓存 + 可选 Redis 后端 | W6 |
| `web/server.h` | 116 | `Server` 主体声明 + `ServerConfig` 全部可调参数 | W7 通读架构时看 |
| `web/server.cpp` | 375 | 连接生命周期、事件分发、读写、rearm、超时清理 | **全项目最难，最后看** |

### common/ — 工具箱（按需查，不要系统学）

| 文件 | 行数 | 干什么 |
|---|---:|---|
| `common/json.h` | 362 | 极简 JSON 解析/序列化（header-only），给 API 返回 JSON 用 |
| `common/logger.h` | 89 | 线程安全日志（header-only），带级别 |
| `common/util.h` | 531 | 字符串、时间、URL 编码、base64、文件等基础工具 |
| `common/gzip.h` | 71 | gzip 压缩（有 zlib 才启用，否则自动降级） |

### api/ + 入口

| 文件 | 行数 | 干什么 | 什么时候看 |
|---|---:|---|---|
| `api/user_api.h` | 70 | RESTful 用户接口声明 | W5 之后 |
| `api/user_api.cpp` | 316 | 注册/登录/用户 CRUD/KV 接口的完整实现示例 | W5 之后 |
| `main.cpp` | 176 | 解析命令行参数、组装 Server、注册路由、启动 | 最后看 |

### db/ — 用户存储（可选 MySQL，不在 8 周主线内）

| 文件 | 干什么 | 什么时候看 |
|---|---|---|
| `db/user_store.h` | `UserRecord` / `DbConfig` / `UserStore` 抽象接口 / 工厂声明 | 想理解「业务不感知存储」时 |
| `db/user_store.cpp` | `MemoryUserStore`（原 std::map 逻辑搬过来）+ `create_user_store()` 自动降级工厂 | 先看这个，最简单 |
| `db/mysql_pool.h` | `MysqlPool`（空闲队列 + mutex + condvar）、`MysqlConn` RAII 守卫、SQL 辅助声明 | 讲连接池时 |
| `db/mysql_pool.cpp` | 建连、acquire/release、`sql_escape` / `sql_exec` / `sql_select` | 讲连接池时 |
| `db/mysql_user_store.cpp` | 6 个 CRUD 的 SQL 实现，1062 唯一键冲突 → 409 | 讲防注入 / 并发注册时 |

### 工程化配套（W7 / W8）

| 文件 | 干什么 |
|---|---|
| `CMakeLists.txt` | 自包含构建：收集源码 → `novacore` 静态库 → `nova_server` 可执行文件；可选 zlib/hiredis/单测/sanitizer |
| `Makefile` | 不装 cmake 也能 `make` 一键编译 |
| `tests/test_util.cpp` | 工具函数单测 |
| `tests/test_http_parser.cpp` | HTTP 解析边界用例单测 |
| `tests/test_web.cpp` | 路由 / JWT / 限流单测 |
| `deploy/Dockerfile` | 多阶段构建，运行镜像只带运行时库 + 非 root 用户 |
| `deploy/docker-compose.yml` | 一键起 server + redis |
| `deploy/schema.sql` | MySQL 建库建表脚本（含唯一键 `uk_email`） |
| `scripts/smoke_test.sh` | 13 项端到端 curl 冒烟（含打印 db 后端） |
| `.github/workflows/ci.yml` | CI：Werror 构建 → 单测 → 冒烟 → ASan/UBSan → Docker 健康检查 |

## 三、请求流水线（一次 GET 经过哪些文件）

```
event_loop.cpp  epoll_wait 拿到就绪 fd
      ↓ 回调
server.cpp      on_io_event → dispatch → 投递任务到 thread_pool.h
      ↓ worker 线程
server.cpp      handle_readable 读进 buffer.h
      ↓
http_request.cpp  状态机解析出 HttpRequest
      ↓
server.cpp      process_buffer → Router 匹配
      ↓
router.cpp      找到 handler（user_api.cpp 里注册的）
      ↓
middlewares.cpp 洋葱链：recovery → logger → CORS → 限流 → 压缩 → handler
      ↓
http_response.cpp  构造响应 / static_files.cpp 读文件
      ↓
server.cpp      append_response 写入输出缓冲区 → flush_output
      ↓
event_loop.cpp  rearm(EPOLLONESHOT)，等待下一个事件
```

## 四、三圈阅读法（防止迷糊）

1. **第一圈（只求跑起来）**：`main.cpp` → `server.h` → `README.md`。知道有哪些旋钮、启动长什么样。
2. **第二圈（按周查）**：做到 W2 只看 `net/`，做 W4 只看 `http/`，做 W5 只看 `web/` 前半。其余一律不打开。
3. **第三圈（串起来）**：照上面的「请求流水线」，从 `event_loop.cpp` 顺着走一遍到 `rearm`。这一步做完，你才算看懂整个项目。

## 五、与 8 周计划的对应

| 周 | 计划里往 `mycode/server.cpp` 加什么 | 本成品里对应的文件 |
|---|---|---|
| W1 | epoll echo | `net/event_loop.*` |
| W2 | ThreadPool + Reactor | `net/thread_pool.h`、`web/server.cpp` 的 dispatch |
| W3 | HTTP 解析 + 静态文件 | `http/http_request.*`、`http/http_response.*`、`http/static_files.*` |
| W4 | keep-alive / 206 / 304 / gzip | `http/static_files.cpp`、`common/gzip.h`、`web/server.cpp` 的 rearm |
| W5 | 路由 + 中间件 + JWT | `web/router.*`、`web/context.h`、`web/middlewares.*`、`web/jwt.*`、`api/user_api.*` |
| W6 | 限流 + 缓存 | `web/token_bucket.h`、`web/cache.*` |
| W7 | 拆文件 + CMake + 单测 + Docker | 整个目录结构、`CMakeLists.txt`、`tests/`、`deploy/` |
| W8 | 压测 + 简历 | `scripts/smoke_test.sh`、`README.md`、`.github/workflows/ci.yml` |

> 记住：**你的主线仍是 `mycode/server.cpp` 单文件演进**。本目录是「做完后长什么样」的对照答案，不是要你照抄 30 个文件。
