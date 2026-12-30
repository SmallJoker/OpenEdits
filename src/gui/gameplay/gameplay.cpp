#include "gameplay.h"
#include "client/client.h"
#include "client/localplayer.h"
#include "core/blockmanager.h"
#include "core/worldmeta.h"
#include "gui/guiscript.h" // getSmileys
#include "gui/sound.h"
#include "blockselector.h"
#include "minimap.h"
#include "smileyselector.h"
#include "world_render.h"
// Irrlicht includes
#include <ICursorControl.h>
#include <IGUIButton.h>
#include <IGUIEditBox.h>
#include <IGUIEnvironment.h>
#include <IGUIFont.h>
#include <IGUIListBox.h>
#include <IGUIStaticText.h>
#include <IVideoDriver.h>
#include <CGUIEditBox.h>

static int SIZEW = 650; // world render size

#define TILESIZE (16.0f)

enum ElementId : int {
	ID_BoxChat = 101,
	ID_BtnChat,
	ID_BtnBack = 110,
	ID_BtnGodMode,
	ID_BtnMinimap,
	ID_LabelTitle,
	ID_BtnCopyId,
	ID_ListPlayers = 120,
	ID_TextChatHistory,
};

s32 SceneGameplay::get_tile_material(const BlockTile &tile)
{
	if (tile.shader_material)
		return tile.shader_material;

	switch (tile.type) {
		case BlockDrawType::Solid:
			return tile.have_alpha
				? video::EMT_TRANSPARENT_ALPHA_CHANNEL_REF
				: video::EMT_SOLID;
			break;
		case BlockDrawType::Action:
		case BlockDrawType::Decoration:
			return tile.have_alpha
				? video::EMT_TRANSPARENT_ALPHA_CHANNEL
				: video::EMT_TRANSPARENT_ALPHA_CHANNEL_REF;
		case BlockDrawType::Background:
			return video::EMT_SOLID;
		case BlockDrawType::Invalid:
			break;
	}
	ASSERT_FORCED(false, "Unhandled BlockTIle");
}


SceneGameplay::SceneGameplay() :
	SceneHandler(L"Gameplay"),
	m_drag_draw_block(g_blockmanager)
{
}

SceneGameplay::~SceneGameplay()
{
	delete m_blockselector;
	delete m_minimap;
	delete m_smileyselector;
	delete m_world_render;
	delete m_soundplayer;
}

// -------------- Public members -------------

void SceneGameplay::OnOpen()
{
	m_gamecmd.initialize(m_gui->getClient());

	m_drag_draw_block = BlockUpdate(g_blockmanager);
	m_drag_draw_block.set(Block::ID_INVALID);

	if (!m_soundplayer)
		m_soundplayer = new SoundPlayer(false);
}

void SceneGameplay::OnClose()
{
	m_gui->script->refreshHUD(true);
	m_gui->script->removeParticles();

	m_chat_history_text.clear();
	m_chat_input_history.clear();
	m_chat_input_index = -1;
	if (m_minimap)
		m_minimap->markDirty();

	for (auto it : m_cached_textures) {
		m_gui->driver->removeTexture(it.second);
	}
	m_cached_textures.clear();

	delete m_soundplayer;
	m_soundplayer = nullptr;

	// After leave, `g_blockmanager` may change, thus `BlockUpdate m_selected`
	// is invalid.
	delete m_blockselector;
	m_blockselector = nullptr;
}


