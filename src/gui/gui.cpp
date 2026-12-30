#include "gui.h"
#include "client/client.h"
#include "client/clientmedia.h"
#include "server/server.h"
#include "core/blockmanager.h"
#include "core/logger.h"
#include "core/macros.h"
#include "core/profiler.h"
#include "core/startup.h"
#include "guilayout/guilayout_irrlicht.h"
#include "guiscript.h"
#include <chrono>
#include <fstream>
#include <optional>
#include <assert.h>
// Scene handlers
#include "connect.h"
#include "register.h"
#include "loading.h"
#include "lobby.h"
#include "gameplay/gameplay.h"
#include "version.h"
// Irrlicht includes
#include <irrlicht.h>
#include <IGUIEnvironment.h>
#include <IGUIFont.h>
#include <IGUISkin.h>
#include <ISceneManager.h>
#include <IVideoDriver.h>
// Irrlicht, shader-specific
#include <IGPUProgrammingServices.h>
#include <IMaterialRendererServices.h>
#include <IShaderConstantSetCallBack.h>
#include <irrPtr.h>

static Logger logger("Gui", LL_WARN);

Gui::Gui()
{
	window_size = core::dimension2du(1000, 600);

	SIrrlichtCreationParameters params;
	params.ApplicationName = APPLICATION_NAME;
	params.DriverType = video::EDT_OPENGL;
	params.OGLES2ShaderPath = "./irr-shaders/"; // take from IrrlichtMt
	params.Vsync = true;
	//params.AntiAlias = 32; -- only does something on Windows?
	params.WindowSize = window_size;
	params.Stencilbuffer = false;
	params.EventReceiver = this;
	params.WindowResizable = 1; // Haiku (SDL2) does not like = 2

	{
		// Overwrites

		if (g_cli_options.vsync)
			params.Vsync = *g_cli_options.vsync;

		const std::string &driver = g_cli_options.video_driver;
		if (!driver.empty()) {
			if (driver == "opengl")
				params.DriverType = video::EDT_OPENGL;
			else if (driver == "opengl3")
				params.DriverType = video::EDT_OPENGL3;
			else if (driver == "gles2")
				params.DriverType = video::EDT_OGLES2;
			else
				logger(LL_WARN, "Unknown driver '%s'", driver.c_str());
		}
	}


	m_device = createDeviceEx(params);

	ASSERT_FORCED(m_device, "Failed to initialize driver");

	scenemgr = m_device->getSceneManager();
	guienv = m_device->getGUIEnvironment();
	driver = m_device->getVideoDriver();
	layout = new guilayout::Table();

	{
		// Styling
		font = guienv->getFont("assets/fonts/DejaVuSans_15pt.png");
		ASSERT_FORCED(font, "Cannot load font");

		gui::IGUISkin *skin = guienv->getSkin();
		skin->setFont(font);

		skin->setColor(gui::EGDC_HIGH_LIGHT, 0xFF3344EE); // text highlight
		skin->setColor(gui::EGDC_EDITABLE, 0xFFDDDDDD); // edit box bg
		skin->setColor(gui::EGDC_FOCUSED_EDITABLE, 0xFFBBDDFF); // edit box bg
		skin->setColor(gui::EGDC_BUTTON_TEXT, 0xFF000000);
		skin->setColor(gui::EGDC_3D_DARK_SHADOW, 0xDD999999); // button bottom/right
		skin->setColor(gui::EGDC_3D_HIGH_LIGHT, 0xDDEEEEEE); // button top/left & list background
		skin->setColor(gui::EGDC_3D_SHADOW, 0xDD666666); // button 2nd level bottom/right
		skin->setColor(gui::EGDC_3D_FACE, 0xDDCCCCCC); // button face (interpolated)
		skin->setColor(gui::EGDC_TOOLTIP_BACKGROUND, 0xCCFFFFCC);

		skin->setSize(gui::EGDS_SCROLLBAR_SIZE, 24);
		// Input boxes and tooltip padding
		skin->setSize(gui::EGDS_TEXT_DISTANCE_X, 3);
		skin->setSize(gui::EGDS_TEXT_DISTANCE_Y, 3);
	}

	{
		// Scene handler registration
		registerHandler(SceneHandlerType::Connect, new SceneConnect());
		registerHandler(SceneHandlerType::Loading, new SceneLoading());
		registerHandler(SceneHandlerType::Register, new SceneRegister());
		registerHandler(SceneHandlerType::Lobby, new SceneLobby());
		registerHandler(SceneHandlerType::Gameplay, new SceneGameplay());
	}

	m_scenetype = SceneHandlerType::Connect;
	m_scenetype_next = SceneHandlerType::CTRL_RENEW;

	ASSERT_FORCED(g_blockmanager, "Missing BlockManager");

	m_initialized = true;
}

