// nova/db/user_store.cpp —— 内存实现 + 工厂（自动降级）
#include "user_store.h"

#include <map>
#include <mutex>

#include "../common/logger.h"

#if defined(NOVA_WITH_MYSQL)
#include "mysql_pool.h"
#endif

namespace nova {
namespace {

// 没装 mysqlclient、或 MySQL 连不上时使用的实现，行为与原来的 std::map 版本完全一致。
class MemoryUserStore final : public UserStore {
public:
    const char* name() const override { return "memory"; }
    bool init() override { return true; }

    StoreStatus create(const std::string& name, const std::string& email,
                       const std::string& salt, const std::string& password_hash,
                       const std::string& created_at, long long* out_id) override {
        std::lock_guard<std::mutex> lk(mu_);
        if (email_index_.find(email) != email_index_.end()) return StoreStatus::kConflict;
        UserRecord u;
        u.id = next_id_++;
        u.name = name;
        u.email = email;
        u.salt = salt;
        u.password_hash = password_hash;
        u.created_at = created_at;
        users_[u.id] = u;
        email_index_[u.email] = u.id;
        if (out_id != nullptr) *out_id = u.id;
        return StoreStatus::kOk;
    }

    StoreStatus find_by_email(const std::string& email, UserRecord* out) override {
        std::lock_guard<std::mutex> lk(mu_);
        auto it = email_index_.find(email);
        if (it == email_index_.end()) return StoreStatus::kNotFound;
        auto u = users_.find(it->second);
        if (u == users_.end()) return StoreStatus::kNotFound;
        if (out != nullptr) *out = u->second;
        return StoreStatus::kOk;
    }

    StoreStatus find_by_id(long long id, UserRecord* out) override {
        std::lock_guard<std::mutex> lk(mu_);
        auto it = users_.find(id);
        if (it == users_.end()) return StoreStatus::kNotFound;
        if (out != nullptr) *out = it->second;
        return StoreStatus::kOk;
    }

    StoreStatus update(long long id, const std::string* name, const std::string* salt,
                       const std::string* password_hash, UserRecord* out) override {
        std::lock_guard<std::mutex> lk(mu_);
        auto it = users_.find(id);
        if (it == users_.end()) return StoreStatus::kNotFound;
        if (name != nullptr) it->second.name = *name;
        if (salt != nullptr) it->second.salt = *salt;
        if (password_hash != nullptr) it->second.password_hash = *password_hash;
        if (out != nullptr) *out = it->second;
        return StoreStatus::kOk;
    }

    StoreStatus remove(long long id) override {
        std::lock_guard<std::mutex> lk(mu_);
        auto it = users_.find(id);
        if (it == users_.end()) return StoreStatus::kNotFound;
        email_index_.erase(it->second.email);
        users_.erase(it);
        return StoreStatus::kOk;
    }

    StoreStatus list(long long page, long long size, std::vector<UserRecord>* out,
                     long long* total) override {
        std::lock_guard<std::mutex> lk(mu_);
        if (total != nullptr) *total = static_cast<long long>(users_.size());
        if (out == nullptr) return StoreStatus::kOk;
        long long skip = (page - 1) * size;
        long long index = 0;
        for (const auto& kv : users_) {
            if (index++ < skip) continue;
            if (static_cast<long long>(out->size()) >= size) break;
            out->push_back(kv.second);
        }
        return StoreStatus::kOk;
    }

private:
    mutable std::mutex mu_;
    std::map<long long, UserRecord> users_;
    std::map<std::string, long long> email_index_;
    long long next_id_ = 1;
};

}  // namespace

std::shared_ptr<UserStore> make_memory_user_store() {
    return std::make_shared<MemoryUserStore>();
}

std::shared_ptr<UserStore> create_user_store(const DbConfig& cfg) {
    if (!cfg.enabled) {
        NOVA_LOG_INFO(std::string("db: disabled by --no-db, using in-memory user store"));
        return make_memory_user_store();
    }

#if defined(NOVA_WITH_MYSQL)
    auto store = make_mysql_user_store(cfg);
    if (store != nullptr && store->init()) {
        NOVA_LOG_INFO(std::string("db: MySQL pool ready (") + std::to_string(cfg.pool_size) +
                      " connections) -> persistent user store");
        return store;
    }
    NOVA_LOG_WARN(std::string("db: MySQL unavailable, fallback to in-memory user store"));
#else
    NOVA_LOG_INFO(std::string(
        "db: built without mysqlclient (apt install libmysqlclient-dev), using in-memory user store"));
#endif

    return make_memory_user_store();
}

}  // namespace nova
