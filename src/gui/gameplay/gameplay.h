#pragma once

#include "gui/game_commands.h"
#include "gui/gui.h"
#include "core/world.h" // BlockUpdate
#include <list>
#include <string>

namespace irr {
	namespace gui {
		class IGUIEditBox;
	}
	namespace video {
		class ITexture;
	}
}

class BlockTile;
class SceneBlockSelector;
class SceneMinimap;
class SceneSmileySelector;
class SceneWorldRender;
class SoundPlayer;

class SceneGameplay : public SceneHandler {
public:
	static s32 get_tile_material(const BlockTile &tile);

	SceneGameplay();
	~SceneGameplay();

	void OnOpen() override;
	void OnClose() override;

	void draw() override;
	void step(float dtime) override;
	bool OnEvent(const SEvent &e) override;
	bool OnEvent(GameEvent &e) override;

	// For Minimap
	core::recti getDrawArea() { return m_draw_area; }

	Gui *getGUI() { return m_gui; }

	video::ITexture *generateTexture(const std::string &text, u32 color = 0xFFFFFFFF, u32 bgcolor = 0xFF000000);

private:
	bool initChatHistory();
	bool handleChatInput(const SEvent &e);
	int m_chat_input_index = -1;
	/// New entries added to the front, old removed from the back
	std::list<std::wstring> m_chat_input_history;

	/// Returns `true` if the event could be handled.
	bool onMouseInput(const SEvent &e);
	bool getBlockFromPixel(int x, int y, blockpos_t &bp);

	std::map<std::string, video::ITexture *> m_cached_textures; // for generateTexture

	void updatePlayerlist();
	bool m_dirty_playerlist = false;

	SceneBlockSelector *m_blockselector = nullptr;
	SceneMinimap *m_minimap = nullptr;
	SceneSmileySelector *m_smileyselector = nullptr;
	SceneWorldRender *m_world_render = nullptr;

	SoundPlayer *m_soundplayer = nullptr;

	// Status indicators for mouse inputs
	bool m_may_drag_draw = true;   // permission: free drawing
	float m_drag_draw_cooldown = 0; //< seconds until the next block may be drag-drawn
	BlockUpdate m_drag_draw_block; // drawing mode
	bool m_erase_mode = false;     // removes the pointed block : shift down

	core::recti m_draw_area; // rendering area

	GameCommands m_gamecmd;

	std::wstring joinChatHistoryText();
	std::list<std::wstring> m_chat_history_text;
	void updateChatHistory();
	bool m_chat_history_dirty = false;
};