Gui::~Gui()
{
	// Avoid double-frees caused by callback chains
	setEventTarget(nullptr);

	delete m_client;
	delete m_server;
	delete layout;

	for (auto it : m_handlers)
		delete it.second;
	m_handlers.clear();

	m_device->drop();
}

// -------------- Public members -------------

void Gui::run()
{
	setWindowTitle();
	getHandler(m_scenetype)->OnOpen();

	auto get_time = []() {
		return std::chrono::steady_clock::now();
	};

	auto t_last = get_time();

	const float fixed_dtime_target = g_cli_options.fps_max
		? 1.0f / *g_cli_options.fps_max
		: 0.0f;

	constexpr float SERVER_TICK = 0.1f;
	float server_tick_bank = 0;
	while (m_device->run() && m_scenetype_next != SceneHandlerType::CTRL_QUIT) {
		float dtime;
		{
			// Measure precise timings
			auto t_now = get_time();
			dtime = std::chrono::duration<float>(t_now - t_last).count();
			t_last = t_now;
		}

		if (m_pending_disconnect) {
			unloadShaders();

			if (m_client) {
				delete m_client;
				m_client = nullptr;
			}
			if (m_server) {
				delete m_server;
				m_server = nullptr;
			}

			// restore for reconnect
			delete g_blockmanager;
			g_blockmanager = new BlockManager();

			m_pending_disconnect = false;
		}

		if (m_client) {
			m_shader_time += dtime;
			m_client->step(dtime);
		}
		if (m_server) {
			server_tick_bank += dtime;
			if (server_tick_bank >= SERVER_TICK) {
				m_server->step(server_tick_bank);
				server_tick_bank = 0;
			}
		}

		bool is_new_screen = (m_scenetype_next != m_scenetype);

		auto screensize = driver->getScreenSize();
		if (screensize != window_size) {
			is_new_screen = true;
			window_size = screensize;
			logger(LL_DEBUG, "Screen size: (%d, %d)",
				screensize.Width, screensize.Height
			);
		}

		if (is_new_screen) {
			logger(LL_DEBUG, "Change screen: %d -> %d",
				(int)m_scenetype, (int)m_scenetype_next
			);

			// Clear GUI elements
			scenemgr->clear();
			guienv->clear();
			layout->clear();
		}

		if (m_scenetype_next == SceneHandlerType::CTRL_RENEW) {
			m_scenetype_next = m_scenetype;
		} else if (m_scenetype_next != m_scenetype) {
			// Substitutes for the constructors that do not allow access to "Gui *"
			getHandler(m_scenetype)->OnClose();
			m_scenetype = m_scenetype_next;
			getHandler(m_scenetype)->OnOpen();
			setWindowTitle();
		}

		driver->beginScene(true, true, video::SColor(0xFF000000));

		static Profiler profiler("GUI Render");
		ScopeProfiler sp(profiler);

		auto handler = getHandler(m_scenetype);

		if (is_new_screen) {
			handler->draw();
			layout->start(
				{0, 0, (s16)window_size.Width, (s16)window_size.Height}
			);
		}

		handler->step(dtime);
		scenemgr->drawAll();
		guienv->drawAll();

		if (m_show_debug) {
			guilayout::IGUIElementWrapper::draw_wireframe(layout, m_device, 0xFFFF0000);

			if (script)
				script->drawHUDElementsDebug(m_device);
		}

		drawFPS(dtime);
		drawPopup(dtime);

		driver->endScene();

		if (fixed_dtime_target) {
			auto t_now = get_time();
			float delay = fixed_dtime_target -
				std::chrono::duration<float>(t_now - t_last).count();
			if (delay > 0.0f) {
				sleep_ms(delay * 1000.0f + 0.5f);
				if (0) printf("%.5f\n", delay);
			}
		}
	}

	getHandler(m_scenetype)->OnClose();
	scenemgr->clear();
	guienv->clear();

	logger(LL_PRINT, "Terminated properly.");
}


