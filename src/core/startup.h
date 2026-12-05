#pragma once

#include <optional>
#include <string>

struct CommandLineOptions {
	std::optional<bool> vsync;
	std::optional<int> fps_max;
	std::string video_driver;
};

extern CommandLineOptions g_cli_options;
