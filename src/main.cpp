#include "core/auth.h"
#include "core/blockmanager.h"
#include "core/eeo_converter.h" // EEOconverter::inflate
#include "core/logger.h"
#include "core/network_enums.h"
#include "core/packet.h"
#include "core/startup.h"
#include "core/systemglue.h"
#include "core/utils.h" // to_player_name
#include "server/database_auth.h" // AuthAccount
#include "server/server.h"
#include "version.h"
#include <fstream>
#include <optional>
#include <assert.h>
#include <string.h> // strcmp

#if BUILD_CLIENT
	#include "client/client.h" // ClientStartData
	#include "gui/gui.h"
	static Gui *my_gui = nullptr;
	static ClientStartData start_data;
#endif

#ifdef __unix__
	#include <signal.h>
#endif


void unittest(int gui_test_nr);

extern BlockManager *g_blockmanager;

static bool shutdown_requested = false;
static void exit_cleanup()
{
	shutdown_requested = true;

#if BUILD_CLIENT
	if (my_gui)
		my_gui->requestShutdown();
#endif
}

#ifdef __unix__
static void sigint_handler(int signal)
{
	printf("\nmain: Received signal %i\n", signal);
	exit_cleanup();
}
#endif

static int run_client()
{
	if (!BUILD_CLIENT) {
		puts("-!- Client is not available on this build.");
		return EXIT_FAILURE;
	}

#if BUILD_CLIENT
	Gui gui;
	my_gui = &gui;
	if (!start_data.nickname.empty())
		gui.connect(start_data);
	gui.run();
	my_gui = nullptr;
#endif

	return EXIT_SUCCESS;
}

static int run_server()
{
	Server server(&shutdown_requested);
	auto t_last = std::chrono::steady_clock::now();
	while (!shutdown_requested) {
		float dtime;
		{
			// Measure precise timings
			auto t_now = std::chrono::steady_clock::now();
			dtime = std::chrono::duration<float>(t_now - t_last).count();
			t_last = t_now;
		}

		server.step(dtime);
		sleep_ms(100);
	}

	return EXIT_SUCCESS;
}

static int server_setpass(const char *username_raw, const char *password)
{
	std::string username = username_raw;
	to_player_name(username);

	DatabaseAuth auth_db;
	if (!auth_db.tryOpen("server_auth.sqlite"))
		return EXIT_FAILURE; // logged by Database::ok

	AuthAccount acc;
	if (!auth_db.load(username, &acc)) {
		puts("-!- This account is yet not registered.");
		return EXIT_FAILURE;
	}

	Auth auth;
	auth.hash(auth_db.getUniqueSalt(), password);
	acc.password = auth.output;

	auth_db.enableWAL();
	if (auth_db.save(acc)) {
		puts("--- Password changed successfully!");
		return EXIT_SUCCESS;
	}

	return EXIT_FAILURE; // logged by Database::ok
}

static int server_setrole(char *username_raw, char *role)
{
	AuthAccount::AccountLevel newlevel = AuthAccount::AL_INVALID;

	if (strcmp(role, "normal") == 0) {
		newlevel = AuthAccount::AL_REGISTERED;
	} else if (strcmp(role, "moderator") == 0) {
		newlevel = AuthAccount::AL_MODERATOR;
	} else if (strcmp(role, "admin") == 0) {
		newlevel = AuthAccount::AL_SERVER_ADMIN;
	}

	if (newlevel == AuthAccount::AL_INVALID) {
		puts("-!- Unknown role. Available: normal, moderator, admin");
		return EXIT_FAILURE;
	}

	std::string username = username_raw;
	to_player_name(username);

	DatabaseAuth auth_db;
	if (!auth_db.tryOpen("server_auth.sqlite"))
		return EXIT_FAILURE; // logged by Database::ok

	AuthAccount acc;
	if (!auth_db.load(username, &acc)) {
		puts("-!- This account is yet not registered.");
		return EXIT_FAILURE;
	}

	auth_db.enableWAL();
	acc.level = newlevel;
	if (auth_db.save(acc)) {
		puts("--- Role changed successfully!");
		return EXIT_SUCCESS;
	}

	return EXIT_FAILURE; // logged by Database::ok
}


namespace {

class DummyProcessor : public PacketProcessor {
public:
	void processPacket(peer_t peer_id, Packet &pkt) override
	{
		response.~Packet();
		new (&response) Packet(&pkt);
	}
	Packet response;
};

} // namespace