bool Gui::OnEvent(const SEvent &event)
{
	static Logger irrlog("Irr", LL_INFO);
	static const LogLevel IRR_TO_OE[ELL_NONE] = { LL_DEBUG, LL_INFO, LL_WARN, LL_ERROR };

	switch (event.EventType) {
		case EET_LOG_TEXT_EVENT:
			irrlog(IRR_TO_OE[event.LogEvent.Level], "%s", event.LogEvent.Text);
			return true;
		default:
			break;
	}

	if (!m_initialized || m_handlers.empty())
		return false;

	if (event.EventType == EET_KEY_INPUT_EVENT) {
		if (event.KeyInput.Key == KEY_F1 && event.KeyInput.PressedDown) {
			m_show_debug ^= true;
		}
	}

	return getHandler(m_scenetype)->OnEvent(event);
}

bool Gui::OnEvent(GameEvent &e)
{
	if (!m_initialized)
		return false;

	using E = GameEvent::C2G_Enum;
	switch (e.type_c2g) {
		case E::C2G_DISCONNECT:
			disconnect();
			showPopupText("Disconnected from the server");
			return true;
		case E::C2G_INIT_SHADERS:
			initializeShaders();
			return true;
		case E::C2G_SIGNED_IN:
			{
				auto scene = (SceneConnect *)getHandler(SceneHandlerType::Connect);
				if (scene)
					scene->recordLogin(m_client->getStartData());
			}
			return true;
		case E::C2G_CHANGE_PASS:
			setNextScene(SceneHandlerType::Lobby);
			return true;
		case E::C2G_JOIN:
			setNextScene(SceneHandlerType::Gameplay);
			return true;
		case E::C2G_LEAVE:
			setNextScene(SceneHandlerType::Lobby);
			return true;
		case E::C2G_DIALOG:
			showPopupText(*e.text);
			break;
		default: break;
	}

	return getHandler(m_scenetype)->OnEvent(e);
}


void Gui::registerHandler(SceneHandlerType type, SceneHandler *handler)
{
	ASSERT_FORCED(m_handlers.find(type) == m_handlers.end(), "Already registered");

	m_handlers.insert({type, handler});
	handler->m_gui = this;
}

SceneHandler *Gui::getHandler(SceneHandlerType type)
{
	auto it = m_handlers.find(type);
	ASSERT_FORCED(it != m_handlers.end(), "Unknown handler");
	return it->second;
}

void Gui::setNextScene(SceneHandlerType type)
{
	logger(LL_DEBUG, "%s: %d", __func__, (int)type);
	if (type == m_scenetype)
		type = SceneHandlerType::CTRL_RENEW;
	m_scenetype_next = type;
}


void Gui::setWindowTitle()
{
	core::stringw title;
	{
		core::stringc appver;
		appver.append(APPLICATION_NAME)
			.append(" ")
			.append(VERSION_STRING);

		core::multibyteToWString(title, appver);
	}
	auto it = m_handlers.find(m_scenetype);
	if (it != m_handlers.end()) {
		title.append(L" - ");
		title.append(it->second->m_scene_name);
	}

	m_device->setWindowCaption(title.c_str());
}

