#pragma once

#include "client/gameevent.h"
#include "core/macros.h"
#include "core/utils.h" // text conversion
#include <IEventReceiver.h>
#include <rect.h>
#include <list>
#include <map>
#include <vector>

namespace irr {
	class IrrlichtDevice;

	namespace gui {
		class ICursorControl;
		class IGUIEnvironment;
		class IGUIFont;
	}
	namespace io {
		class IFileSystem;
	}
	namespace scene {
		class ISceneManager;
	}
	namespace video {
		class IVideoDriver;
	}
}

namespace guilayout {
	struct Table;
}

using namespace irr;

class BlockManager;
class Client;
class Server;

class GuiScript;

struct ClientStartData;

class SceneHandler;
class SceneConnect;
class SceneLobby;
class SceneGameplay;

enum class SceneHandlerType {
	Connect,
	Loading,
	Register,
	Lobby,
	Gameplay,
	CTRL_QUIT,
	CTRL_RENEW
};

extern BlockManager *g_blockmanager;

class Gui : public IEventReceiver, public GameEventHandler {
public:
	Gui();
	~Gui();

	void run();
	void requestShutdown() { m_scenetype_next = SceneHandlerType::CTRL_QUIT; }
	void requestRenew() { m_scenetype_next = SceneHandlerType::CTRL_RENEW; }

	// Global callbacks
	bool OnEvent(const SEvent &event) override;
	bool OnEvent(GameEvent &e) override;

	// Helpers for SceneHandler
	Client *getClient() { return m_client; }
	void showPopupText(const std::string &str);

	io::IFileSystem *getFileSystem();
	gui::ICursorControl *getCursorControl();

	// Actions to perform
	void setSceneFromClientState();
	/// Empty address indicates "host local server"
	bool connect(ClientStartData &init);
	void disconnect();
	void joinWorld(SceneLobby *sc);
	void joinWorld(const std::string &world_id);
	void leaveWorld();
	// Requires the client to already be logged in
	void setSceneLoggedIn(SceneHandlerType type);

	// GUI utility functions
	core::recti getRect(core::vector2df pos_perc, core::dimension2di size_perc);
	void displaceRect(core::recti &rect, core::vector2df pos_perc);

	// For use in SceneHandler
	scene::ISceneManager *scenemgr = nullptr;
	GuiScript *script = nullptr; // owned by Client
	guilayout::Table *layout = nullptr;
	gui::IGUIEnvironment *guienv = nullptr;
	gui::IGUIFont *font = nullptr;
	video::IVideoDriver *driver = nullptr; // 2D images
	core::dimension2du window_size;

	static constexpr u32 COLOR_ON_BG { 0xFFFFFFFF };
private:
	void registerHandler(SceneHandlerType type, SceneHandler *handler);
	SceneHandler *getHandler(SceneHandlerType type);
	// Only "Gui" is allowed to decide on the next screen. Use one of the actions functions
	void setNextScene(SceneHandlerType type);

	bool m_initialized = false;

	SceneHandlerType m_scenetype_next;
	SceneHandlerType m_scenetype;

	IrrlichtDevice *m_device = nullptr;

	std::map<SceneHandlerType, SceneHandler *> m_handlers;

	bool m_pending_disconnect = false;
	Client *m_client = nullptr;
	Server *m_server = nullptr;

	void setWindowTitle();

	void drawFPS(float dtime);
	struct {
		float avg = 1;
		float sum = 0;
		u16   count = 0;
	} dtime_stat;
	float m_profiler_reset_countdown = 0;

	bool m_show_debug = false;

	void drawPopup(float dtime);
	struct PopupEntry {
		float expiry = 0;
		std::wstring text;
	};
	std::list<PopupEntry> m_popup_entries;

	void initializeShaders();
	void unloadShaders();
	float m_shader_time = 0.0f;
};

class SceneHandler {
public:
	virtual ~SceneHandler() {}

	DISABLE_COPY(SceneHandler)

	virtual void OnOpen() {}
	virtual void OnClose() {};

	virtual void draw() = 0; // GUI updates
	virtual void step(float dtime) = 0;
	virtual bool OnEvent(const SEvent &e) = 0;
	virtual bool OnEvent(GameEvent &e) = 0;

protected:
	friend class Gui;

	SceneHandler(const wchar_t *scene_name) :
		m_scene_name(scene_name) {}
	void setName(const wchar_t *scene_name)
	{ m_scene_name = scene_name; }

	Gui *m_gui = nullptr;
	const wchar_t *m_scene_name;
};
