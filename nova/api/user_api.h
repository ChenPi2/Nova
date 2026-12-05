// nova/api/user_api.h —— RESTful 用户接口
// 存储层可切换：默认内存表，检测到 mysqlclient 且连通时自动用 MySQL 连接池。
// 路由一览：
//   POST   /api/v1/auth/register   注册
//   POST   /api/v1/auth/login      登录 → 返回 JWT
//   GET    /api/v1/users/me        当前用户（需 JWT）
//   GET    /api/v1/users           用户列表，分页（需 JWT）
//   GET    /api/v1/users/:id       用户详情（需 JWT）
//   PUT    /api/v1/users/:id       修改（需 JWT，仅自己）
//   DELETE /api/v1/users/:id       删除（需 JWT，仅自己）
//   GET    /api/v1/kv/:key         缓存读
//   PUT    /api/v1/kv/:key         缓存写（body 为纯文本，可用 ?ttl=秒）
//   DELETE /api/v1/kv/:key         缓存删
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "../db/user_store.h"
#include "../web/cache.h"
#include "../web/router.h"
#include "../web/server.h"

namespace nova {

class UserApi {
public:
    UserApi(std::shared_ptr<Cache> cache, std::string jwt_secret, int jwt_ttl_seconds,
            std::shared_ptr<UserStore> store);

    void register_routes(Router& router);
    size_t user_count() const;

private:
    void handle_register(Context& ctx);
    void handle_login(Context& ctx);
    void handle_me(Context& ctx);
    void handle_list(Context& ctx);
    void handle_get(Context& ctx);
    void handle_update(Context& ctx);
    void handle_delete(Context& ctx);
    void handle_kv_get(Context& ctx);
    void handle_kv_put(Context& ctx);
    void handle_kv_delete(Context& ctx);

    static std::string hash_password(const std::string& salt, const std::string& password);
    static bool valid_email(const std::string& email);
    Json user_to_json(const UserRecord& user) const;  // 绝不包含 password_hash / salt

    std::shared_ptr<Cache> cache_;
    std::shared_ptr<UserStore> store_;
    std::string jwt_secret_;
    int jwt_ttl_seconds_;
};

}  // namespace nova