io::IFileSystem *Gui::getFileSystem()
{
	return m_device->getFileSystem();
}

gui::ICursorControl *Gui::getCursorControl()
{
	return m_device->getCursorControl();
}

void Gui::setSceneFromClientState()
{
	ClientState state = ClientState::None;
	if (m_client)
		state = m_client->getState();

	switch (state) {
	case ClientState::None:
		return;
	case ClientState::Register:
		setNextScene(SceneHandlerType::Register);
		break;
	case ClientState::LobbyIdle:
		setNextScene(SceneHandlerType::Lobby);
		break;
	case ClientState::WorldPlay:
		setNextScene(SceneHandlerType::Gameplay);
		break;
	case ClientState::Connected:
	case ClientState::MediaDownload:
	case ClientState::WorldJoin:
		return; // in-between states. not mapped.
	case ClientState::Invalid:
		assert(false);
		break;
	}

	logger(LL_DEBUG, "%s: %d", __func__, (int)state);
}


bool Gui::connect(ClientStartData &init)
{
	if (m_server || m_client) {
		showPopupText("Already initialized");
		return false;
	}

	if (init.address.empty()) {
		m_server = new Server(&m_pending_disconnect);
		init.address = "127.0.0.1";
	}

	m_client = new Client(init, driver);
	m_client->setEventTarget(this);
	setEventTarget(m_client);
	script = new GuiScript(g_blockmanager, guienv);
	m_client->prepareScript(script, true);
	m_client->connect();

	setNextScene(SceneHandlerType::Loading);
	SceneLoading *sc = (SceneLoading *)getHandler(SceneHandlerType::Loading);
	if (sc)
		sc->loading_type = SceneLoading::Type::ConnectServer;
	return true;
}


void Gui::disconnect()
{
	setNextScene(SceneHandlerType::Connect);

	m_pending_disconnect = true;
}

void Gui::joinWorld(SceneLobby *sc)
{
	joinWorld(sc->world_id);
}

void Gui::joinWorld(const std::string &world_id)
{
	// Similar to the "Connect" scene. More fields might be added to create and delete worlds
	if (world_id.empty())
		return;

	GameEvent e(GameEvent::G2C_JOIN);
	e.text = new std::string(world_id);
	sendNewEvent(e);
}

void Gui::leaveWorld()
{
	GameEvent e(GameEvent::G2C_LEAVE);
	sendNewEvent(e);
}

void Gui::setSceneLoggedIn(SceneHandlerType type)
{
	switch (m_client->getState()) {
		case ClientState::MediaDownload:
		case ClientState::LobbyIdle:
			break; // good
		default:
			return;
	}

	using T = SceneHandlerType;
	switch (type) {
		case T::Register:
		case T::Loading:
		case T::Lobby:
			break;
		default: return; // not accepted
	}
	setNextScene(type);
}


// -------------- GUI utility functions -------------

core::recti Gui::getRect(core::vector2df pos_perc, core::dimension2di size_perc)
{
	core::recti ret;

	core::vector2di pos(
		window_size.Width * pos_perc.X * 0.01f,
		window_size.Height * pos_perc.Y * 0.01f
	);

	// negative size: treat as pixel value
	core::dimension2di size;
	if (size_perc.Width <= 0)
		size.Width = -size_perc.Width;
	else
		size.Width = window_size.Width * size_perc.Width * 0.01f;

	if (size_perc.Height <= 0)
		size.Height = -size_perc.Height;
	else
		size.Height = window_size.Height * size_perc.Height * 0.01f;

	// Pin to the bottom
	if (pos.X < 0) {
		pos.X += window_size.Width;
		size.Width *= -1;
	}
	if (pos.Y < 0) {
		pos.Y += window_size.Height;
		size.Height *= -1;
	}

	ret.UpperLeftCorner = pos;
	ret.LowerRightCorner = pos + size;
	ret.repair();

	return ret;
}

