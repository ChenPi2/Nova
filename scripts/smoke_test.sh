#!/usr/bin/env bash
# scripts/smoke_test.sh - 启动 nova 并跑一遍 REST API 端到端冒烟
# 用法: ./scripts/smoke_test.sh [binary] [port]
set -euo pipefail

BIN="${1:-./build/nova_server}"
PORT="${2:-18080}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BASE="http://127.0.0.1:${PORT}"
SECRET="smoke-test-secret"

if [[ ! -x "$BIN" ]]; then
    echo "binary not found: $BIN (先 make 或 cmake --build build)"; exit 1
fi

"$BIN" -p "$PORT" -r "$ROOT/www" -t 2 --jwt-secret "$SECRET" >/tmp/nova-smoke.log 2>&1 &
SERVER_PID=$!
cleanup() { kill "$SERVER_PID" 2>/dev/null || true; wait "$SERVER_PID" 2>/dev/null || true; }
trap cleanup EXIT

for _ in $(seq 1 50); do
    if curl -fsS "$BASE/api/v1/health" >/dev/null 2>&1; then break; fi
    sleep 0.1
done

fail() { echo "FAIL: $1"; echo "--- server log ---"; tail -40 /tmp/nova-smoke.log; exit 1; }

echo "== 1. health =="
curl -fsS "$BASE/api/v1/health" | grep -q '"status":"ok"' || fail "health"

echo "== 2. register =="
curl -fsS -o /dev/null -w '%{http_code}\n' -X POST "$BASE/api/v1/auth/register" \
    -H 'Content-Type: application/json' \
    -d '{"name":"smoke","email":"smoke@example.com","password":"secret123"}' | grep -q '^201$' \
    || fail "register"

echo "== 3. duplicate register -> 409 =="
curl -s -o /dev/null -w '%{http_code}\n' -X POST "$BASE/api/v1/auth/register" \
    -H 'Content-Type: application/json' \
    -d '{"name":"smoke","email":"smoke@example.com","password":"secret123"}' | grep -q '^409$' \
    || fail "duplicate register should be 409"

echo "== 4. login -> token =="
TOKEN=$(curl -fsS -X POST "$BASE/api/v1/auth/login" \
    -H 'Content-Type: application/json' \
    -d '{"email":"smoke@example.com","password":"secret123"}' \
    | sed -n 's/.*"token":"\([^"]*\)".*/\1/p')
[[ -n "$TOKEN" ]] || fail "login did not return token"

echo "== 5. /users/me without token -> 401 =="
curl -s -o /dev/null -w '%{http_code}\n' "$BASE/api/v1/users/me" | grep -q '^401$' || fail "401 expected"

echo "== 6. /users/me with token =="
curl -fsS "$BASE/api/v1/users/me" -H "Authorization: Bearer $TOKEN" | grep -q '"email":"smoke@example.com"' \
    || fail "me"

echo "== 7. keep-alive: 两次请求复用同一连接 =="
# 两个 URL 必须配两个 -o，否则第二个响应体会打到 stdout 冲断 -w 输出。
# num_connects: 首次为 1，复用连接时为 0 —— 这样才是真正在验证 keep-alive。
KA=$(curl -fsS -o /dev/null -o /dev/null -w '%{http_code} %{num_connects}\n' \
        "$BASE/api/v1/health" "$BASE/api/v1/health") || fail "keep-alive"
grep -q '^200 1$' <<< "$KA" || fail "keep-alive: first request failed"
grep -q '^200 0$' <<< "$KA" || fail "keep-alive: connection not reused"

echo "== 8. ETag -> 304 =="
ETAG=$(curl -sI "$BASE/" | tr -d '\r' | sed -n 's/^ETag: //p')
[[ -n "$ETAG" ]] || fail "no ETag on /"
curl -s -o /dev/null -w '%{http_code}\n' -H "If-None-Match: $ETAG" "$BASE/" | grep -q '^304$' || fail "304 expected"

echo "== 9. Range -> 206 =="
curl -s -o /dev/null -w '%{http_code}\n' -H 'Range: bytes=0-9' "$BASE/" | grep -q '^206$' || fail "206 expected"

echo "== 10. chunked 请求体 =="
curl -fsS -X PUT "$BASE/api/v1/kv/smoke?ttl=30" \
    -H 'Transfer-Encoding: chunked' --data-binary 'hello-chunked' -o /dev/null \
    || fail "chunked put"
curl -fsS "$BASE/api/v1/kv/smoke" | grep -q 'hello-chunked' || fail "kv get after chunked put"

echo "== 11. 404 =="
curl -s -o /dev/null -w '%{http_code}\n' "$BASE/api/v1/does-not-exist" | grep -q '^404$' || fail "404 expected"

echo "== 12. stats =="
curl -fsS "$BASE/api/v1/stats" | grep -q 'total_requests' || fail "stats"

echo "== 13. user store backend =="
curl -fsS "$BASE/api/v1/stats" | grep -o '"db":"[^"]*"' || fail "db field"
# 没装 MySQL / 没起服务时这里是 "db":"memory"，装好并连通则是 "db":"mysql"，两者都算通过

echo
echo "ALL SMOKE TESTS PASSED"