void SceneGameplay::draw()
{
	const auto wsize = m_gui->window_size;
	auto gui = m_gui->guienv;

	PlayerFlags pflags;
	{
		//  Update permission stuff
		auto player = m_gui->getClient()->getMyPlayer();
		pflags = player->getFlags();

		m_may_drag_draw = pflags.check(PlayerFlags::PF_EDIT_DRAW);
	}

	{
		SIZEW = wsize.Width * 0.7f;

		m_draw_area = core::recti(
			core::vector2di(1, 1),
			core::dimension2di(SIZEW - 5, wsize.Height - 45)
		);
	}

	// Bottom row
	int x_pos = 5;
	int y_pos = wsize.Height - 35;

	{
		core::recti rect_1(
			core::vector2di(x_pos, y_pos),
			core::dimension2du(40, 30)
		);
		auto eb = gui->addButton(rect_1, nullptr, ID_BtnBack);

		eb->setImage(m_gui->driver->getTexture("assets/textures/icon_leave.png"));
		eb->setScaleImage(true);
		eb->setUseAlphaChannel(true);
		eb->setToolTipText(L"Leave world");
	}

	x_pos += 60;

	{
		// God mode toggle button
		core::recti rect_3(
			core::vector2di(x_pos, y_pos),
			core::dimension2du(35, 30)
		);

		auto e = gui->addButton(rect_3, nullptr, ID_BtnGodMode, L"G");
		e->setEnabled(pflags.flags & PlayerFlags::PF_GODMODE);
		e->setToolTipText(L"Toogle god mode (fly)");

		x_pos += 40;
	}

	const int SMILEY_POS = x_pos;
	x_pos += 30 + 10; // Smiley selector

	{
		// Chat box toggle button
		core::recti rect_3(
			core::vector2di(x_pos, y_pos),
			core::dimension2du(35, 30)
		);

		auto eb = gui->addButton(rect_3, nullptr, ID_BtnChat);
		eb->setImage(m_gui->driver->getTexture("assets/textures/icon_chat.png"));
		eb->setScaleImage(true);
		eb->setUseAlphaChannel(true);
		eb->setToolTipText(L"Toggle chat input box");

		x_pos += 55;

		// Chatbox
		const int width = SIZEW * 0.5f;
		core::recti rect_2(
			core::vector2di((SIZEW - width) / 2, y_pos - 35),
			core::dimension2du(width, 30)
		);

		auto e = gui->addEditBox(
			L"", rect_2, true, nullptr, ID_BoxChat);
		e->setEnabled(!pflags.check(PlayerFlags::PF_MUTED));
		e->setVisible(false);
	}

	const int BLOCKSELECTOR_WIDTH = (8 + 1) * 30 + 5;
	const int BLOCKSELECTOR_POS = std::max(x_pos, (SIZEW - BLOCKSELECTOR_WIDTH) / 2);

	{
		// Minimap toggle button
		core::recti rect_3(
			core::vector2di(SIZEW - 40, y_pos),
			core::dimension2du(30, 30)
		);

		auto eb = gui->addButton(rect_3, nullptr, ID_BtnMinimap);
		eb->setImage(m_gui->driver->getTexture("assets/textures/icon_minimap.png"));
		eb->setScaleImage(true);
		eb->setUseAlphaChannel(true);
		eb->setToolTipText(L"Toggle minimap");
	}

	{
		core::recti rect_ch(
			core::vector2di(SIZEW, 160),
			core::dimension2di(wsize.Width - SIZEW, wsize.Height - 5 - 160)
		);

		if (m_chat_history_text.empty())
			initChatHistory();

		auto e = gui->addEditBox(L"", rect_ch, false, nullptr, ID_TextChatHistory);
		e->setAutoScroll(true);
		e->setMultiLine(true);
		e->setWordWrap(true);
		((gui::CGUIEditBox *)e)->setWritable(false);
		e->setDrawBackground(false);
		e->setTextAlignment(gui::EGUIA_UPPERLEFT, gui::EGUIA_LOWERRIGHT);
		e->setOverrideColor(0xFFCCCCCC);
		m_chat_history_dirty = true;
	}

	{
		if (!m_world_render)
			m_world_render = new SceneWorldRender(this, m_gui);

		m_world_render->draw();
	}

	m_dirty_playerlist = true;

	{
		// Minimap (below block selector)
		if (!m_minimap)
			m_minimap = new SceneMinimap(this, m_gui);

		m_minimap->draw();
	}

	{
		if (!m_smileyselector)
			m_smileyselector = new SceneSmileySelector(this);

		m_smileyselector->setSelectorPos(
			core::vector2di(SMILEY_POS, y_pos)
		);
		m_smileyselector->draw();
	}

	{
		// Block selector GUI
		if (!m_blockselector)
			m_blockselector = new SceneBlockSelector(this, gui);

		m_blockselector->setHotbarPos(
			core::vector2di(BLOCKSELECTOR_POS, y_pos)
		);

		m_blockselector->setEnabled(pflags.flags & PlayerFlags::PF_EDIT);
		m_blockselector->draw();
	}

	m_gui->script->refreshHUD(false);
}