void Gui::displaceRect(core::recti &rect, core::vector2df pos_perc)
{
	core::vector2di disp(
		window_size.Width * pos_perc.X * 0.01f,
		window_size.Height * pos_perc.Y * 0.01f
	);
	rect += disp;
}

// -------------- Overlay elements -------------

void Gui::drawFPS(float dtime)
{
	dtime_stat.sum += dtime;
	dtime_stat.count++;

	if (dtime_stat.sum > 0.5f) {
		dtime_stat.avg = dtime_stat.sum / std::max<s16>(1, dtime_stat.count);
		dtime_stat.sum = 0;
		dtime_stat.count = 0;
	}


	// FPS indicator text on the bottom right
	{
		core::stringw str;
		{
			char buf[10];
			snprintf(buf, sizeof(buf), "%.0f", 1.0f / dtime_stat.avg);
			core::multibyteToWString(str, buf);
		}
		core::recti rect(
			core::vector2di(window_size.Width - 40, 5),
			core::dimension2di(50, 50)
		);
		font->draw(str, rect, 0xFFFFFF00);
	}

	// Debug info
	if (m_show_debug && m_client) {
		core::stringw str;
		{
			std::string str_n = m_client->getDebugInfo();
			str_n.append(Profiler::get_stats());
			core::multibyteToWString(str, str_n.c_str());
		}
		auto dim = font->getDimension(str.c_str());

		core::recti rect(
			core::vector2di(5, 5),
			dim
		);

		core::vector2di border(2, 2);
		core::recti rect2 = rect;
		rect2.UpperLeftCorner -= border;
		rect2.LowerRightCorner += border;

		guienv->getSkin()->draw2DRectangle(nullptr, 0x77222222, rect2);
		font->draw(str, rect, 0xFFFFFF00);
	}

	m_profiler_reset_countdown -= dtime;
	if (m_profiler_reset_countdown < 0) {
		m_profiler_reset_countdown = 5.0f;
		Profiler::reset_stats();
	}
}


void Gui::showPopupText(const std::string &str)
{
	PopupEntry e;
	utf8_to_wide(e.text, str.c_str());

	bool found = false;
	for (auto it = m_popup_entries.begin(); it != m_popup_entries.end(); ++it) {
		if (it->text != e.text)
			continue;

		// Found match
		found = true;
		m_popup_entries.erase(it);
		break;
	}

	e.expiry = 7;
	m_popup_entries.emplace_back(std::move(e));

	if (!found)
		fprintf(stderr, "Gui popup: %s\n", str.c_str());
}


void Gui::drawPopup(float dtime)
{
	if (m_popup_entries.empty())
		return;

	std::wstring all_text;
	all_text.reserve(255);
	float max_time = 0;

	for (auto it = m_popup_entries.begin(); it != m_popup_entries.end();) {
		it->expiry -= dtime;
		if (it->expiry <= 0) {
			it = m_popup_entries.erase(it);
			continue;
		}

		if (!all_text.empty())
			all_text.append(L"\n");
		all_text.append(it->text);
		max_time = std::max<float>(max_time, it->expiry);
		it++;
	}

	if (all_text.empty())
		return;

	auto dim = font->getDimension(all_text.c_str());
	core::recti rect = getRect({50, 80}, {5, 5});
	rect.UpperLeftCorner -= core::vector2di(dim.Width, dim.Height) / 2;
	rect.LowerRightCorner += core::vector2di(dim.Width, dim.Height) / 2;

	video::SColor color(0xFFFFFF00);
	video::SColor color_frame(0xFF444444);
	if (max_time < 1.0f) {
		color.setAlpha(255 * max_time);
		color_frame.setAlpha(255 * max_time);
	}

	guienv->getSkin()->draw2DRectangle(nullptr, color_frame, rect);
	font->draw(all_text.c_str(), rect, color, true, true);
}

