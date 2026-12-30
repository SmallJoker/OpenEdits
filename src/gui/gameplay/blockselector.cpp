#include "blockselector.h"
#include "gameplay.h"

#include "core/blockmanager.h"
#include "core/world.h" // BlockUpdate
#include "gui/guiscript.h"
#include "gui/guilayout/guilayout.h"
// Irrlicht includes
#include <IGUIButton.h>
#include <IGUIEditBox.h>
#include <IGUIEnvironment.h>
#include <IGUIImage.h>
#include <IGUITabControl.h>
#include <ITexture.h>
#include <IVideoDriver.h>

enum ElementId : int {
	ID_HOTBAR_0 = 300, // Counted by button number
	ID_SHOWMORE = 320, // [+] [-] button
	ID_TabControl,
	ID_SPECIFIC_POPUPS_START,
		ID_ScriptElements,
	ID_SPECIFIC_POPUPS_END,

	ID_SELECTOR_TAB_0, // Offset for BlockDrawType tabs
	ID_SELECTOR_0 = 400, // Offset for the block ID
	ID_SELECTOR_MAX = ID_SELECTOR_0 + 1200,
};

static const core::dimension2di BTN_SIZE(30, 30);

SceneBlockSelector::SceneBlockSelector(SceneGameplay *parent, gui::IGUIEnvironment *gui) :
	m_selected(g_blockmanager)
{
	m_gameplay = parent;
	m_gui = gui;
	m_guiscript = m_gameplay->getGUI()->script;

	if (m_guiscript)
		m_guiscript->linkWithGui(&m_selected);
}

SceneBlockSelector::~SceneBlockSelector()
{
	if (m_guiscript)
		m_guiscript->linkWithGui(&m_selected);
}

void SceneBlockSelector::draw()
{
	m_enabled = m_do_enable;
	if (!m_enabled)
		return;

	if (m_hotbar_ids.empty()) {
		if (m_guiscript)
			m_hotbar_ids = m_guiscript->hotbar_blocks;

		if (m_hotbar_ids.empty())
			m_hotbar_ids = { 0, 9, 10, 2, 4, 48, 46, 67 };
	}

	core::recti rect(
		m_hotbar_pos,
		BTN_SIZE
	);

	for (size_t i = 0; i < m_hotbar_ids.size(); ++i) {
		drawBlockButton(m_hotbar_ids[i], rect, nullptr, ID_HOTBAR_0 + i);

		rect += core::vector2di(BTN_SIZE.Width, 0);
	}

	// Nice small gap
	rect += core::vector2di(5, 0);
	m_showmore = m_gui->addButton(rect, nullptr, ID_SHOWMORE);
	m_showmore->setToolTipText(L"Toogle block selector");
	drawBlockSelector();

	m_highlight = m_gui->addImage(rect);
	// Texture size must match BTN_SIZE to display properly
	m_highlight->setImage(m_gui->getVideoDriver()->getTexture("assets/textures/selected_30px.png"));
	m_highlight->setScaleImage(true);
	selectBlockId(m_selected.getId(), false);

	m_dragged_img = m_gui->addImage(core::recti(0, 0, 0, 0));
	m_dragged_img->setScaleImage(true);
	m_dragged_img->setUseAlphaChannel(true);
	m_dragged_img->setVisible(false);
}

// Maybe helpful for focused script-provided inputs. Unused for now, as a reminder.
static void editbox_move_to_end(gui::IGUIElement *element)
{
	SEvent ev {};
	ev.EventType = EET_KEY_INPUT_EVENT;
	ev.KeyInput.PressedDown = true;
	ev.KeyInput.Key = KEY_END;
	element->OnEvent(ev);
}

bool SceneBlockSelector::toggleScriptElements(const SEvent &e)
{
	if (!m_guiscript)
		return false;

	auto props = m_guiscript->getCurrentProps();
	auto elem = m_showmore->getElementFromId(ID_ScriptElements, true);
	if (elem) {
		m_guiscript->closeGUI();
		elem->remove();

		if (props && props->id == m_selected.getId())
			return true; // just close
		// open another one
	}

	auto parent = e.GUIEvent.Caller; // block button
	auto tab = m_gui->addTab(core::recti(), parent, ID_ScriptElements);
	auto *le_root = m_guiscript->openGUI(m_selected.getId(), tab);
	if (!le_root) {
		// No GUI
		tab->remove();
		return false;
	}

	auto skin = m_gui->getSkin();
	tab->setBackgroundColor(skin->getColor(gui::EGDC_3D_FACE));
	tab->setDrawBackground(true);
	tab->setNotClipped(true);

	le_root->getMinSize(false, false);

	s32 w = le_root->min_size[0] * 1.1f + 4;
	s32 h = le_root->min_size[1] * 1.2f + 4;
	core::recti rect_tab(
		core::vector2di((-w + BTN_SIZE.Width) / 2, BTN_SIZE.Height + 3),
		core::dimension2di(w, h)
	);
	tab->setRelativePosition(rect_tab);

	le_root->start({
		3, 2,
		(s16)(w - 3),
		(s16)(h - 2)
	});
	// Prevent covering the dialog by nearby buttons.
	parent->getParent()->bringToFront(parent);
	return true;
}