void SceneGameplay::step(float dtime)
{
	m_world_render->step(dtime);
	{
		auto cam_pos = m_world_render->getCameraPos();
		m_soundplayer->updateListener(core::vector2df(
			cam_pos.X / TILESIZE, cam_pos.Y / -TILESIZE
		));
	}
	m_soundplayer->step();

	updatePlayerlist();
	m_minimap->step(dtime);

	updateChatHistory();

	{
		auto players = m_gui->getClient()->getPlayerList();
		FOR_PLAYERS(, player, *players.ptr()) {
			((LocalPlayer *)player)->speech_countdown -= dtime;
		}
	}

	if (m_drag_draw_cooldown > dtime)
		m_drag_draw_cooldown -= dtime;
	else
		m_drag_draw_cooldown = 0;

	// HUD elements
	{
		auto tl = m_draw_area.UpperLeftCorner,
			br = m_draw_area.LowerRightCorner;

		m_gui->script->updateHUD({
			(s16)tl.X, (s16)tl.Y,
			(s16)br.X, (s16)br.Y
		});
	}

	if (m_may_drag_draw) {
		auto lock = m_gui->getClient()->getMyPlayer();

		auto cursor = m_gui->getCursorControl();
		auto pos = cursor->getPosition();

		SEvent e {};
		e.EventType = EET_MOUSE_INPUT_EVENT;
		e.MouseInput.Event = EMIE_MOUSE_MOVED;
		e.MouseInput.X = pos.X;
		e.MouseInput.Y = pos.Y;
		onMouseInput(e);
	}
}

static bool editbox_move_to_end(gui::IGUIEnvironment *guienv)
{
	auto root = guienv->getRootGUIElement();
	auto element = root->getElementFromId(ID_BoxChat);
	if (!element)
		return false;

	element->setVisible(true);
	root->bringToFront(element);

	SEvent ev {};
	ev.EventType = EET_KEY_INPUT_EVENT;
	ev.KeyInput.PressedDown = true;
	ev.KeyInput.Key = KEY_END;
	element->OnEvent(ev);

	guienv->setFocus(element);
	return true;
}

