#include "app.hpp"

#include <string>

#include "favicon_svg.hpp"
#include "index_html.hpp"

namespace chotolink {
namespace {

// One error shape for the whole API (REQUIREMENT.md section 5):
// { "error": { "code": "...", "message": "..." } }
crow::response json_error(int status, const char* code, const char* message) {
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

}  // namespace

crow::json::wvalue health_payload() {
  crow::json::wvalue body;
  body["status"] = "ok";
  body["service"] = "chotolink";
  return body;
}

crow::SimpleApp make_app() {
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

  // Everything else is a clean JSON 404 — never Crow's default HTML page.
  CROW_CATCHALL_ROUTE(app)([](const crow::request& /*request*/) {
    return json_error(404, "not_found", "The requested path does not exist.");
  });

  return app;
}

}  // namespace chotolink
