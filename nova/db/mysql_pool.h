// nova/db/mysql_pool.h —— MySQL 连接池 + RAII 连接守卫 + SQL 辅助
// 仅在 NOVA_WITH_MYSQL 定义时参与编译（没装 libmysqlclient 时整个文件为空，工程自动降级）。
#pragma once

#if defined(NOVA_WITH_MYSQL)

#include <mysql.h>

#include <condition_variable>
#include <memory>
#include <mutex>
#include <queue>
#include <string>
#include <vector>

#include "user_store.h"

namespace nova {

// 固定大小的连接池：启动时一次建好 N 条长连接，请求来了从空闲队列取，用完归还。
// 和线程池是同一套「生产者消费者」结构，只是被复用的资源从线程换成了 TCP 连接。
class MysqlPool {
public:
    static std::shared_ptr<MysqlPool> create(const DbConfig& cfg, std::string* err);
    ~MysqlPool();

    MysqlPool(const MysqlPool&) = delete;
    MysqlPool& operator=(const MysqlPool&) = delete;

    MYSQL* acquire();                       // 阻塞直到有空闲连接
    void release(MYSQL* conn) noexcept;     // 归还
    const DbConfig& config() const { return cfg_; }

private:
    MysqlPool() = default;
    DbConfig cfg_;
    std::vector<MYSQL*> all_;               //  owning：析构时逐个 mysql_close
    std::queue<MYSQL*> idle_;               //  空闲连接（非 owning）
    std::mutex mu_;
    std::condition_variable cv_;
};

// RAII：构造时取连接，析构时归还。作用域一结束自动回池，异常路径也不会泄漏连接。
class MysqlConn {
public:
    explicit MysqlConn(std::shared_ptr<MysqlPool> pool);
    ~MysqlConn();
    MysqlConn(const MysqlConn&) = delete;
    MysqlConn& operator=(const MysqlConn&) = delete;

    MYSQL* get() const { return conn_; }
    bool valid() const { return conn_ != nullptr; }

private:
    std::shared_ptr<MysqlPool> pool_;
    MYSQL* conn_ = nullptr;
};

// MySQL C API 的官方防注入手段：所有外部字符串进 SQL 前必须过这一层。
// id 之类的数值一律先转成整数再拼接，不经过字符串插值。
std::string sql_escape(MYSQL* conn, const std::string& s);

// 执行 INSERT/UPDATE/DELETE/CREATE 等无结果集语句
bool sql_exec(MYSQL* conn, const std::string& sql, std::string* err,
              unsigned long long* affected = nullptr, long long* insert_id = nullptr);

// 执行 SELECT，按字符串取回全部列（NULL 列按空串处理）
using SqlRow = std::vector<std::string>;
bool sql_select(MYSQL* conn, const std::string& sql, std::vector<SqlRow>* rows,
                std::string* err);

// 创建 MySQL 版 store；连不上返回 nullptr，由 create_user_store 降级
std::shared_ptr<UserStore> make_mysql_user_store(const DbConfig& cfg);

}  // namespace nova

#endif  // NOVA_WITH_MYSQL
