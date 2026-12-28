#pragma once

#include <crow.h>

namespace chotolink {

// The /healthz payload, kept separate from the route so it is unit-testable.
crow::json::wvalue health_payload();

// Builds the Crow application with every route registered. Phase 1 serves
// the placeholder home page, the favicon, /healthz, and a JSON 404 for
// everything else. Link creation and redirects arrive in Phase 2.
crow::SimpleApp make_app();

}  // namespace chotolink
