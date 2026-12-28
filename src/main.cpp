#include <cstdlib>
#include <exception>
#include <iostream>

#include "app.hpp"
#include "config.hpp"

int main() {
  chotolink::Config config;
  try {
    config = chotolink::load_config(
        [](const char* name) { return std::getenv(name); });
  } catch (const std::exception& error) {
    std::cerr << "chotolink: invalid configuration: " << error.what() << '\n';
    return EXIT_FAILURE;
  }

  auto app = chotolink::make_app();
  std::cout << "chotolink listening on port " << config.port << " with "
            << config.threads << " thread(s)" << std::endl;
  app.port(config.port).concurrency(config.threads).run();
  return EXIT_SUCCESS;
}