bool SceneGameplay::OnEvent(const SEvent &e)
{
	//if (e.EventType == EET_GUI_EVENT)
	//	printf("event %d, %s\n", e.GUIEvent.EventType, e.GUIEvent.Caller->getTypeName());

	if (e.EventType == EET_KEY_INPUT_EVENT && e.KeyInput.PressedDown) {
		// Automatically remove focus from the chat history to be more pleasant to use.
		// Call first because other functions depend on the focused element.

		auto focused = m_gui->guienv->getFocus();
		if (focused && focused->getID() == ID_TextChatHistory) {
			if (e.KeyInput.Shift || e.KeyInput.Control)
				return false; // Ctrl+C, Ctrl+Shift+Arrow

			switch (e.KeyInput.Key) {
				case KEY_SHIFT:
				case KEY_LSHIFT:
				case KEY_RSHIFT:
				case KEY_CONTROL:
				case KEY_LCONTROL:
				case KEY_RCONTROL:
					return false;
				default: break;
			}
			m_gui->guienv->setFocus(nullptr);
		}
	}

	if (m_blockselector && m_blockselector->OnEvent(e))
		return true;
	if (m_smileyselector && m_smileyselector->OnEvent(e))
		return true;

	if (e.EventType == EET_GUI_EVENT) {
		switch (e.GUIEvent.EventType) {
			case gui::EGET_BUTTON_CLICKED:
				switch (e.GUIEvent.Caller->getID()) {
				case ID_BtnBack:
					m_gui->leaveWorld();
					return true;
				case ID_BtnGodMode:
					{
						auto player = m_gui->getClient()->getMyPlayer();
						GameEvent e(GameEvent::G2C_GODMODE);
						e.intval = !player->godmode;
						m_gui->sendNewEvent(e);
						m_gui->guienv->setFocus(nullptr);
					}
					return true;
				case ID_BtnChat:
					{
						auto root = m_gui->guienv->getRootGUIElement();
						auto element = static_cast<gui::IGUIEditBox *>(root->getElementFromId(ID_BoxChat));

						if (!element)
							return false;

						if (!element->isVisible()) {
							// Show
							editbox_move_to_end(m_gui->guienv);
						} else {
							// Hide
							element->setVisible(false);
							m_gui->guienv->setFocus(nullptr);
						}
					}
					return true;
				case ID_BtnMinimap:
					if (m_minimap)
						m_minimap->toggleVisibility();
					m_gui->guienv->setFocus(nullptr);
					return true;
				case ID_BtnCopyId:
					{
						auto world = m_gui->getClient()->getWorld();
						if (!world)
							return false;

						m_gui->guienv->getOSOperator()->copyToClipboard(world->getMeta().id.c_str());
					}
					return true;
				default: break;
				}
				break;
			case gui::EGET_EDITBOX_ENTER:
				if (e.GUIEvent.Caller->getID() == ID_BoxChat) {
					auto textw = e.GUIEvent.Caller->getText();
					std::string textn;
					wide_to_utf8(textn, textw);

					if (!m_gamecmd.process(textn)) {
						// Send as regular chat message
						GameEvent e(GameEvent::G2C_CHAT);
						e.text = new std::string(textn);
						m_gui->sendNewEvent(e);
					}

					// Find existing history
					for (auto it = m_chat_input_history.begin(); it != m_chat_input_history.end(); ++it) {
						if (*it == textw) {
							m_chat_input_history.erase(it);
							break;
						}
					}

					if (!strtrim(textn).empty())
						m_chat_input_history.push_front(textw);

					e.GUIEvent.Caller->setText(L"");
					e.GUIEvent.Caller->setVisible(false);
					m_gui->guienv->setFocus(nullptr);
					m_chat_input_index = -1;
					return true;
				}
				break;
			default: break;
		}
	}
	if (e.EventType == EET_KEY_INPUT_EVENT) {
		if (e.KeyInput.Key == KEY_LSHIFT || e.KeyInput.Key == KEY_RSHIFT) {
			m_erase_mode = e.KeyInput.PressedDown;
			m_blockselector->setEraseMode(m_erase_mode);
			m_world_render->forceShowNametags(m_erase_mode);
		}
	}
	if (e.EventType == EET_MOUSE_INPUT_EVENT) {

		auto emie = e.MouseInput.Event;
		if (emie == EMIE_LMOUSE_LEFT_UP || emie == EMIE_RMOUSE_LEFT_UP)
			m_drag_draw_block.set(Block::ID_INVALID);

		{
			// Pass through other events
			auto root = m_gui->guienv->getRootGUIElement();
			auto element = root->getElementFromPoint({e.MouseInput.X, e.MouseInput.Y});
			if (element && element != root) {
				return false;
			}
		}

		switch (emie) {
			case EMIE_MOUSE_MOVED:
			case EMIE_LMOUSE_PRESSED_DOWN:
			case EMIE_RMOUSE_PRESSED_DOWN:
				if (onMouseInput(e))
					return true;
				break;
			case EMIE_MOUSE_WHEEL:
				{
					core::vector2di pos(e.MouseInput.X, e.MouseInput.Y);
					auto root = m_gui->guienv->getRootGUIElement();
					auto element = root->getElementFromPoint(pos);
					if (element && element != root) {
						// Forward inputs to the corresponding element
						return false;
					}
				}

				{
					int dir = e.MouseInput.Wheel > 0 ? 1 : -1;

					m_world_render->zoom_level += dir;
				}
				break;
			default: break;
		}
	}
	if (e.EventType == EET_KEY_INPUT_EVENT) {
		auto focused = m_gui->guienv->getFocus();
		while (focused) { // RUN ONCE
			if (focused->getID() == ID_BoxChat) {
				if (handleChatInput(e))
					return true;
			}

			if (focused->getID() == ID_TextChatHistory) {
				if (e.KeyInput.Shift || e.KeyInput.Control)
					return false; // Ctrl+C, Ctrl+Shift+Arrow
				m_gui->guienv->setFocus(nullptr);
				break; // pass through
			}

			if (focused->getType() == gui::EGUIET_EDIT_BOX) {
				// Skip other inputs if an edit box is selected
				return false;
			}

			break; // NOT HANDLED
		}

		if (handleChatInput(e))
			return true;

		auto player = m_gui->getClient()->getMyPlayer();
		if (!player)
			return false;

		const EKEY_CODE keycode = e.KeyInput.Key;
		const bool down = e.KeyInput.PressedDown;
		PlayerControls controls = player->getControls();

		// The Client performs physics of all players, including ours.
		switch (keycode) {
			case KEY_KEY_M:
				if (down) {
					if (m_minimap)
						m_minimap->toggleVisibility();
					return true;
				}
				break;
			case KEY_KEY_G:
				if (down) {
					GameEvent e(GameEvent::G2C_GODMODE);
					e.intval = !player->godmode;
					m_gui->sendNewEvent(e);
					return true;
				}
				break;
			case KEY_KEY_A:
			case KEY_LEFT:
				if (down || controls.dir.X < 0)
					controls.dir.X = down ? -1 : 0;
				break;
			case KEY_KEY_D:
			case KEY_RIGHT:
				if (down || controls.dir.X > 0)
					controls.dir.X = down ? 1 : 0;
				break;
			case KEY_KEY_W:
			case KEY_UP:
				if (down || controls.dir.Y < 0)
					controls.dir.Y = down ? -1 : 0;
				break;
			case KEY_KEY_S:
			case KEY_DOWN:
				if (down || controls.dir.Y > 0)
					controls.dir.Y = down ? 1 : 0;
				break;
			case KEY_SPACE:
				controls.jump = down;
				break;
			default: break;
		}

		bool changed = player->setControls(controls);

		if (changed) {
			player.release();
			m_gui->getClient()->sendPlayerMove();
		}
	}

	return false;
}

