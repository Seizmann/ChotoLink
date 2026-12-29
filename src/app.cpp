#include "app.hpp"

#include <ctime>
#include <memory>
#include <string>

#include "favicon_svg.hpp"
#include "index_html.hpp"
#include "links.hpp"
#include "rate_limit.hpp"

namespace chotolink {
namespace {

// Request bodies are capped (REQUIREMENT.md section 9); a create request is
// a single URL, so 16 KB is generous.
constexpr std::size_t kMaxBodyBytes = 16 * 1024;

// One error shape for the whole API (REQUIREMENT.md section 5):
// { "error": { "code": "...", "message": "..." } }
crow::response json_error(int status, const char* code,
                          const std::string& message) {
  crow::json::wvalue body;
  body["error"]["code"] = code;
  body["error"]["message"] = message;
  crow::response response(status, body);
  response.set_header("Content-Type", "application/json");
  return response;
}

crow::response rate_limited(const RateLimitDecision& decision) {
  crow::response response = json_error(
      429, "rate_limited",
      "Too many requests. Please wait a moment and try again.");
  response.set_header("Retry-After",
                      std::to_string(decision.retry_after_seconds));
  return response;
}

crow::response serve_embedded(std::string_view content,
                              const char* content_type) {
  crow::response response(200, std::string(content));
  response.set_header("Content-Type", content_type);
  return response;
}

// Friendly page for a human following a dead short link (REQUIREMENT.md
// section 4); API clients still get the JSON error shape.
crow::response friendly_page(int status, const std::string& heading,
                             const std::string& message) {
  const std::string html =
      "<!DOCTYPE html><html lang=\"en\"><head><meta charset=\"utf-8\">"
      "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">"
      "<title>" +
      heading +
      " — ChotoLink</title><link rel=\"icon\" href=\"/favicon.svg\">"
      "<style>body{margin:0;min-height:100svh;display:flex;flex-direction:"
      "column;align-items:center;justify-content:center;gap:1rem;padding:2rem;"
      "background:#171310;color:#faf6ef;font-family:Inter,-apple-system,"
      "\"Segoe UI\",Roboto,sans-serif;text-align:center}"
      "body::before{content:\"\";position:fixed;inset:0 0 auto 0;height:6px;"
      "background:#ff5c33}h1{font-size:2rem;margin:0}p{color:#a89a87;margin:0}"
      "a{color:#ff5c33;font-weight:700;text-decoration:none}</style></head>"
      "<body><h1>" +
      heading + "</h1><p>" + message +
      "</p><a href=\"/\">Make a new short link</a></body></html>";
  crow::response response(status, html);
  response.set_header("Content-Type", "text/html; charset=utf-8");
  return response;
}

bool wants_html(const crow::request& request) {
  return request.get_header_value("Accept").find("text/html") !=
         std::string::npos;
}

std::int64_t now_epoch() {
  return static_cast<std::int64_t>(std::time(nullptr));
}

crow::response create_link(LinkService& service, const AppOptions& options,
                           RateLimiter& limiter,
                           const crow::request& request) {
  const auto decision =
      limiter.allow(client_ip(request, options.trust_proxy), now_epoch());
  if (!decision.allowed) {
    return rate_limited(decision);
  }
  if (request.body.size() > kMaxBodyBytes) {
    return json_error(413, "payload_too_large",
                      "Request body is too large.");
  }
  const auto body = crow::json::load(request.body);
  if (!body || body.t() != crow::json::type::Object) {
    return json_error(400, "invalid_json",
                      "Request body must be a JSON object.");
  }
  if (!body.has("url") || body["url"].t() != crow::json::type::String) {
    return json_error(400, "invalid_url", "A url string is required.");
  }
  const std::string url = body["url"].s();
  if (const auto error = validate_url(url, url_host(options.base_url))) {
    return json_error(400, "invalid_url", *error);
  }

  std::optional<std::string> alias;
  if (body.has("alias") && body["alias"].t() != crow::json::type::Null) {
    if (body["alias"].t() != crow::json::type::String) {
      return json_error(400, "invalid_alias", "Alias must be a string.");
    }
    std::string normalized;
    const std::string alias_input = body["alias"].s();
    if (const auto error = validate_alias(alias_input, normalized)) {
      return json_error(400, "invalid_alias", *error);
    }
    alias = normalized;
  }

  std::optional<std::string> expires_at;
  if (body.has("expires_at") &&
      body["expires_at"].t() != crow::json::type::Null) {
    if (body["expires_at"].t() != crow::json::type::String) {
      return json_error(400, "invalid_expiry",
                        "expires_at must be an ISO 8601 string.");
    }
    const std::string expiry_input = body["expires_at"].s();
    const auto parsed = parse_iso8601(expiry_input);
    if (!parsed.has_value()) {
      return json_error(
          400, "invalid_expiry",
          "expires_at must be an ISO 8601 timestamp, e.g. "
          "2027-01-31T00:00:00Z.");
    }
    if (*parsed <= now_epoch()) {
      return json_error(400, "invalid_expiry",
                        "Expiry must be in the future.");
    }
    expires_at = iso_now_utc(*parsed);  // Normalized to UTC.
  }

  const CreateResult result = service.create_link(url, alias, expires_at);
  if (result.alias_taken) {
    return json_error(409, "alias_taken",
                      "That alias is already taken. Please choose another.");
  }
  const CreatedLink& created = *result.link;
  crow::json::wvalue payload;
  payload["code"] = created.code;
  payload["short_url"] = options.base_url + "/" + created.code;
  payload["url"] = created.long_url;
  if (created.expires_at.has_value()) {
    payload["expires_at"] = *created.expires_at;
  } else {
    payload["expires_at"] = nullptr;
  }
  payload["created_at"] = created.created_at;
  payload["delete_token"] = created.delete_token;
  crow::response response(201, payload);
  response.set_header("Content-Type", "application/json");
  return response;
}

crow::response link_stats(LinkService& service, const AppOptions& options,
                          RateLimiter& limiter,
                          const crow::request& request,
                          const std::string& code) {
  const auto decision =
      limiter.allow(client_ip(request, options.trust_proxy), now_epoch());
  if (!decision.allowed) {
    return rate_limited(decision);
  }
  const auto stats = service.stats(code);
  if (!stats.has_value()) {
    return json_error(404, "not_found", "This short link does not exist.");
  }
  crow::json::wvalue payload;
  payload["code"] = stats->code;
  payload["url"] = stats->long_url;
  payload["total_clicks"] = stats->total_clicks;
  payload["created_at"] = stats->created_at;
  if (stats->expires_at.has_value()) {
    payload["expires_at"] = *stats->expires_at;
  } else {
    payload["expires_at"] = nullptr;
  }
  if (stats->last_clicked_at.has_value()) {
    payload["last_clicked_at"] = *stats->last_clicked_at;
  } else {
    payload["last_clicked_at"] = nullptr;
  }
  crow::json::wvalue days;
  for (std::size_t i = 0; i < stats->clicks_last_7_days.size(); ++i) {
    days[i]["day"] = stats->clicks_last_7_days[i].day;
    days[i]["clicks"] = stats->clicks_last_7_days[i].clicks;
  }
  payload["clicks_last_7_days"] = std::move(days);
  crow::response response(200, payload);
  response.set_header("Content-Type", "application/json");
  return response;
}

crow::response delete_link(LinkService& service, const AppOptions& options,
                           RateLimiter& limiter,
                           const crow::request& request,
                           const std::string& code) {
  const auto decision =
      limiter.allow(client_ip(request, options.trust_proxy), now_epoch());
  if (!decision.allowed) {
    return rate_limited(decision);
  }
  // The delete token travels in a header, never in the URL, so it cannot
  // end up in access logs or browser history.
  const std::string token = request.get_header_value("X-Delete-Token");
  switch (service.delete_link(code, token)) {
    case DeleteStatus::kDeleted:
      return crow::response(204);
    case DeleteStatus::kNotFound:
      return json_error(404, "not_found", "This short link does not exist.");
    case DeleteStatus::kForbidden:
      return json_error(
          403, "forbidden",
          "A valid delete token is required (X-Delete-Token header).");
  }
  return json_error(500, "internal_error", "Something went wrong.");
}

}  // namespace

crow::json::wvalue health_payload() {
  crow::json::wvalue body;
  body["status"] = "ok";
  body["service"] = "chotolink";
  return body;
}

std::string client_ip(const crow::request& request, bool trust_proxy) {
  if (trust_proxy) {
    const std::string cf = request.get_header_value("CF-Connecting-IP");
    if (!cf.empty()) {
      return cf;
    }
    const std::string forwarded = request.get_header_value("X-Forwarded-For");
    if (!forwarded.empty()) {
      // First entry is the original client.
      const auto comma = forwarded.find(',');
      std::string first = forwarded.substr(0, comma);
      const auto start = first.find_first_not_of(" \t");
      const auto end = first.find_last_not_of(" \t");
      if (start != std::string::npos) {
        return first.substr(start, end - start + 1);
      }
    }
  }
  return request.remote_ip_address.empty() ? "unknown"
                                           : request.remote_ip_address;
}

crow::SimpleApp make_app(LinkService& service, AppOptions options) {
  crow::SimpleApp app;
  auto create_limiter = std::make_shared<RateLimiter>(options.create_rate_limit);
  auto stats_limiter = std::make_shared<RateLimiter>(options.stats_rate_limit);

  CROW_ROUTE(app, "/healthz")([] {
    crow::response response(200, health_payload());
    response.set_header("Content-Type", "application/json");
    return response;
  });

  CROW_ROUTE(app, "/")([] {
    return serve_embedded(embedded::kIndexHtml, "text/html; charset=utf-8");
  });

  CROW_ROUTE(app, "/favicon.svg")([] {
    return serve_embedded(embedded::kFaviconSvg, "image/svg+xml");
  });

  CROW_ROUTE(app, "/api/links")
      .methods(crow::HTTPMethod::POST)(
          [&service, options, create_limiter](const crow::request& request) {
            try {
              return create_link(service, options, *create_limiter, request);
            } catch (const std::exception&) {
              return json_error(500, "internal_error",
                                "Something went wrong creating the link.");
            }
          });

  CROW_ROUTE(app, "/api/links/<string>/stats")(
      [&service, options, stats_limiter](const crow::request& request,
                                         const std::string& code) {
        try {
          return link_stats(service, options, *stats_limiter, request, code);
        } catch (const std::exception&) {
          return json_error(500, "internal_error",
                            "Something went wrong reading the stats.");
        }
      });

  CROW_ROUTE(app, "/api/links/<string>")
      .methods(crow::HTTPMethod::DELETE)(
          [&service, options, stats_limiter](const crow::request& request,
                                             const std::string& code) {
            try {
              return delete_link(service, options, *stats_limiter, request,
                                 code);
            } catch (const std::exception&) {
              return json_error(500, "internal_error",
                                "Something went wrong deleting the link.");
            }
          });

  // Short-link redirects. Exact routes above (/healthz, /favicon.svg) take
  // precedence over this parameter route in Crow's router, and reserved
  // words are never issued as codes or aliases.
  CROW_ROUTE(app, "/<string>")(
      [&service](const crow::request& request, const std::string& code) {
        try {
          const ResolveResult result = service.resolve_and_count(code);
          if (result.status == ResolveStatus::kNotFound) {
            if (wants_html(request)) {
              return friendly_page(
                  404, "This short link does not exist",
                  "It may have been deleted, or the address has a typo.");
            }
            return json_error(404, "not_found",
                              "This short link does not exist.");
          }
          if (result.status == ResolveStatus::kExpired) {
            if (wants_html(request)) {
              return friendly_page(410, "This link has expired",
                                   "The owner set an expiry date, and it "
                                   "has passed.");
            }
            return json_error(410, "expired", "This link has expired.");
          }
          crow::response response(302);
          response.set_header("Location", result.long_url);
          // 302, not 301, so clicks keep being counted and links stay
          // deletable/expirable (REQUIREMENT.md section 8).
          response.set_header("Cache-Control", "no-store");
          return response;
        } catch (const std::exception&) {
          return json_error(500, "internal_error",
                            "Something went wrong resolving the link.");
        }
      });

  // Everything else is a clean JSON 404 — never Crow's default HTML page.
  CROW_CATCHALL_ROUTE(app)([](const crow::request& /*request*/) {
    return json_error(404, "not_found", "The requested path does not exist.");
  });

  return app;
}

}  // namespace chotolink
