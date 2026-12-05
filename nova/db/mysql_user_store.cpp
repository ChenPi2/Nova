// nova/db/mysql_user_store.cpp —— 把用户表落到 MySQL
// 所有来自 HTTP 请求的字符串都经 q() 转义；id 一律先转成整数再拼 SQL。
#include "mysql_pool.h"

#if defined(NOVA_WITH_MYSQL)

#include <cstdlib>
#include <utility>

#include "../common/logger.h"

namespace nova {
namespace {

const char* kSelectColumns =
    "SELECT id,name,email,salt,password_hash,created_at FROM users ";

// 1062 = ER_DUP_ENTRY（唯一键冲突）。MySQL 8.0 / MariaDB 的 mysql.h 不一定带出
// mysqld_error.h 里的服务端错误码宏，直接用数值避免依赖发行版头文件差异。
constexpr unsigned int kErrDupEntry = 1062;

std::string q(MYSQL* conn, const std::string& s) {
    return "'" + sql_escape(conn, s) + "'";
}

bool to_record(const SqlRow& row, UserRecord* out) {
    if (row.size() < 6) return false;
    out->id = std::strtoll(row[0].c_str(), nullptr, 10);
    out->name = row[1];
    out->email = row[2];
    out->salt = row[3];
    out->password_hash = row[4];
    out->created_at = row[5];
    return true;
}

StoreStatus select_one(MYSQL* conn, const std::string& where, UserRecord* out) {
    std::vector<SqlRow> rows;
    std::string err;
    if (!sql_select(conn, std::string(kSelectColumns) + where + " LIMIT 1", &rows, &err)) {
        NOVA_LOG_ERROR(std::string("db select: ") + err);
        return StoreStatus::kError;
    }
    if (rows.empty()) return StoreStatus::kNotFound;
    if (!to_record(rows[0], out)) {
        NOVA_LOG_ERROR(std::string("db select: unexpected column count"));
        return StoreStatus::kError;
    }
    return StoreStatus::kOk;
}

class MysqlUserStore final : public UserStore {
public:
    explicit MysqlUserStore(std::shared_ptr<MysqlPool> pool) : pool_(std::move(pool)) {}

    const char* name() const override { return "mysql"; }

    bool init() override {
        MysqlConn conn(pool_);
        if (!conn.valid()) return false;
        const char* ddl =
            "CREATE TABLE IF NOT EXISTS users ("
            "id BIGINT NOT NULL AUTO_INCREMENT,"
            "name VARCHAR(64) NOT NULL,"
            "email VARCHAR(254) NOT NULL,"
            "salt CHAR(32) NOT NULL,"
            "password_hash CHAR(64) NOT NULL,"
            "created_at VARCHAR(64) NOT NULL,"
            "PRIMARY KEY (id), UNIQUE KEY uk_email (email)"
            ") ENGINE=InnoDB DEFAULT CHARSET=utf8mb4";
        std::string err;
        if (!sql_exec(conn.get(), ddl, &err)) {
            NOVA_LOG_ERROR(std::string("db init (CREATE TABLE): ") + err);
            return false;
        }
        return true;
    }

    StoreStatus create(const std::string& name, const std::string& email,
                       const std::string& salt, const std::string& password_hash,
                       const std::string& created_at, long long* out_id) override {
        MysqlConn conn(pool_);
        if (!conn.valid()) return StoreStatus::kError;
        MYSQL* c = conn.get();
        std::string sql =
            std::string("INSERT INTO users (name,email,salt,password_hash,created_at) VALUES (") +
            q(c, name) + "," + q(c, email) + "," + q(c, salt) + "," +
            q(c, password_hash) + "," + q(c, created_at) + ")";
        std::string err;
        long long id = 0;
        if (!sql_exec(c, sql, &err, nullptr, &id)) {
            // 1062 ER_DUP_ENTRY：唯一键冲突，应用层据此返回 409
            if (mysql_errno(c) == kErrDupEntry) return StoreStatus::kConflict;
            NOVA_LOG_ERROR(std::string("db insert: ") + err);
            return StoreStatus::kError;
        }
        if (out_id != nullptr) *out_id = id;
        return StoreStatus::kOk;
    }

