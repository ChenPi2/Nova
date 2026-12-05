#include "router.h"

#include <algorithm>
#include <set>

namespace nova {

std::vector<std::string> Router::split_path(const std::string& path) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < path.size()) {
        while (i < path.size() && path[i] == '/') ++i;
        size_t start = i;
        while (i < path.size() && path[i] != '/') ++i;
        if (i > start) out.push_back(path.substr(start, i - start));
    }
    return out;
}

void Router::add(Method method, const std::string& pattern, Handler handler,
                 std::vector<Middleware> mws) {
    RouteEntry entry;
    entry.method = method;
    entry.handler = std::move(handler);
    entry.middlewares = std::move(mws);
    entry.segments = split_path(pattern);
    for (const std::string& seg : entry.segments) {
        if (seg == "*") {
            entry.wildcard = true;
            break;
        }
    }
    routes_.push_back(std::move(entry));
}

bool Router::match(const RouteEntry& route, const std::vector<std::string>& path,
                   std::vector<std::pair<std::string, std::string>>* params) {
    if (!route.wildcard && route.segments.size() != path.size()) return false;
    if (route.wildcard && path.size() < route.segments.size() - 1) return false;

    params->clear();
    size_t i = 0;
    for (; i < route.segments.size(); ++i) {
        const std::string& seg = route.segments[i];
        if (seg == "*") {
            // 通配：把剩下的路径拼起来
            std::string rest;
            for (size_t j = i; j < path.size(); ++j) {
                if (!rest.empty()) rest += '/';
                rest += path[j];
            }
            params->emplace_back("wildcard", rest);
            return true;
        }
        if (i >= path.size()) return false;
        if (!seg.empty() && seg[0] == ':') {
            params->emplace_back(seg.substr(1), path[i]);
        } else if (seg != path[i]) {
            return false;
        }
    }
    return true;
}

bool Router::handle(Context& ctx) const {
    const std::vector<std::string> path = split_path(ctx.req().path);
    std::set<std::string> allowed_methods;
    std::vector<std::pair<std::string, std::string>> params;

    for (const RouteEntry& route : routes_) {
        if (!match(route, path, &params)) continue;

        if (route.method != ctx.req().method) {
            allowed_methods.insert(method_name(route.method));
            continue;
        }

        // 写入路由参数
        for (const auto& kv : params) {
            ctx.set_param(kv.first, kv.second);
        }
        ctx.matched_route = std::string(method_name(route.method)) + " " + ctx.req().path;

        std::vector<Middleware> chain = global_middlewares_;
        chain.insert(chain.end(), route.middlewares.begin(), route.middlewares.end());
        run_middleware_chain(chain, ctx, route.handler);
        return true;
    }

    if (!allowed_methods.empty()) {
        std::string allow;
        for (const std::string& m : allowed_methods) {
            if (!allow.empty()) allow += ", ";
            allow += m;
        }
        ctx.res().set("Allow", allow);
        ctx.json_error(405, "method not allowed");
        return true;
    }
    return false;
}

}  // namespace nova