bool SceneGameplay::OnEvent(GameEvent &e)
{
	using E = GameEvent::C2G_Enum;

	switch (e.type_c2g) {
		case E::C2G_META_UPDATE:
			m_dirty_playerlist = true;
			break;
		case E::C2G_MAP_UPDATE:
			if (m_minimap)
				m_minimap->markDirty();
			break;
		case E::C2G_PLAYER_JOIN:
			m_dirty_playerlist = true;
			break;
		case E::C2G_PLAYER_LEAVE:
			m_dirty_playerlist = true;
			break;
		case E::C2G_PLAYER_CHAT:
		case E::C2G_LOCAL_CHAT:
			{
				const char *who = "* SERVER";
				if (e.type_c2g == E::C2G_LOCAL_CHAT)
					who = "* LOCAL";

				LocalPlayer *player = (LocalPlayer *)e.player_chat->player;
				if (player) {
					who = player->name.c_str();
					player->speech_countdown = 6.0f; // seconds
				}

				char buf[500];
				snprintf(buf, sizeof(buf), "%s: %s\n",
					who, e.player_chat->message.c_str()
				);
				printf("[Chat] %s", buf); // for logging
				fflush(stdout); // printf does not flush without an \n in the format string.

				std::wstring line;
				utf8_to_wide(line, buf);
				m_chat_history_text.push_back(std::move(line));
				m_chat_history_dirty = true;
			}
			return true;
		case E::C2G_CHAT_HISTORY:
			// This is usually not yet received because SceneGameplay updates in the next cycle
			return initChatHistory();
		case E::C2G_PLAYERFLAGS:
			// TODO FIXME: This also closes the chat window. That's not good.
			if (e.player->peer_id == m_gui->getClient()->getMyPeerId()) {
				m_gui->requestRenew();
			}
			m_dirty_playerlist = true; // flag indicators
			return true;
		case E::C2G_SOUND_PLAY:
			{
				SoundSpec &spec = *e.sound;
				auto i = spec.name.rfind('.');
				if (i != std::string::npos)
					spec.name[i] = '\0'; // HACK

				m_soundplayer->play(spec);
			}
			return true;
		default: break;
	}
	return false;
}

