/**
 * @file player/src/main.cpp
 * @brief Entry point for the zero-Qt native SideLantern player subprocess (`sidelantern-player`).
 */
#include "ipc.h"
#include "player_app.h"
#include "stream_config.h"

#if !defined(_WIN32)
  #include <csignal>
#endif
#include <cstdlib>
#include <iostream>
#include <string>

/**
 * @brief Print CLI usage information to stderr.
 *
 * @param program Executable name (`argv[0]`).
 */
static void print_usage(const char *program) {
  std::cerr << "Usage: " << program << " --ipc-stdio [--vsync] [--lang <zh-CN|en>]\n"
            << "Reads NDJSON control commands from stdin and writes NDJSON events to stdout.\n"
            << "  --vsync            Enable presentation VSync (disabled by default for lower input latency).\n"
            << "  --lang <zh-CN|en>  Override in-stream sidebar UI language (default: auto from LC_ALL/LANG).\n";
}

/**
 * @brief Process entry point enforcing `--ipc-stdio` mode so secrets are never passed via argv.
 *
 * @param argc Argument count.
 * @param argv Argument vector.
 * @return Exit status (`0` on clean exit, non-zero on error).
 */
int main(int argc, char **argv) {
#if !defined(_WIN32)
  std::signal(SIGPIPE, SIG_IGN);
#endif
  sidelantern::player::PlayerCliOptions options;
  if (!sidelantern::player::parse_player_cli_options(argc, argv, options)) {
    sidelantern::player::IpcEmitter emitter(std::cout);
    emitter.emit_error("INVALID_ARGS", options.error_message);
    return 2;
  }

  if (options.show_help) {
    print_usage(argv[0]);
    return 0;
  }

  if (!options.ipc_stdio) {
    print_usage(argv[0]);
    return 2;
  }

  const auto language = sidelantern::player::resolve_overlay_language(
    options.lang,
    std::getenv("LC_ALL"),
    std::getenv("LC_MESSAGES"),
    std::getenv("LANG")
  );
  sidelantern::player::PlayerApp app(std::cin, std::cout, options.vsync, language);
  return app.run();
}