    StoreStatus find_by_email(const std::string& email, UserRecord* out) override {
        MysqlConn conn(pool_);
        if (!conn.valid()) return StoreStatus::kError;
        return select_one(conn.get(), "WHERE email=" + q(conn.get(), email), out);
    }

    StoreStatus find_by_id(long long id, UserRecord* out) override {
        MysqlConn conn(pool_);
        if (!conn.valid()) return StoreStatus::kError;
        return select_one(conn.get(), "WHERE id=" + std::to_string(id), out);
    }

    StoreStatus update(long long id, const std::string* name, const std::string* salt,
                       const std::string* password_hash, UserRecord* out) override {
        MysqlConn conn(pool_);
        if (!conn.valid()) return StoreStatus::kError;
        MYSQL* c = conn.get();
        std::vector<std::string> sets;
        if (name != nullptr) sets.push_back("name=" + q(c, *name));
        if (salt != nullptr) sets.push_back("salt=" + q(c, *salt));
        if (password_hash != nullptr) sets.push_back("password_hash=" + q(c, *password_hash));
        if (sets.empty()) return select_one(c, "WHERE id=" + std::to_string(id), out);

        std::string sql = "UPDATE users SET ";
        for (size_t i = 0; i < sets.size(); ++i) {
            if (i != 0) sql += ",";
            sql += sets[i];
        }
        sql += " WHERE id=" + std::to_string(id);
        std::string err;
        unsigned long long affected = 0;
        if (!sql_exec(c, sql, &err, &affected)) {
            NOVA_LOG_ERROR(std::string("db update: ") + err);
            return StoreStatus::kError;
        }
        // 内容没变化时 MySQL 的 affected_rows 可能是 0，但仍应视为成功
        (void)affected;
        return select_one(c, "WHERE id=" + std::to_string(id), out);
    }

    StoreStatus remove(long long id) override {
        MysqlConn conn(pool_);
        if (!conn.valid()) return StoreStatus::kError;
        std::string err;
        unsigned long long affected = 0;
        if (!sql_exec(conn.get(), "DELETE FROM users WHERE id=" + std::to_string(id),
                      &err, &affected)) {
            NOVA_LOG_ERROR(std::string("db delete: ") + err);
            return StoreStatus::kError;
        }
        return affected > 0 ? StoreStatus::kOk : StoreStatus::kNotFound;
    }

    StoreStatus list(long long page, long long size, std::vector<UserRecord>* out,
                     long long* total) override {
        MysqlConn conn(pool_);
        if (!conn.valid()) return StoreStatus::kError;
        MYSQL* c = conn.get();
        std::string err;

        if (total != nullptr) {
            std::vector<SqlRow> count_rows;
            if (!sql_select(c, "SELECT COUNT(*) FROM users", &count_rows, &err)) {
                NOVA_LOG_ERROR(std::string("db count: ") + err);
                return StoreStatus::kError;
            }
            *total = count_rows.empty() ? 0 : std::strtoll(count_rows[0][0].c_str(), nullptr, 10);
        }
        if (out == nullptr) return StoreStatus::kOk;

        long long skip = (page - 1) * size;
        std::string sql = std::string(kSelectColumns) + "ORDER BY id LIMIT " +
                          std::to_string(size) + " OFFSET " + std::to_string(skip);
        std::vector<SqlRow> rows;
        if (!sql_select(c, sql, &rows, &err)) {
            NOVA_LOG_ERROR(std::string("db list: ") + err);
            return StoreStatus::kError;
        }
        for (const auto& row : rows) {
            UserRecord u;
            if (to_record(row, &u)) out->push_back(std::move(u));
        }
        return StoreStatus::kOk;
    }

private:
    std::shared_ptr<MysqlPool> pool_;
};

}  // namespace

std::shared_ptr<UserStore> make_mysql_user_store(const DbConfig& cfg) {
    std::string err;
    auto pool = MysqlPool::create(cfg, &err);
    if (pool == nullptr) {
        NOVA_LOG_WARN(std::string("db: ") + err);
        return nullptr;
    }
    return std::make_shared<MysqlUserStore>(std::move(pool));
}

}  // namespace nova

#endif  // NOVA_WITH_MYSQL