bool SceneGameplay::initChatHistory()
{
	auto world = m_gui->getClient()->getWorld();
	if (!world)
		return false;

	m_chat_history_text.push_back(L"--- Start of chat history ---\n");

	auto &meta = world->getMeta();
	for (const WorldMeta::ChatHistory &entry : meta.chat_history) {
		char buf[200];
		snprintf(buf, sizeof(buf), "> %s: %s\n",
			entry.name.c_str(), entry.message.c_str()
		);

		std::wstring line;
		utf8_to_wide(line, buf);

		m_chat_history_text.push_back(std::move(line));
	}

	m_chat_history_dirty = true;
	return true;
}


bool SceneGameplay::handleChatInput(const SEvent &e)
{
	// dynamic_cast does not work and I don't know why
	auto root = m_gui->guienv->getRootGUIElement();
	auto element = static_cast<gui::IGUIEditBox *>(root->getElementFromId(ID_BoxChat));

	if (!element)
		return false;

	bool focused = element == m_gui->guienv->getFocus();
	EKEY_CODE key = e.KeyInput.Key;
	bool down = e.KeyInput.PressedDown;

	if (key == KEY_ESCAPE && focused) {
		element->setText(L"");
		element->setVisible(false);
		m_gui->guienv->setFocus(nullptr);
		m_chat_input_index = -1;
		return true;
	}

	auto scroll_input = [&] () {
		int maxsize = (int)m_chat_input_history.size();
		if (m_chat_input_index >= maxsize || m_chat_input_index < 0) {
			if (m_chat_input_index > maxsize)
				m_chat_input_index = maxsize - 1;

			if (m_chat_input_index < 0) {
				m_chat_input_index = -1;
				element->setText(L"");
			}
			return;
		}

		auto it = m_chat_input_history.begin();
		std::advance(it, m_chat_input_index);
		element->setText(it->c_str());
		editbox_move_to_end(m_gui->guienv);
	};

	if (focused && down) {
		if (key == KEY_UP) {
			m_chat_input_index++;
			scroll_input();
			return true;
		}

		if (key == KEY_DOWN) {
			m_chat_input_index--;
			scroll_input();
			return true;
		}
	}

	if (key == KEY_TAB && focused) {
		if (down)
			return true; // eat it

		// Nickname autocompletion
		std::wstring text(element->getText());
		if (text.empty())
			return true;

		size_t word_start = 0;
		for (size_t i = 1; i < text.size(); ++i) {
			if (std::isspace(text[i - 1]) && !std::isspace(text[i]))
				word_start = i;
		}

		std::string last_word;
		wide_to_utf8(last_word, &text[word_start]);
		to_player_name(last_word);

		const auto players = m_gui->getClient()->getPlayerList();
		std::string playername;
		FOR_PLAYERS(const, player, *players.ptr()) {
			if (player->name.rfind(last_word, 0) == 0) {
				if (!playername.empty())
					return false; // Ambigious

				playername = player->name;
			}
		}
		if (playername.empty())
			return true;

		std::wstring namew;
		utf8_to_wide(namew, playername.c_str());
		text.resize(word_start);
		text.append(namew);
		if (word_start == 0)
			text.append(L": "); // "PLAYERNAME: hello"
		else
			text.append(L" "); // "hello PLAYERNAME "

		element->setText(text.c_str());
		editbox_move_to_end(m_gui->guienv);
		return true;
	}

	if (!focused) {
		if (e.KeyInput.Char == L'/' || (key == KEY_KEY_T && !down)) {
			// Focus chat window
			if (e.KeyInput.Char == L'/')
				element->setText(L"/");

			if (editbox_move_to_end(m_gui->guienv))
				return true;
		}
		if (key == KEY_RETURN && down) {
			// Focus chat window
			if (editbox_move_to_end(m_gui->guienv))
				return true;
		}
	}
	return false;
}