bool SceneBlockSelector::OnEvent(const SEvent &e)
{
	if (!m_enabled)
		return false;

	if (m_guiscript) {
		(void)m_guiscript->OnEvent(e);
	}

	if (e.EventType == EET_MOUSE_INPUT_EVENT) {
		m_mouse_pos = core::vector2di{ e.MouseInput.X, e.MouseInput.Y };
		updateDraggedImg();

		switch (e.MouseInput.Event) {
			case EMIE_LMOUSE_PRESSED_DOWN:
			{
				// Avoid click-through
				core::vector2di pos(e.MouseInput.X, e.MouseInput.Y);
				auto element = m_showmore->getElementFromPoint(pos);
				s32 id = element ? element->getID() : 0;
				if (id >= ID_SELECTOR_0 && id < ID_SELECTOR_MAX) {
					m_dragged_bid = id - ID_SELECTOR_0;
					m_dragged_start = pos;
				}
			}
			break;
			case EMIE_LMOUSE_LEFT_UP:
			{
				if (m_dragged_bid == Block::ID_INVALID)
					break;
				bid_t dragged_bid = m_dragged_bid;
				m_dragged_bid = Block::ID_INVALID;
				updateDraggedImg();

				// Copy dragged block to hotbar
				core::vector2di pos(e.MouseInput.X, e.MouseInput.Y);
				auto root = m_gui->getRootGUIElement();
				auto element = root->getElementFromPoint(pos);
				if (setHotbarBlock(element, dragged_bid))
					return true;
			}
			break;
			default: break;
		}
	}
	if (e.EventType == EET_GUI_EVENT && e.GUIEvent.EventType == gui::EGET_BUTTON_CLICKED) {
		auto btn = e.GUIEvent.Caller;
		int id = btn->getID();
		// Select one from the hotbar
		if (selectBlockId(id, true)) {
			m_gui->setFocus(nullptr);
			return true;
		}
		if (id >= ID_SELECTOR_0 && id < ID_SELECTOR_MAX) {
			// Almost the same as with the hotbar
			if (!selectBlockId(id - ID_SELECTOR_0, false))
				return false;

			if (toggleScriptElements(e))
				return true;
		}
		// Show/hide block selector
		if (id == ID_SHOWMORE) {
			toggleShowMore();
			return true;
		}
	}
	if (e.EventType == EET_GUI_EVENT && e.GUIEvent.EventType == gui::EGET_TAB_CHANGED) {
		auto element = (gui::IGUITabControl *)e.GUIEvent.Caller;
		m_last_selected_tab = element->getActiveTab();
	}
	if (e.EventType == EET_KEY_INPUT_EVENT) {
		if (e.KeyInput.Key == KEY_ESCAPE && e.KeyInput.PressedDown) {
			// close whatever is open in bringToFront
			if (m_showmore && m_show_selector) {
				for (s32 id = ID_SPECIFIC_POPUPS_START + 1; id < ID_SPECIFIC_POPUPS_END; ++id) {
					auto e = m_showmore->getElementFromId(id, true);
					if (e) {
						m_gui->setFocus(nullptr);
						e->remove();
						return true;
					}
				}

				toggleShowMore();
				return true;
			}
		}

		{
			// Let it be eaten by the edit box
			auto element = m_gui->getFocus();
			if (element && element->getType() == gui::EGUIET_EDIT_BOX)
				return false;
		}

		if (!e.KeyInput.PressedDown || e.KeyInput.Shift)
			return false;

		switch (e.KeyInput.Key) {
			case KEY_KEY_E:
			case KEY_TAB:
				toggleShowMore();
				return true;
			case KEY_KEY_1:
			case KEY_KEY_2:
			case KEY_KEY_3:
			case KEY_KEY_4:
			case KEY_KEY_5:
			case KEY_KEY_6:
			case KEY_KEY_7:
			case KEY_KEY_8:
			case KEY_KEY_9:
				{
					int id = e.KeyInput.Key - KEY_KEY_1 + ID_HOTBAR_0;
					if (selectBlockId(id, true))
						return true;
				}
				break;
			default: break;
		}
	}
	return false;
}

void SceneBlockSelector::toggleShowMore()
{
	m_show_selector ^= true;
	drawBlockSelector();
}

