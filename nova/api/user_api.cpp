#include "user_api.h"

#include <cstdlib>

#include "../common/util.h"
#include "../web/jwt.h"
#include "../web/middlewares.h"

namespace nova {

UserApi::UserApi(std::shared_ptr<Cache> cache, std::string jwt_secret, int jwt_ttl_seconds,
                 std::shared_ptr<UserStore> store)
    : cache_(std::move(cache)),
      store_(std::move(store)),
      jwt_secret_(std::move(jwt_secret)),
      jwt_ttl_seconds_(jwt_ttl_seconds) {
    if (store_ == nullptr) store_ = make_memory_user_store();  // 兜底：store 永不为 null
}

std::string UserApi::hash_password(const std::string& salt, const std::string& password) {
    // 演示用：sha256(salt + password)。生产应使用 bcrypt / argon2（慢哈希，抗暴力破解）
    return sha256_hex(salt + password);
}

bool UserApi::valid_email(const std::string& email) {
    size_t at = email.find('@');
    if (at == std::string::npos || at == 0 || at + 1 >= email.size()) return false;
    return email.find('@', at + 1) == std::string::npos && email.size() <= 254;
}

Json UserApi::user_to_json(const UserRecord& user) const {
    Json j = Json::object();
    j["id"] = user.id;
    j["name"] = user.name;
    j["email"] = user.email;
    j["created_at"] = user.created_at;
    return j;  // 注意：不返回 password_hash / salt
}

size_t UserApi::user_count() const {
    std::vector<UserRecord> one;
    long long total = 0;
    if (store_ == nullptr || store_->list(1, 1, &one, &total) != StoreStatus::kOk) return 0;
    return static_cast<size_t>(total);
}

void UserApi::register_routes(Router& router) {
    // 认证接口用更严格的限流（防撞库）
    auto auth_limiter = std::make_shared<TokenBucketLimiter>(5.0, 10.0);
    const std::vector<Middleware> auth_rate = {make_rate_limit_middleware(auth_limiter)};
    const std::vector<Middleware> need_auth = {make_auth_middleware(jwt_secret_)};

    router.post("/api/v1/auth/register", [this](Context& ctx) { handle_register(ctx); }, auth_rate);
    router.post("/api/v1/auth/login", [this](Context& ctx) { handle_login(ctx); }, auth_rate);

    router.get("/api/v1/users/me", [this](Context& ctx) { handle_me(ctx); }, need_auth);
    router.get("/api/v1/users", [this](Context& ctx) { handle_list(ctx); }, need_auth);
    router.get("/api/v1/users/:id", [this](Context& ctx) { handle_get(ctx); }, need_auth);
    router.put("/api/v1/users/:id", [this](Context& ctx) { handle_update(ctx); }, need_auth);
    router.del("/api/v1/users/:id", [this](Context& ctx) { handle_delete(ctx); }, need_auth);

    router.get("/api/v1/kv/:key", [this](Context& ctx) { handle_kv_get(ctx); });
    router.put("/api/v1/kv/:key", [this](Context& ctx) { handle_kv_put(ctx); });
    router.del("/api/v1/kv/:key", [this](Context& ctx) { handle_kv_delete(ctx); });
}

// ---------------------------------------------------------------------------
// 认证
// ---------------------------------------------------------------------------

void UserApi::handle_register(Context& ctx) {
    auto body = Json::parse(ctx.req().body);
    if (!body.has_value() || !body->is_object()) {
        ctx.json_error(400, "body must be a JSON object");
        return;
    }
    std::string name = body->str_or("name", "");
    std::string email = body->str_or("email", "");
    std::string password = body->str_or("password", "");

    if (name.empty() || name.size() > 64) {
        ctx.json_error(422, "name is required (<=64 chars)");
        return;
    }
    if (!valid_email(email)) {
        ctx.json_error(422, "invalid email");
        return;
    }
    if (password.size() < 6 || password.size() > 128) {
        ctx.json_error(422, "password must be 6..128 chars");
        return;
    }

    const std::string salt = random_hex(16);
    const std::string created_at = http_date_now();
    long long id = 0;
    StoreStatus st = store_->create(name, email, salt, hash_password(salt, password),
                                    created_at, &id);
    if (st == StoreStatus::kConflict) {
        ctx.json_error(409, "email already registered");
        return;
    }
    if (st != StoreStatus::kOk) {
        ctx.json_error(503, "user store unavailable");
        return;
    }

    UserRecord u;
    u.id = id;
    u.name = name;
    u.email = email;
    u.salt = salt;
    u.created_at = created_at;
    ctx.json(201, user_to_json(u));
}

void UserApi::handle_login(Context& ctx) {
    auto body = Json::parse(ctx.req().body);
    if (!body.has_value() || !body->is_object()) {
        ctx.json_error(400, "body must be a JSON object");
        return;
    }
    const std::string email = body->str_or("email", "");
    const std::string password = body->str_or("password", "");

    UserRecord u;
    StoreStatus st = store_->find_by_email(email, &u);
    if (st == StoreStatus::kError) {
        ctx.json_error(503, "user store unavailable");
        return;
    }
    // 统一返回同样的错误信息，避免暴露"邮箱是否存在"
    if (st == StoreStatus::kNotFound) {
        ctx.json_error(401, "invalid email or password");
        return;
    }
    if (hash_password(u.salt, password) != u.password_hash) {
        ctx.json_error(401, "invalid email or password");
        return;
    }

    std::string token = Jwt::sign_simple(std::to_string(u.id), jwt_secret_, jwt_ttl_seconds_,
                                         {{"name", u.name}});
    // 会话信息写缓存（演示 Redis/内存缓存用法；生产可用于强制下线）
    if (cache_ != nullptr) {
        cache_->set("session:" + std::to_string(u.id), token, jwt_ttl_seconds_);
    }

    Json res = Json::object();
    res["token"] = token;
    res["token_type"] = "Bearer";
    res["expires_in"] = jwt_ttl_seconds_;
    ctx.json(200, res);
}

// ---------------------------------------------------------------------------
// 用户 CRUD
// ---------------------------------------------------------------------------

void UserApi::handle_me(Context& ctx) {
    auto it = ctx.state.find("user_id");
    if (it == ctx.state.end()) {
        ctx.json_error(401, "unauthorized");
        return;
    }
    long long uid = std::strtoll(it->second.c_str(), nullptr, 10);
    UserRecord u;
    StoreStatus st = store_->find_by_id(uid, &u);
    if (st == StoreStatus::kNotFound) {
        ctx.json_error(404, "user not found");
        return;
    }
    if (st != StoreStatus::kOk) {
        ctx.json_error(503, "user store unavailable");
        return;
    }
    ctx.json(200, user_to_json(u));
}

void UserApi::handle_list(Context& ctx) {
    long long page = std::strtoll(ctx.req().query("page", "1").c_str(), nullptr, 10);
    long long size = std::strtoll(ctx.req().query("size", "10").c_str(), nullptr, 10);
    if (page < 1) page = 1;
    if (size < 1) size = 10;
    if (size > 100) size = 100;

    std::vector<UserRecord> users;
    long long total = 0;
    if (store_->list(page, size, &users, &total) != StoreStatus::kOk) {
        ctx.json_error(503, "user store unavailable");
        return;
    }

    Json items = Json::array();
    for (const auto& u : users) items.push_back(user_to_json(u));

    Json res = Json::object();
    res["total"] = total;
    res["page"] = page;
    res["size"] = size;
    res["items"] = items;
    ctx.json(200, res);
}

void UserApi::handle_get(Context& ctx) {
    long long id = ctx.param_int("id", -1);
    UserRecord u;
    StoreStatus st = store_->find_by_id(id, &u);
    if (st == StoreStatus::kNotFound) {
        ctx.json_error(404, "user not found");
        return;
    }
    if (st != StoreStatus::kOk) {
        ctx.json_error(503, "user store unavailable");
        return;
    }
    ctx.json(200, user_to_json(u));
}

void UserApi::handle_update(Context& ctx) {
    long long id = ctx.param_int("id", -1);
    auto self = ctx.state.find("user_id");
    if (self == ctx.state.end() || std::strtoll(self->second.c_str(), nullptr, 10) != id) {
        ctx.json_error(403, "can only modify your own profile");
        return;
    }
    auto body = Json::parse(ctx.req().body);
    if (!body.has_value() || !body->is_object()) {
        ctx.json_error(400, "body must be a JSON object");
        return;
    }

    std::string new_name, new_salt, new_hash;
    const std::string* name = nullptr;
    const std::string* salt = nullptr;
    const std::string* password_hash = nullptr;
    if (body->has("name")) {
        new_name = body->str_or("name", "");
        if (new_name.empty() || new_name.size() > 64) {
            ctx.json_error(422, "invalid name");
            return;
        }
        name = &new_name;
    }
    if (body->has("password")) {
        std::string password = body->str_or("password", "");
        if (password.size() < 6) {
            ctx.json_error(422, "password too short");
            return;
        }
        new_salt = random_hex(16);
        new_hash = hash_password(new_salt, password);
        salt = &new_salt;
        password_hash = &new_hash;
    }

    UserRecord u;
    StoreStatus st = store_->update(id, name, salt, password_hash, &u);
    if (st == StoreStatus::kNotFound) {
        ctx.json_error(404, "user not found");
        return;
    }
    if (st != StoreStatus::kOk) {
        ctx.json_error(503, "user store unavailable");
        return;
    }
    ctx.json(200, user_to_json(u));
}

void UserApi::handle_delete(Context& ctx) {
    long long id = ctx.param_int("id", -1);
    auto self = ctx.state.find("user_id");
    if (self == ctx.state.end() || std::strtoll(self->second.c_str(), nullptr, 10) != id) {
        ctx.json_error(403, "can only delete your own account");
        return;
    }
    StoreStatus st = store_->remove(id);
    if (st == StoreStatus::kNotFound) {
        ctx.json_error(404, "user not found");
        return;
    }
    if (st != StoreStatus::kOk) {
        ctx.json_error(503, "user store unavailable");
        return;
    }
    if (cache_ != nullptr) cache_->del("session:" + std::to_string(id));
    ctx.no_content();
}

// ---------------------------------------------------------------------------
// 缓存 KV（演示 Cache 抽象层：内存 or Redis 都走同一份代码）
// ---------------------------------------------------------------------------

void UserApi::handle_kv_get(Context& ctx) {
    if (cache_ == nullptr) {
        ctx.json_error(503, "cache unavailable");
        return;
    }
    std::string key = ctx.param("key");
    std::string value;
    if (!cache_->get(key, &value)) {
        ctx.json_error(404, "key not found");
        return;
    }
    ctx.text(200, value);
}

void UserApi::handle_kv_put(Context& ctx) {
    if (cache_ == nullptr) {
        ctx.json_error(503, "cache unavailable");
        return;
    }
    std::string key = ctx.param("key");
    int ttl = static_cast<int>(std::strtoll(ctx.req().query("ttl", "60").c_str(), nullptr, 10));
    if (ctx.req().body.size() > 64u * 1024) {
        ctx.json_error(413, "value too large (<=64KB)");
        return;
    }
    cache_->set(key, ctx.req().body, ttl);
    Json res = Json::object();
    res["key"] = key;
    res["ttl"] = ttl;
    res["cache"] = cache_->name();
    ctx.json(200, res);
}

void UserApi::handle_kv_delete(Context& ctx) {
    if (cache_ == nullptr) {
        ctx.json_error(503, "cache unavailable");
        return;
    }
    cache_->del(ctx.param("key"));
    ctx.no_content();
}

}  // namespace nova