bool SceneGameplay::onMouseInput(const SEvent &e)
{
	if (e.EventType != EET_MOUSE_INPUT_EVENT)
		return false;

	auto world = m_gui->getClient()->getWorld();
	if (!world || !m_blockselector)
		return false;

	// Place currently selected block
	bool l_pressed = e.MouseInput.Event == EMIE_LMOUSE_PRESSED_DOWN;
	// Place bid=0
	bool r_pressed = e.MouseInput.Event == EMIE_RMOUSE_PRESSED_DOWN;

	bool is_defined = m_drag_draw_block.getId() != Block::ID_INVALID;
	bool can_drag_draw = (m_may_drag_draw || m_drag_draw_cooldown == 0.0f)
		&& is_defined;

	if (!(can_drag_draw || l_pressed || r_pressed))
		return false;

	blockpos_t bp;
	if (!getBlockFromPixel(e.MouseInput.X, e.MouseInput.Y, bp))
		return false;

	Block block;
	if (!world->getBlock(bp, &block))
		return false;

	if (r_pressed && e.MouseInput.Control) {
		// Copy block
		bid_t block_id;
		BlockParams params;

		block_id = block.id;
		if (block_id == 0)
			block_id = block.bg;
		else
			world->getParams(bp, &params);

		// Avoid movement keys to leak into GUI elements
		m_gui->guienv->setFocus(nullptr);
		m_blockselector->setParamsFromBlock(block_id, params);
		return false;
	}

	if (l_pressed && !is_defined) {
		m_blockselector->getBlockUpdate(bp, block, m_drag_draw_block);
	}

	if (r_pressed && !is_defined) {
		// Update block ID on click
		// Pick background if there is no foreground
		m_drag_draw_block.setErase(block.id == 0);
	}

	BlockUpdate bu = m_drag_draw_block;
	bu.pos = bp;
	if (m_erase_mode)
		bu.setErase(m_drag_draw_block.isBackground());

	if (!m_may_drag_draw)
		m_drag_draw_cooldown = 0.15f;

	// Avoid movement keys to leak into GUI elements
	m_gui->guienv->setFocus(nullptr);
	m_gui->getClient()->updateBlock(bu);
	return true;
}


bool SceneGameplay::getBlockFromPixel(int x, int y, blockpos_t &bp)
{
	core::vector2di mousepos(x, y);

	if (!m_draw_area.isPointInside(mousepos))
		return false;

	auto shootline = m_world_render->getShootLine(mousepos);
	/*
		Get X/Y intersection point at Z=0

		dir = end - start  (unit vector is not necessary)
		(x, y, 0) = start + dir * n
		--> n = (0 - start.z) / dir.z
	*/

	auto dir = shootline.end - shootline.start;
	float n = (0.0f - shootline.start.Z) / dir.Z;
	auto xy_point = shootline.start + dir * n;

	// convert to block positions
	// The shootline is a bit strange. Should be ((X + 5) / 10)
	const float half_tile = TILESIZE / 2.0f - 2.0f;
	xy_point.X = ( xy_point.X + half_tile) / TILESIZE;
	xy_point.Y = (-xy_point.Y + half_tile) / TILESIZE;
	//printf("pointed: %f, %f, %f\n", xy_point.X, xy_point.Y, xy_point.Z);

	auto world = m_gui->getClient()->getWorld();
	if (!world->isValidPosition(xy_point.X, xy_point.Y))
		return false;

	bp.X = xy_point.X;
	bp.Y = xy_point.Y;
	return true;
}