void SceneBlockSelector::setEraseMode(bool erase)
{
	if (erase)
		selectBlockId(0, false);
	else
		selectBlockId(m_selected.getId(), false);
}

void SceneBlockSelector::setParamsFromBlock(bid_t block_id, BlockParams &params)
{
	if (!g_blockmanager->getProps(block_id))
		return;

	bool found = false;
	for (auto id : m_hotbar_ids) {
		if (id == block_id) {
			found = true;
			break;
		}
	}

	if (!found) {
		// Update the last slot
		auto root = m_gui->getRootGUIElement();
		auto e = root->getElementFromId(ID_HOTBAR_0 + m_hotbar_ids.size() - 1);
		if (!setHotbarBlock(e, block_id))
			return;
	}

	if (!selectBlockId(block_id, false))
		return;

	m_selected.params = params;

	if (m_guiscript)
		m_guiscript->fromBlockUpdate();
}

void SceneBlockSelector::getBlockUpdate(blockpos_t pos, Block b, BlockUpdate &bu)
{
	if (m_selected_erase) {
		bu.setErase(b.id == 0);
		return;
	}

	if (m_guiscript && m_guiscript->onPlace(pos)) {
		// Did something. No-op.
	}

	bu = m_selected;
}

static video::ITexture *make_pressed_image(video::IVideoDriver *driver, video::ITexture *source)
{
	static std::map<video::ITexture *, video::ITexture *> cache;

	auto it = cache.find(source);
	if (it != cache.end())
		return it->second;

	auto dim = source->getOriginalSize();
	video::IImage *img = driver->createImage(source,
		core::vector2di(),
		core::dimension2du(dim.Height, dim.Height)
	);

	for (u32 y = 0; y < dim.Height; ++y)
	for (u32 x = 0; x < dim.Width; ++x) {
		auto color = img->getPixel(x, y);
		color.setRed(color.getRed() * 0.7f);
		color.setGreen(color.getGreen() * 0.7f);
		color.setBlue(color.getBlue() * 0.7f);
		img->setPixel(x, y, color);
	}

	char buf[255];
	snprintf(buf, sizeof(buf), "%p__pressed", source);

	video::ITexture *out = driver->addTexture(buf, img);
	img->drop();

	cache.emplace(source, out);
	return out;
}

bool SceneBlockSelector::drawBlockButton(bid_t bid, const core::recti &rect, gui::IGUIElement *parent, int id)
{
	auto e = m_gui->addButton(rect, parent, id);

	int tooltip_len = 0;
	char tooltip[100];

	auto props = g_blockmanager->getProps(bid);
	if (props) {
		video::ITexture *texture = props->tiles[0].textures[0];

		auto dim = texture->getOriginalSize();
		core::recti rect(
			core::vector2di(0, 0),
			core::dimension2di(dim.Height, dim.Height)
		);
		e->setImage(texture, rect);
		e->setScaleImage(true);
		e->setUseAlphaChannel(false);
		e->setDrawBorder(false);
		e->setPressedImage(make_pressed_image(m_gui->getVideoDriver(), texture));

		tooltip_len = snprintf(tooltip, sizeof(tooltip), "Pack: %s\nBlock ID: %i\nTile count: %zu"
			"\nCallbacks:%s%s%s%s%s",
			props->pack->name.c_str(),
			bid,
			props->tiles.size(),
			props->haveOnIntersectOnce() ? " intersect_once" : "",
			props->haveOnIntersect()     ? " intersect" : "",
			props->haveOnCollide()       ? " collide" : "",
			props->haveGetVisuals()      ? " visuals" : "",
			props->ref_gui_def      >= 0 ? " gui" : ""
		);
	} else {
		tooltip_len = snprintf(tooltip, sizeof(tooltip), "UNKNOWN BLOCK\nBlock ID: %i", bid);
		e->setText(L"E");
	}

	if (tooltip_len > 0) {
		std::wstring tooltip_w;
		utf8_to_wide(tooltip_w, tooltip);
		e->setToolTipText(tooltip_w.c_str());
	}
	return !!props;
}


