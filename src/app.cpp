#include "app.hpp"

#include <string>

#include "favicon_svg.hpp"
#include "index_html.hpp"
#include "links.hpp"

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

crow::response serve_embedded(std::string_view content,
                              const char* content_type) {
  crow::response response(200, std::string(content));
  response.set_header("Content-Type", content_type);
  return response;
}

crow::response create_link(LinkService& service, const std::string& base_url,
                           const crow::request& request) {
  if (request.body.size() > kMaxBodyBytes) {
    return json_error(413, "payload_too_large",
                      "Request body is too large.");
  }
  const auto body = crow::json::load(request.body);
  if (!body || body.t() != crow::json::type::Object) {
    return json_error(400, "invalid_json",
                      "Request body must be a JSON object.");
  }
  // Custom aliases and expiry dates arrive in Phase 3; reject them clearly
  // instead of silently ignoring what the client asked for.
  for (const char* field : {"alias", "expires_at"}) {
    if (body.has(field) && body[field].t() != crow::json::type::Null) {
      return json_error(
          400, "not_supported",
          std::string(field) +
              " is not supported yet; it arrives in a later phase.");
    }
  }
  if (!body.has("url") || body["url"].t() != crow::json::type::String) {
    return json_error(400, "invalid_url", "A url string is required.");
  }
  const std::string url = body["url"].s();
  if (const auto error = validate_url(url, url_host(base_url))) {
    return json_error(400, "invalid_url", *error);
  }

  const CreatedLink created = service.create_link(url);
  crow::json::wvalue payload;
  payload["code"] = created.code;
  payload["short_url"] = base_url + "/" + created.code;
  payload["url"] = created.long_url;
  payload["expires_at"] = nullptr;
  payload["created_at"] = created.created_at;
  payload["delete_token"] = created.delete_token;
  crow::response response(201, payload);
  response.set_header("Content-Type", "application/json");
  return response;
}

}  // namespace

crow::json::wvalue health_payload() {
  crow::json::wvalue body;
  body["status"] = "ok";
  body["service"] = "chotolink";
  return body;
}

crow::SimpleApp make_app(LinkService& service, std::string base_url) {
  crow::SimpleApp app;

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
          [&service, base_url](const crow::request& request) {
            try {
              return create_link(service, base_url, request);
            } catch (const std::exception&) {
              return json_error(500, "internal_error",
                                "Something went wrong creating the link.");
            }
          });

  // Short-link redirects. Exact routes above (/healthz, /favicon.svg) take
  // precedence over this parameter route in Crow's router, and reserved
  // words are never issued as codes.
  CROW_ROUTE(app, "/<string>")(
      [&service](const std::string& code) {
        try {
          const auto target = service.resolve_and_count(code);
          if (!target.has_value()) {
            return json_error(404, "not_found",
                              "This short link does not exist.");
          }
          crow::response response(302);
          response.set_header("Location", *target);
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