video::ITexture *SceneGameplay::generateTexture(const std::string &text, u32 color, u32 bgcolor)
{
	char key[255];
	snprintf(key, sizeof(key), "%s:%X:%X", text.c_str(), color, bgcolor);

	auto it = m_cached_textures.find(key);
	if (it != m_cached_textures.end())
		return it->second;

	core::stringw textw;
	core::multibyteToWString(textw, text.c_str());

	auto driver = m_gui->driver;
	auto dim = m_gui->font->getDimension(textw.c_str());
	dim.Width += 2;

	auto texture = driver->addRenderTargetTexture(dim); //, "rt", video::ECF_A8R8G8B8);
	driver->setRenderTarget(texture, true, true, video::SColor(bgcolor));

	m_gui->font->draw(textw.c_str(), core::recti(core::vector2di(2,0), dim), 0xFF555555); // Shadow
	m_gui->font->draw(textw.c_str(), core::recti(core::vector2di(1,-1), dim), color);

	driver->setRenderTarget(nullptr, video::ECBF_ALL);

	m_cached_textures.emplace(key, texture);
	return texture;
}


void SceneGameplay::updatePlayerlist()
{
	auto world = m_gui->getClient()->getWorld();
	if (!m_dirty_playerlist || !world)
		return;

	m_dirty_playerlist = false;

	auto gui = m_gui->guienv;
	auto root = gui->getRootGUIElement();

	const auto wsize = m_gui->window_size;

	// Player names
	{
		if (auto *e = root->getElementFromId(ID_ListPlayers))
			root->removeChild(e);

		core::recti rect(
			core::vector2di(SIZEW, 50),
			core::dimension2du(wsize.Width - SIZEW, 100)
		);

		auto e = gui->addListBox(rect, nullptr, ID_ListPlayers);

		const auto list = m_gui->getClient()->getPlayerList();

		// TODO FIXME: rank sorting first, alphabetical sorting after.
		for (auto &it : *list.ptr()) {
			core::stringw wstr;
			core::multibyteToWString(wstr, it.second->name.c_str());
			u32 i = e->addItem(wstr.c_str());
			PlayerFlags pf = it.second->getFlags();
			e->setItemOverrideColor(i, pf.getColor());
		}
	}


	// Add world ID and online count
	{
		if (auto *e = root->getElementFromId(ID_LabelTitle))
			root->removeChild(e);

		core::recti rect_text(
			core::vector2di(SIZEW, 5),
			core::dimension2du(wsize.Width - SIZEW, 45)
		);
		const auto &meta = world->getMeta();
		std::string src_text;
		if (!meta.title.empty())
			src_text.append(meta.title);
		else
			src_text.append("(Untitled)");
		src_text.append("\r\nID: " + meta.id);
		src_text.append(" | Owner: " + meta.owner);

		core::stringw dst_text;
		core::multibyteToWString(dst_text, src_text.c_str());

		auto e = gui->addStaticText(dst_text.c_str(), rect_text);
		e->setID(ID_LabelTitle);
		e->setOverrideColor(Gui::COLOR_ON_BG);
	}

	// Copy ID button
	{
		if (auto *e = root->getElementFromId(ID_BtnCopyId))
			root->removeChild(e);

		core::recti rect(
			core::vector2di(wsize.Width - 24, 22),
			core::dimension2du(22, 22)
		);

		auto e = gui->addButton(rect, nullptr, ID_BtnCopyId);
		e->setImage(m_gui->driver->getTexture("assets/textures/icon_copy.png"));
		e->setScaleImage(true);
		e->setUseAlphaChannel(true);
		e->setToolTipText(L"Copy World ID");
	}
}


std::wstring SceneGameplay::joinChatHistoryText()
{
	// Avoid high CPU usage due to XXL history
	while (m_chat_history_text.size() > 50) {
		m_chat_history_text.pop_front();
	}

	size_t length = 0;
	for (const std::wstring &str : m_chat_history_text) {
		length += str.size(); // includes '\n'
	}

	std::wstring out;
	out.reserve(length);

	for (const std::wstring &str : m_chat_history_text) {
		out.append(str);
	}

	return out;
}


void SceneGameplay::updateChatHistory()
{
	if (!m_chat_history_dirty)
		return;

	m_chat_history_dirty = false;

	// GUI elements must be updated in sync with the render thread to avoid segfaults
	std::wstring text = joinChatHistoryText();

	auto root = m_gui->guienv->getRootGUIElement();
	auto chathistory = root->getElementFromId(ID_TextChatHistory);
	chathistory->setText(text.c_str());
}