namespace {

class ShaderConstantCallback : public video::IShaderConstantSetCallBack
{
public:
	ShaderConstantCallback(const float *time)
	{
		m_time = time;
	}

	void OnSetMaterial(const video::SMaterial &material) override
	{
		m_mat = &material;
	}

	void OnSetConstants(video::IMaterialRendererServices *services, s32 user_data) override
	{
		(void)user_data;

		if (0) puts(__func__);

		video::IVideoDriver *driver = services->getVideoDriver();

#define SET_VERTEX_CONSTANT(STR, ARR, COUNT) \
	services->setVertexShaderConstant(services->getVertexShaderConstantID(STR), ARR, COUNT);

#define SET_PIXEL_CONSTANT(STR, ARR, COUNT) \
	services->setPixelShaderConstant(services->getPixelShaderConstantID(STR), ARR, COUNT);

		if (!m_initialized) {
			m_initialized = true;

			m_uTMatrix0  = services->getVertexShaderConstantID("uTMatrix0");
			m_uWVPMatrix = services->getVertexShaderConstantID("uWVPMatrix");
			m_uRelTime   = services->getVertexShaderConstantID("uRelTime");

			s32 texture_unit = 0; // sampler2d ???
			SET_PIXEL_CONSTANT("uTextureUnit0", &texture_unit, 1);
		}

#undef SET_PIXEL_CONSTANT
#undef SET_VERTEX_CONSTANT

		core::matrix4 matrix = driver->getTransform(video::ETS_TEXTURE_0);
		services->setVertexShaderConstant(m_uTMatrix0, matrix.pointer(), 16);

		const core::matrix4
			&W = driver->getTransform(video::ETS_WORLD),
			&V = driver->getTransform(video::ETS_VIEW),
			&P = driver->getTransform(video::ETS_PROJECTION);

		matrix = P * (V * W);
		services->setVertexShaderConstant(m_uWVPMatrix, matrix.pointer(), 16);

		services->setVertexShaderConstant(m_uRelTime, m_time, 1);

		if (0) {
			s32 id;
			id = services->getPixelShaderConstantID("uTextureHeight");
			if (id >= 0 && m_mat) {
				s32 height = m_mat->getTexture(0)->getOriginalSize().Height;

				services->setPixelShaderConstant(id, &height, 1);
			}

			id = services->getPixelShaderConstantID("uPixelsPerBlock");
			if (id >= 0) {
				int ppb = 32; // zoom_level * TILESIZE / 4;

				services->setPixelShaderConstant(id, &ppb, 1);
			}
		}
	}

private:
	bool m_initialized = false;
	const video::SMaterial *m_mat = nullptr;
	s32 m_uTMatrix0;
	s32 m_uWVPMatrix;
	s32 m_uRelTime;
	const float *m_time;
};

} // private namespace

static std::optional<std::string> read_file(const char *path)
{
	if (!path)
		return std::nullopt;

	std::ifstream is(path);
	if (!is.good())
		return std::nullopt;

	is.seekg(0, is.end);
	const size_t length = is.tellg();
	is.seekg(0, is.beg);

	std::string ret;
	ret.resize(length);
	is.read((char *)ret.data(), length);
	return ret;
}