static int check_is_up(const char *address)
{
	DummyProcessor proc;

	Connection con(Connection::TYPE_CLIENT, "PROBE");
	con.connect(address);
	con.listenAsync(proc);

	for (int i = 0; con.getPeerIDs(nullptr) == 0; ++i) {
		// Up to 5 s (in case of slow DNS)
		if (i == 50) {
			fprintf(stderr, "Cannot reach server.\n");
			return 31;
		}
		sleep_ms(100);
	}

	// Connected
	{
		Packet pkt;
		pkt.write(Packet2Server::Quack);
		con.send(0, 0, pkt);
	}

	for (int i = 0; proc.response.size() == 0; ++i) {
		if (i == 20) {
			fprintf(stderr, "No response to request.\n");
			return 32;
		}
		sleep_ms(100);
	}

	// Process server reply
	Packet &pkt = proc.response;
	bool is_ok = false;
	Packet2Client reply;
	u16 proto_min, proto_max, online;
	try {
		pkt.read(reply);
		pkt.read(proto_min);
		pkt.read(proto_max);
		pkt.read(online);

		is_ok = (reply == Packet2Client::Quack);
	} catch (std::out_of_range &e) {}

	if (!is_ok) {
		fprintf(stderr, "Unexpected reply. size=%zu\n", pkt.size());
		return 33;
	}

	printf("> PROTOCOL_VERSION_MIN = %d\n", proto_min);
	printf("> PROTOCOL_VERSION_MAX = %d\n", proto_max);
	printf("> players_online       = %d\n", online);
	return EXIT_SUCCESS;
}

static bool try_get_password_from_file(const char *arg, std::string &out)
{
	if (arg[0] != '@') {
		puts("--- Using command-line provided plaintext password");
		out = arg;
		return true;
	}
	puts("--- Using password provided by file");

	arg++;
	std::ifstream is(arg);
	if (!is.good()) {
		fprintf(stderr, "-!- File \"%s\" not found.\n", arg);
		return false;
	}

	std::string line;
	std::getline(is, line);
	if (line.empty()) {
		fprintf(stderr, "-!- First line of file is empty.\n");
		return false;
	}

	out = strtrim(line);
	return true;
}

// -------------- Argument parsing --------------

static bool next_arg(char **&argv, bool required)
{
	assert(*argv);

	if (0) {
	error_exit:
		fprintf(stderr, "-!- Insufficient arguments after '%s'\n", *argv);
		exit(EXIT_FAILURE);
	}

	if (!argv[1]) {
		if (required)
			goto error_exit;
		return false;
	}
	if (argv[1][0] == '\0') {
		if (required)
			goto error_exit;

		argv++;
		return false;
	}

	argv++;
	return true;
}

static void mark_handled(char **argv, int count)
{
	while (count --> 0)
		argv[0 - count][0] = '\0';
}

CommandLineOptions g_cli_options;

static void parse_options(int argc, char *argv[])
{
	for (int i = 0; i < (argc - 1); ++i) {
		next_arg(argv, false); // Also skips the executable name

		if (strcmp(*argv, "--vsync") == 0) {
			next_arg(argv, true);
			int64_t ival;
			if (string2int64(*argv, &ival))
				g_cli_options.vsync = ival;
			mark_handled(argv, 2);
			continue;
		}
		if (strcmp(*argv, "--fps-max") == 0) {
			next_arg(argv, true);
			int64_t ival;
			if (string2int64(*argv, &ival))
				g_cli_options.fps_max = ival;
			mark_handled(argv, 2);
			continue;
		}
		if (strcmp(*argv, "--driver") == 0) {
			next_arg(argv, true);
			g_cli_options.video_driver = *argv;
			mark_handled(argv, 2);
			continue;
		}
		if (strcmp(*argv, "--logger") == 0) {
			next_arg(argv, true);
			Logger::applyOverrides(*argv);
			mark_handled(argv, 2);
			continue;
		}
	}
}

