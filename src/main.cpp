#include <pthread.h>
#include <signal.h>

#include <cstdlib>
#include <exception>
#include <iostream>

#include "app.hpp"
#include "config.hpp"
#include "service.hpp"
#include "store.hpp"

int main() {
  // Block SIGINT/SIGTERM in every thread and wait for one explicitly below,
  // so shutdown is graceful: the server stops, then the final batched-click
  // flush runs before exit. (Crow's built-in signal handling did not stop
  // the server reliably in our testing — the process died by the signal
  // with exit code 143 and the flush never ran.)
  sigset_t signals;
  sigemptyset(&signals);
  sigaddset(&signals, SIGINT);
  sigaddset(&signals, SIGTERM);
  pthread_sigmask(SIG_BLOCK, &signals, nullptr);

  chotolink::Config config;
  try {
    config = chotolink::load_config(
        [](const char* name) { return std::getenv(name); });
  } catch (const std::exception& error) {
    std::cerr << "chotolink: invalid configuration: " << error.what() << '\n';
    return EXIT_FAILURE;
  }

  try {
    chotolink::Store store(config.db_path);
    chotolink::LinkService service(store);
    service.start_flusher();

    auto app = chotolink::make_app(
        service, chotolink::AppOptions{config.base_url,
                                       config.create_rate_limit,
                                       config.stats_rate_limit,
                                       config.trust_proxy});
    app.port(config.port).concurrency(config.threads);
    auto running = app.run_async();

    std::cout << "chotolink listening on port " << config.port << " with "
              << config.threads << " thread(s), database " << config.db_path
              << ", base URL " << config.base_url << std::endl;

    int received = 0;
    sigwait(&signals, &received);
    std::cout << "chotolink shutting down (signal " << received << ")"
              << std::endl;
    app.stop();
    running.wait();

    // Final batched-click flush on graceful shutdown.
    service.stop_flusher();
  } catch (const std::exception& error) {
    std::cerr << "chotolink: " << error.what() << '\n';
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}
