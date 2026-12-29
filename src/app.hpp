#pragma once

#include <crow.h>

#include <string>

#include "service.hpp"

namespace chotolink {

// The /healthz payload, kept separate from the route so it is unit-testable.
crow::json::wvalue health_payload();

struct AppOptions {
  // Public base used to build short_url values (no trailing slash).
  std::string base_url = "http://localhost:8080";
  // Per-IP budgets per minute (REQUIREMENT.md section 9): link creation,
  // and one shared budget for stats + delete.
  unsigned create_rate_limit = 10;
  unsigned stats_rate_limit = 60;
  // Read the client IP from CF-Connecting-IP / X-Forwarded-For. Only safe
  // behind a trusted proxy (Cloudflare Tunnel); off by default.
  bool trust_proxy = false;
};

// The client IP used as the rate-limit key: the direct remote address, or
// the proxy headers when trust_proxy is on.
std::string client_ip(const crow::request& request, bool trust_proxy);

// Builds the Crow application with every route registered: the home page,
// /favicon.svg, /healthz, POST /api/links, GET /api/links/{code}/stats,
// DELETE /api/links/{code}, GET /{code} redirects, and a JSON 404 for
// everything else.
crow::SimpleApp make_app(LinkService& service, AppOptions options);

}  // namespace chotolink
