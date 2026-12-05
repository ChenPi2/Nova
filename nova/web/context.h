// nova/web/context.h —— 请求上下文 + 中间件模型
// 中间件是"洋葱模型"：mw1 → mw2 → ... → 业务 handler，每一层可以决定是否继续 next()
#pragma once

#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "../common/json.h"
#include "../http/http_request.h"
#include "../http/http_response.h"

namespace nova {

class Context {
public:
    Context(const HttpRequest& req, HttpResponse& res, std::string client_ip)
        : req_(req), res_(res), client_ip_(std::move(client_ip)) {}

    const HttpRequest& req() const { return req_; }
    HttpResponse& res() { return res_; }
    const std::string& client_ip() const { return client_ip_; }

    // ---- 路由参数（/api/v1/users/:id 里的 id）----
    void set_param(std::string key, std::string value) { params_[std::move(key)] = std::move(value); }
    std::string param(std::string_view key, std::string def = {}) const {
        auto it = params_.find(std::string(key));
        return it == params_.end() ? std::move(def) : it->second;
    }
    long long param_int(std::string_view key, long long def = 0) const {
        auto it = params_.find(std::string(key));
        if (it == params_.end()) return def;
        return std::strtoll(it->second.c_str(), nullptr, 10);
    }

    // ---- 响应快捷方法 ----
    void json(int status, const Json& body) {
        res_.status = status;
        res_.set_content_type("application/json; charset=utf-8");
        res_.body = body.dump();
        res_.set_content_length(res_.body.size());
    }
    void json_error(int status, const std::string& message) {
        Json j = Json::object();
        j["code"] = static_cast<int>(status);
        j["message"] = message;
        json(status, j);
    }
    void text(int status, const std::string& body,
              const std::string& content_type = "text/plain; charset=utf-8") {
        res_.status = status;
        res_.set_content_type(content_type);
        res_.body = body;
        res_.set_content_length(res_.body.size());
    }
    void no_content() {
        res_.status = 204;
        res_.body.clear();
        res_.set_content_length(0);
    }
    void redirect(int status, const std::string& location) {
        res_.status = status;
        res_.set("Location", location);
        res_.set_content_length(0);
    }

    // ---- 中断后续中间件 ----
    bool aborted() const { return aborted_; }
    void abort() { aborted_ = true; }

    // 中间件之间传数据（例如 auth 中间件写入 "user_id"）
    std::unordered_map<std::string, std::string> state;

    // 命中的路由模式，仅用于日志
    std::string matched_route;

private:
    const HttpRequest& req_;
    HttpResponse& res_;
    std::string client_ip_;
    std::unordered_map<std::string, std::string> params_;
    bool aborted_ = false;
};

using Next = std::function<void()>;
using Middleware = std::function<void(Context&, Next)>;
using Handler = std::function<void(Context&)>;

// 依次执行中间件；全部 next() 到底后执行业务 handler
inline void run_middleware_chain(const std::vector<Middleware>& mws, Context& ctx,
                                 const Handler& final_handler) {
    struct Runner {
        const std::vector<Middleware>& mws;
        Context& ctx;
        const Handler& final_handler;
        size_t index = 0;

        void next() {
            if (ctx.aborted()) return;
            if (index >= mws.size()) {
                if (final_handler) final_handler(ctx);
                return;
            }
            const Middleware& mw = mws[index++];
            mw(ctx, [this] { next(); });
        }
    };
    Runner runner{mws, ctx, final_handler};
    runner.next();
}

}  // namespace nova