void SceneBlockSelector::drawBlockSelector()
{
	if (!m_enabled)
		return;

	m_gui->setFocus(nullptr);
	m_showmore->removeAllChildren();
	if (!m_show_selector) {
		m_showmore->setText(L"+");
		return;
	}
	m_showmore->setText(L"-");

	static const core::vector2di SPACING(7, 7);
	struct TabData {
		const wchar_t *name;
		gui::IGUIElement *tab = nullptr;
		core::vector2di pos;
	} tabs_data[(int)BlockDrawType::Invalid] = {
		{ L"Solid" },
		{ L"Action" },
		{ L"Decoration" },
		{ L"Background" },
	};

	const core::dimension2di content_size(550, 150);
	const int offset_x = m_showmore->getAbsolutePosition().UpperLeftCorner.X;
	const int content_pos_x = (m_gameplay->getDrawArea().LowerRightCorner.X - content_size.Width) / 2;
	core::recti rect_tab(
		core::vector2di(std::max(content_pos_x, 10) - offset_x, -150 - 5),
		content_size
	);

	// Prepare to add tabs
	auto skin = m_gui->getSkin();
	video::SColor color(skin->getColor(gui::EGDC_3D_SHADOW));

	auto tc = m_gui->addTabControl(rect_tab, m_showmore);
	tc->setID(ID_TabControl);
	tc->setTabHeight(30);
	tc->setNotClipped(true);
	m_gui->getRootGUIElement()->bringToFront(m_showmore);

	// Add category tabs
	for (TabData &td : tabs_data) {
		auto e = tc->addTab(td.name, (&td - tabs_data) + ID_SELECTOR_TAB_0);
		e->setBackgroundColor(color);
		e->setDrawBackground(true);
		td.tab = e;
		td.pos = SPACING;
	}
	tc->setActiveTab(m_last_selected_tab);

	// Iterate through packs
	auto &packs = g_blockmanager->getPacks();
	for (auto pack : packs) {
		if (pack->default_type == BlockDrawType::Invalid)
			continue;

		TabData &td = tabs_data[(int)pack->default_type];
		int required_width = SPACING.X + BTN_SIZE.Width * pack->block_ids.size();
		if (td.pos.X + required_width  > content_size.Width) {
			// does not fit into the current row, move to the next one
			td.pos.X = SPACING.X;
			td.pos.Y += BTN_SIZE.Height + SPACING.Y;
		}

		core::recti rect_b(td.pos, BTN_SIZE);
		for (bid_t bid : pack->block_ids) {
			drawBlockButton(bid, rect_b, td.tab, ID_SELECTOR_0 + (int)bid);
			rect_b += core::vector2di(BTN_SIZE.Width, 0);
		}
		td.pos.X += required_width;
	}
}

bool SceneBlockSelector::selectBlockId(int what, bool is_element_id)
{
	if (!m_enabled)
		return false;

	bid_t selected;
	s32 hotbar_index = -1;
	if (is_element_id) {
		// Get block ID from element ID
		if (what < ID_HOTBAR_0 || what >= ID_HOTBAR_0 + (int)m_hotbar_ids.size())
			return false;

		hotbar_index = what - ID_HOTBAR_0;
		selected = m_hotbar_ids.at(hotbar_index);
	} else {
		// Try to get element ID based on block ID
		selected = what;
		for (size_t i = 0; i < m_hotbar_ids.size(); ++i) {
			if (m_hotbar_ids[i] == selected) {
				hotbar_index = i;
				break;
			}
		}
	}

	if (hotbar_index >= 0) {
		m_highlight->setVisible(true);
		m_highlight->setRelativePosition(
			m_hotbar_pos + core::vector2di(BTN_SIZE.Width * hotbar_index, 0)
		);
	} else {
		m_highlight->setVisible(false);
	}

	m_selected_erase = (selected == 0);
	if (!m_selected_erase)
		m_selected.set(selected);
	return true;
}

bool SceneBlockSelector::setHotbarBlock(gui::IGUIElement *e, bid_t block_id)
{
	if (!e)
		return false;

	const s32 id = e->getID();
	if (id < ID_HOTBAR_0 || id >= ID_HOTBAR_0 + (int)m_hotbar_ids.size())
		return false;

	auto root = m_gui->getRootGUIElement();

	m_hotbar_ids.at(id - ID_HOTBAR_0) = block_id;

	// Update button image
	auto rect = e->getAbsoluteClippingRect();
	root->removeChild(e);
	drawBlockButton(block_id, rect, nullptr, id);

	// Make it so that the selector texture is always above
	root->bringToFront(m_highlight);
	return true;
}


void SceneBlockSelector::updateDraggedImg()
{
	if (!m_dragged_img)
		return;

	const bool was_visible = m_dragged_img->isVisible();
	bool visible = (m_dragged_bid != Block::ID_INVALID);
	s32 diff_sq = m_dragged_start.getDistanceFromSQ(m_mouse_pos);

	visible &= (diff_sq > 5 * 5);

	m_dragged_img->setVisible(visible);
	if (!visible)
		return;

	m_dragged_img->setRelativePosition(core::recti(
		m_mouse_pos - (BTN_SIZE / 2),
		BTN_SIZE
	));

	if (was_visible)
		return;

	auto props = g_blockmanager->getProps(m_dragged_bid);
	video::ITexture *tex = props
		? props->tiles[0].textures[0]
		: g_blockmanager->getMissingTexture();

	m_dragged_img->setImage(tex);
	m_gui->getRootGUIElement()->bringToFront(m_dragged_img);
}
