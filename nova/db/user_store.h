// nova/db/user_store.h —— 用户存储抽象层
// 两种实现接口完全一致：进程内内存表（默认）/ MySQL 连接池（编译期检测到 mysqlclient 时可用）。
// 业务层 UserApi 只认这个接口，不关心数据存在哪。
#pragma once

#include <memory>
#include <string>
#include <vector>

namespace nova {

struct UserRecord {
    long long id = 0;
    std::string name;
    std::string email;
    std::string password_hash;
    std::string salt;
    std::string created_at;
};

enum class StoreStatus {
    kOk = 0,
    kConflict,   // 唯一键冲突（邮箱已注册）
    kNotFound,
    kError,      // 数据库不可用 / SQL 执行失败
};

struct DbConfig {
    std::string host = "127.0.0.1";
    int port = 3306;
    std::string user = "nova";
    std::string password;              // 不写死：从 --db-pass 或环境变量 NOVA_DB_PASS 读取
    std::string database = "nova";
    int pool_size = 4;
    bool enabled = true;               // --no-db 可强制走内存表
};

class UserStore {
public:
    virtual ~UserStore() = default;
    virtual const char* name() const = 0;
    virtual bool init() = 0;           // 建表；失败时工厂自动降级到内存表

    virtual StoreStatus create(const std::string& name, const std::string& email,
                               const std::string& salt, const std::string& password_hash,
                               const std::string& created_at, long long* out_id) = 0;
    virtual StoreStatus find_by_email(const std::string& email, UserRecord* out) = 0;
    virtual StoreStatus find_by_id(long long id, UserRecord* out) = 0;
    // name/salt/password_hash 传 nullptr 表示该字段不修改；out 返回更新后的记录
    virtual StoreStatus update(long long id, const std::string* name,
                               const std::string* salt, const std::string* password_hash,
                               UserRecord* out) = 0;
    virtual StoreStatus remove(long long id) = 0;
    virtual StoreStatus list(long long page, long long size,
                             std::vector<UserRecord>* out, long long* total) = 0;
};

std::shared_ptr<UserStore> make_memory_user_store();

// 工厂：按编译宏 + 运行期连通性选实现。永远返回一个可用的 store，不会让服务起不来。
std::shared_ptr<UserStore> create_user_store(const DbConfig& cfg);

}  // namespace nova