static void preprocess_vertex_program(std::string &program, const std::string &static_prefix)
{
	static const std::string str_common(R"(
#if LEGACY_OPENGL // video::EDT_OPENGL
	#define inVertexPosition gl_Vertex.xyz
	#define inVertexNormal gl_Normal
	#define inVertexColor_raw gl_Color
	#define inTexCoord0 gl_MultiTexCoord0

#else // OpenGL3 and OpenGL ES
	// Available attributes: see Irrlicht "sBuiltInVertexAttributeNames"
	attribute vec3 inVertexPosition;
	attribute vec3 inVertexNormal;
	attribute vec4 inVertexColor_raw;
	attribute vec2 inTexCoord0;
#endif

// Uniforms (from C++)
uniform mat4 uWVPMatrix; // gl_ModelViewProjectionMatrix
uniform mat4 uTMatrix0;
uniform float uRelTime;
)");

	// Possible optimization: Split to parts on match, reassemble in the end.

	const auto pos = program.find("#common vertex");
	if (pos != std::string::npos) {
		size_t lines_before = 0;
		for (size_t i = 0; i < pos; ++i)
			lines_before += program[i] == '\n';

		char buf[20];
		snprintf(buf, sizeof(buf), "#line %zu", lines_before);

		program = program.substr(0, pos)
			+ static_prefix + str_common + buf
			+ program.substr(pos + 14);
	}
}

void Gui::initializeShaders()
{
	ASSERT_FORCED(driver && m_client, "Missing driver or client");
	ClientMedia *media = m_client->getMedia();
	ASSERT_FORCED(media, "Missing media");

	m_shader_time = 0.0f;
	auto *gpu = driver->getGPUProgrammingServices();

	std::string shared_prefix;

	{
		char buf[100];
		snprintf(buf, sizeof(buf),
			"#define API_VERSION %d\n"
			"#define LEGACY_OPENGL %d\n",
			Script::SCRIPT_API_VERSION,
			driver->getDriverType() == video::EDT_OPENGL
		);
		shared_prefix.append(buf);
	}

	int count_failed = 0;

	// TODO: build a sample shader for testing?

	for (auto &props : g_blockmanager->getPropsForModification()) {
		if (!props)
			continue;

		for (BlockTile &tile : props->tiles) {
			if (tile.shader_name.empty())
				continue;

			RcPointer<ShaderConstantCallback> cb(new ShaderConstantCallback(&m_shader_time));
			// See also: BlockManager::sanityCheck()
			#define LOAD_MAYBE(name) \
				read_file(media->getAssetPath((name).c_str(), false));
			auto vert = LOAD_MAYBE(tile.shader_name + ".vert");
			auto geom = LOAD_MAYBE(tile.shader_name + ".geom");
			auto frag = LOAD_MAYBE(tile.shader_name + ".frag");
			#undef LOAD_MAYBE

			if (!(vert || geom || frag)) {
				// Missing files
				tile.shader_name.clear();
				continue;
			}

			if (vert)
				preprocess_vertex_program(*vert, shared_prefix);

			s32 material = SceneGameplay::get_tile_material(tile);
			material = gpu->addHighLevelShaderMaterial(
				vert ? vert->c_str() : nullptr,
				frag ? frag->c_str() : nullptr,
				geom ? geom->c_str() : nullptr,
				tile.shader_name.c_str(),
				scene::EPT_TRIANGLES, scene::EPT_TRIANGLES, 0,
				cb.get(),
				(video::E_MATERIAL_TYPE)material,
				0
			);

			if (material == -1) {
				count_failed++;
				logger(LL_ERROR, "Failed to load shader '%s' for block_id=%d. Removing it!",
					tile.shader_name.c_str(), props->id
				);
				tile.shader_name.clear();
				continue;
			}

			logger(LL_INFO, "Loaded shader '%s' for block_id=%d",
				tile.shader_name.c_str(), props->id
			);
			tile.shader_material = material;
		}
	}
	if (count_failed > 0) {
		showPopupText("Shaders failed to compile.\nPlease check the terminal log output.");
	}
}

void Gui::unloadShaders()
{
	ASSERT_FORCED(driver, "Missing driver");

	auto *gpu = driver->getGPUProgrammingServices();

	for (auto &props : g_blockmanager->getPropsForModification()) {
		if (!props)
			continue;

		for (BlockTile &tile : props->tiles) {
			if (!tile.shader_material)
				continue;

			gpu->deleteShaderMaterial(tile.shader_material);
			tile.shader_material = 0;
		}
	}
}
