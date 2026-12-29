#pragma once

#include <crow.h>

#include <string>

#include "service.hpp"

namespace chotolink {

// The /healthz payload, kept separate from the route so it is unit-testable.
crow::json::wvalue health_payload();

// Builds the Crow application with every route registered: the home page,
// /favicon.svg, /healthz, POST /api/links, GET /{code} redirects, and a
// JSON 404 for everything else. `base_url` is the public base used to
// build short_url values (no trailing slash).
crow::SimpleApp make_app(LinkService& service, std::string base_url);

}  // namespace chotolink