/// @return Exit status code
static int parse_action(int argc, char *argv[])
{
	enum Action {
		A_VERSION,
		A_UNITTEST,
		A_DECOMPRESS,
		A_RUN_SERVER,
		A_SETPASS,
		A_SETROLE,
		A_RUN_CLIENT,
		A_IS_UP,
		A_UNKNOWN,
	} action = BUILD_CLIENT ? A_RUN_CLIENT : A_RUN_SERVER;

	struct ActionDef {
		int min_args;
		const char *arg;
		Action a;
	} all_actions[] {
		{ 0, "--version",    A_VERSION },
		{ 0, "--unittest",   A_UNITTEST },
		{ 1, "--decompress", A_DECOMPRESS},
		{ 0, "--server",     A_RUN_SERVER },
		{ 2, "--setpass",    A_SETPASS },
		{ 2, "--setrole",    A_SETROLE },
		{ 2, "--go",         A_RUN_CLIENT },
		{ 1, "--is-up",      A_IS_UP },

		{ 0, nullptr, A_UNKNOWN }, // terminator  \.(=.=)
	};

	char **action_argv = nullptr;
	for (int i = 0; i < (argc - 1); ++i) {
		next_arg(argv, false); // Also skips the executable name

		bool handled = false;
		for (ActionDef *def = all_actions; def->arg; ++def) {
			if (strcmp(*argv, def->arg) != 0)
				continue;

			if (action_argv) {
				fprintf(stderr, "-!- Cannot decide between actions '%s' and '%s'.\n",
					action_argv[-1], *argv
				);
				return EXIT_FAILURE;
			}

			action_argv = argv + 1;
			for (int n = 0; n < def->min_args; ++n)
				next_arg(argv, true);

			action = def->a;
			handled = true;
			break;
		}

		if (!handled && strstr(*argv, "--") == *argv)
			fprintf(stderr, "-!- Ignoring unknown argument: %s\n", *argv);
	}

	if (action_argv) {
		argc = argc - (action_argv - argv);
		argv = action_argv;
	}

	switch (action) {
	case A_VERSION:
		puts(VERSION_STRING);
		return EXIT_SUCCESS;

	case A_UNITTEST:
		{
			// Depends on BlockManager and ENet
			int64_t gui_test_nr = -1;
			if (*argv)
				string2int64(*argv, &gui_test_nr);
			unittest(gui_test_nr);
		}
		return EXIT_SUCCESS;

	case A_DECOMPRESS:
		next_arg(argv, true);
		try {
			EEOconverter::inflate(*argv);
			return EXIT_SUCCESS;
		} catch (std::runtime_error &e) {
			fprintf(stderr, "%s\n", e.what());
		}
		return EXIT_FAILURE;

	case A_RUN_SERVER:
		// Dedicated server
		return run_server();

	case A_SETPASS:
		{
			std::string pass;
			bool ok = try_get_password_from_file(argv[1], pass);
			if (!ok)
				return EXIT_FAILURE;
			return server_setpass(argv[0], pass.c_str());
		}

	case A_SETROLE:
		return server_setrole(argv[0], argv[1]);

	case A_RUN_CLIENT:
#if BUILD_CLIENT
		if (action_argv) { // explicit arguments
			start_data.nickname = argv[0];

			bool ok = try_get_password_from_file(argv[1], start_data.password);
			if (!ok)
				return EXIT_FAILURE;

			argv += 1;
			// Optional WORLD_ID
			if (next_arg(argv, false))
				start_data.world_id = argv[0];
			// else: empty
		}
#endif

		// Login to server
		return run_client();

	case A_IS_UP:
		return check_is_up(argv[0]);

	case A_UNKNOWN:
		break;
	}

	puts("-!- Unknown command line option.");
	return EXIT_FAILURE;
}

static int parse_args(int argc, char *argv[])
{
	if (argc < 2)
		return BUILD_CLIENT ? run_client() : run_server();

	parse_options(argc, argv);

	return parse_action(argc, argv);
}

int main(int argc, char *argv[])
{
	atexit(exit_cleanup);
	time_t timestamp = time(nullptr);
	srand(timestamp);

#ifdef __unix__
	struct sigaction act;
	memset(&act, 1, sizeof(act));
	act.sa_handler = sigint_handler;
	sigaction(SIGINT, &act, NULL);
	sigaction(SIGTERM, &act, NULL);
#endif

	Logger::doLogStartup();

	change_working_dir();

	// Used by Gui, Client and Unittests but not Server.
	g_blockmanager = new BlockManager();

	EEOconverter::setup_paths();

	int status = parse_args(argc, argv);

	delete g_blockmanager;

	return status;
}
