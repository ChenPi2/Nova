// nova/db/mysql_pool.cpp —— 连接池与 SQL 辅助实现
#include "mysql_pool.h"

#if defined(NOVA_WITH_MYSQL)

#include <cstring>
#include <utility>

namespace nova {

std::shared_ptr<MysqlPool> MysqlPool::create(const DbConfig& cfg, std::string* err) {
    auto pool = std::shared_ptr<MysqlPool>(new MysqlPool());
    pool->cfg_ = cfg;

    for (int i = 0; i < cfg.pool_size; ++i) {
        MYSQL* c = mysql_init(nullptr);
        if (c == nullptr) {
            if (err != nullptr) *err = "mysql_init failed";
            return nullptr;  // pool 析构时会关掉已建立的连接
        }
        if (mysql_real_connect(c, cfg.host.c_str(), cfg.user.c_str(),
                               cfg.password.c_str(), cfg.database.c_str(),
                               static_cast<unsigned int>(cfg.port), nullptr, 0) == nullptr) {
            if (err != nullptr) {
                *err = std::string("mysql_real_connect: ") + mysql_error(c);
            }
            mysql_close(c);
            return nullptr;
        }
        mysql_set_character_set(c, "utf8mb4");
        pool->all_.push_back(c);
        pool->idle_.push(c);
    }
    return pool;
}

MysqlPool::~MysqlPool() {
    std::lock_guard<std::mutex> lk(mu_);
    for (MYSQL* c : all_) {
        if (c != nullptr) mysql_close(c);
    }
    all_.clear();
}

MYSQL* MysqlPool::acquire() {
    std::unique_lock<std::mutex> lk(mu_);
    cv_.wait(lk, [this] { return !idle_.empty(); });
    MYSQL* c = idle_.front();
    idle_.pop();
    return c;
}

void MysqlPool::release(MYSQL* conn) noexcept {
    if (conn == nullptr) return;
    {
        std::lock_guard<std::mutex> lk(mu_);
        idle_.push(conn);
    }
    cv_.notify_one();
}

MysqlConn::MysqlConn(std::shared_ptr<MysqlPool> pool) : pool_(std::move(pool)) {
    if (pool_ != nullptr) conn_ = pool_->acquire();
}

MysqlConn::~MysqlConn() {
    if (pool_ != nullptr && conn_ != nullptr) pool_->release(conn_);
}

std::string sql_escape(MYSQL* conn, const std::string& s) {
    std::string out(s.size() * 2 + 1, '\0');
    unsigned long n = mysql_real_escape_string(conn, &out[0], s.data(),
                                               static_cast<unsigned long>(s.size()));
    out.resize(n);
    return out;
}

bool sql_exec(MYSQL* conn, const std::string& sql, std::string* err,
              unsigned long long* affected, long long* insert_id) {
    if (mysql_query(conn, sql.c_str()) != 0) {
        if (err != nullptr) *err = mysql_error(conn);
        return false;
    }
    if (affected != nullptr) *affected = static_cast<unsigned long long>(mysql_affected_rows(conn));
    if (insert_id != nullptr) *insert_id = static_cast<long long>(mysql_insert_id(conn));
    return true;
}

bool sql_select(MYSQL* conn, const std::string& sql, std::vector<SqlRow>* rows,
                std::string* err) {
    if (mysql_query(conn, sql.c_str()) != 0) {
        if (err != nullptr) *err = mysql_error(conn);
        return false;
    }
    MYSQL_RES* res = mysql_store_result(conn);
    if (res == nullptr) {
        // 有字段数却拿不到结果集 = 真出错；否则是本来就没有结果集的语句
        if (mysql_field_count(conn) != 0) {
            if (err != nullptr) *err = mysql_error(conn);
            return false;
        }
        return true;
    }
    std::unique_ptr<MYSQL_RES, decltype(&mysql_free_result)> guard(res, &mysql_free_result);

    const unsigned int columns = mysql_num_fields(res);
    MYSQL_ROW row = nullptr;
    while ((row = mysql_fetch_row(res)) != nullptr) {
        unsigned long* lengths = mysql_fetch_lengths(res);
        SqlRow line;
        line.reserve(columns);
        for (unsigned int i = 0; i < columns; ++i) {
            if (row[i] == nullptr) {
                line.emplace_back();
            } else if (lengths != nullptr) {
                line.emplace_back(row[i], lengths[i]);
            } else {
                line.emplace_back(row[i]);
            }
        }
        rows->push_back(std::move(line));
    }
    return true;
}

}  // namespace nova

#endif  // NOVA_WITH_MYSQL
