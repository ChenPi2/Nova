// nova/web/router.h —— 路由表
// 支持：
//   /api/v1/users           精确匹配
//   /api/v1/users/:id       路径参数
//   /static/*               通配（匹配剩余全部）
#pragma once

#include <string>
#include <utility>
#include <vector>

#include "context.h"

namespace nova {

class Router {
public:
    struct RouteEntry {
        Method method = Method::kUnknown;
        std::vector<std::string> segments;
        bool wildcard = false;
        Handler handler;
        std::vector<Middleware> middlewares;
    };

    void use(Middleware mw) { global_middlewares_.push_back(std::move(mw)); }
    const std::vector<Middleware>& middlewares() const { return global_middlewares_; }

    void add(Method method, const std::string& pattern, Handler handler,
             std::vector<Middleware> mws = {});

    void get(const std::string& pattern, Handler handler, std::vector<Middleware> mws = {}) {
        add(Method::kGet, pattern, std::move(handler), std::move(mws));
    }
    void post(const std::string& pattern, Handler handler, std::vector<Middleware> mws = {}) {
        add(Method::kPost, pattern, std::move(handler), std::move(mws));
    }
    void put(const std::string& pattern, Handler handler, std::vector<Middleware> mws = {}) {
        add(Method::kPut, pattern, std::move(handler), std::move(mws));
    }
    void del(const std::string& pattern, Handler handler, std::vector<Middleware> mws = {}) {
        add(Method::kDelete, pattern, std::move(handler), std::move(mws));
    }
    void patch(const std::string& pattern, Handler handler, std::vector<Middleware> mws = {}) {
        add(Method::kPatch, pattern, std::move(handler), std::move(mws));
    }

    // 匹配成功 → 执行中间件链 + handler，返回 true
    // 路径匹配但方法不支持 → 写 405 并返回 true
    // 完全没匹配 → 返回 false（由调用方决定 404 或走静态文件）
    bool handle(Context& ctx) const;

    size_t size() const { return routes_.size(); }

private:
    static std::vector<std::string> split_path(const std::string& path);
    static bool match(const RouteEntry& route, const std::vector<std::string>& path,
                      std::vector<std::pair<std::string, std::string>>* params);

    std::vector<RouteEntry> routes_;
    std::vector<Middleware> global_middlewares_;
};

}  // namespace nova
