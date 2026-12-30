#include "guiscript.h"
#include "guiscript_internal.h"

#include "guibuilder.h"
#include "client/client.h"
#include "client/gameevent.h"
#include "core/blockmanager.h"
#include "core/script/script_utils.h"
#include "guilayout/guilayout_irrlicht.h"
#include "particles.h" // for the dtor
// Irrlicht includes
#include <IEventReceiver.h> // SEvent
#include <IGUIElement.h>
#include <IGUIEnvironment.h>

using namespace guilayout;
using namespace ScriptUtils;

struct HudElement {
	~HudElement()
	{
		if (lua_ref != LUA_NOREF)
			abort();
	}

	void remove(lua_State *L)
	{
		if (lua_ref >= 0)
			luaL_unref(L, LUA_REGISTRYINDEX, lua_ref);
		lua_ref = LUA_NOREF;
		removal_requested = true;

		// Still visible?
	}

	int lua_ref = LUA_NOREF;
	std::string backtrace; //< information to throw later

	EPtr layout_element;
	bool processed = false;
	bool removal_requested = false;
};

Logger guiscript_logger("GuiScript", LL_WARN);
static Logger &logger = guiscript_logger;

GuiScript::GuiScript(BlockManager *bmgr, gui::IGUIEnvironment *env) :
	ClientScript(bmgr), m_guienv(env)
{
}

GuiScript::~GuiScript()
{
	refreshHUD(true);
	removeParticles();
}

void GuiScript::initSpecifics()
{
	ClientScript::initSpecifics();
	lua_State *L = m_lua;

#define FIELD_SET_FUNC(prefix, name) \
	field_set_function(L, #name, GuiScript::l_ ## prefix ## name)

	lua_newtable(L);
	FIELD_SET_FUNC(gui_, set_hud);
	FIELD_SET_FUNC(gui_, remove_hud);
	FIELD_SET_FUNC(gui_, play_sound);
	FIELD_SET_FUNC(gui_, select_block);
	FIELD_SET_FUNC(gui_, set_hotbar);
	FIELD_SET_FUNC(gui_, spawn_particles);
	lua_setglobal(L, "gui");

#undef FIELD_SET_FUNC
}

void GuiScript::closeSpecifics()
{
	ClientScript::closeSpecifics();
}

void GuiScript::linkWithGui(BlockUpdate *bu)
{
	m_block_update = bu;
}

bool GuiScript::OnEvent(const SEvent &e)
{
	if (e.EventType == EET_GUI_EVENT && e.GUIEvent.EventType == gui::EGET_EDITBOX_CHANGED) {
		auto ie = e.GUIEvent.Caller;
		auto e = IGUIElementWrapper::find_wrapper(m_le_root.get(), ie);
		// find out whether we should listen
		if (!e || !m_props)
			goto nomatch;

		core::stringc ctext;
		wStringToUTF8(ctext, ie->getText());

		// Call "on_input" and retrieve the new value from the "values" table
		onInput(ie->getName(), ctext.c_str());

		m_le_root->doRecursive([this] (Element *e_raw) -> bool {
			if (auto e = dynamic_cast<IGUIElementWrapper *>(e_raw)) {
				GuiBuilder::update_input_value(m_lua, m_props->ref_gui_def, e->getElement());
			}
			return true; // continue
		});
		return true; // handled entirely
	}

nomatch:
	return false;
}

/// Returns `true` on success
static bool prepare_gui_cb(lua_State *L, const char *name, const BlockProperties *props)
{
	if (props->ref_gui_def < 0)
		return false; // nothing to do

	lua_rawgeti(L, LUA_REGISTRYINDEX, CUSTOM_RIDX_TRACEBACK); // @1

	logger(LL_INFO, "%s, id=%d", name, props->id);
	lua_rawgeti(L, LUA_REGISTRYINDEX, props->ref_gui_def); // @2
	lua_getfield(L, -1, name); // @3, function
	if (lua_isnil(L, -1)) {
		lua_pop(L, 3);
		return false;
	}

	return true;
}

void GuiScript::onInput(const char *k, const char *v)
{
	if (!m_props)
		return;

	lua_State *L = m_lua;
	const int top = lua_gettop(L);
	if (!prepare_gui_cb(L, "on_input", m_props))
		return;

	lua_getfield(L, -2, "values"); // arg 1
	lua_pushstring(L, k); // arg 2
	lua_pushstring(L, v); // arg 3

	int status = lua_pcall(L, 3, 0, top + 1);
	if (status != 0) {
		const char *err = lua_tostring(L, -1);
		logger(LL_ERROR, "%s", err);
	}
	lua_settop(L, top);
}

bool GuiScript::onPlace(blockpos_t pos)
{
	if (!m_block_update)
		return false;

	auto props = m_bmgr->getProps(m_block_update->getId());
	if (!props)
		return false;

	lua_State *L = m_lua;
	const int top = lua_gettop(L);
	if (!prepare_gui_cb(L, "on_place", props))
		return true;

	lua_getfield(L, -2, "values"); // arg 1
	lua_pushinteger(L, pos.X); // arg 2
	lua_pushinteger(L, pos.Y); // arg 3

	int status = lua_pcall(L, 3, 0, top + 1);
	if (status != 0) {
		const char *err = lua_tostring(L, -1);
		logger(LL_ERROR, "block=%d. %s", props->id, err);
	}
	lua_settop(L, top);
	return status == 0;
}

bool GuiScript::fromBlockUpdate()
{
	if (!m_block_update)
		return false;

	auto props = m_bmgr->getProps(m_block_update->getId());
	if (!props)
		return false;

	lua_State *L = m_lua;
	const int top = lua_gettop(L);
	if (!prepare_gui_cb(L, "from_block", props))
		return true;

	lua_getfield(L, -2, "values"); // arg 1
	int nargs = 1;
	nargs += writeBlockParams(m_lua, m_block_update->params);

	int status = lua_pcall(L, nargs, 0, top + 1);
	if (status != 0) {
		const char *err = lua_tostring(L, -1);
		logger(LL_ERROR, "block=%d. %s", props->id, err);
	}
	lua_settop(L, top);

	if (m_props == props && m_le_root) {
		// Update visible fields
		m_le_root->doRecursive([this] (Element *e_raw) -> bool {
			if (auto e = dynamic_cast<IGUIElementWrapper *>(e_raw)) {
				GuiBuilder::update_input_value(m_lua, m_props->ref_gui_def, e->getElement());
			}
			return true; // continue
		});
	}
	return status == 0;
}

guilayout::Element *GuiScript::openGUI(bid_t block_id, gui::IGUIElement *parent)
{
	m_le_root = nullptr;

	m_props = m_bmgr->getProps(block_id);
	if (!m_props || !m_props->have_gui)
		return nullptr; // no GUI

	lua_State *L = m_lua;
	const int top = lua_gettop(L);

	GuiBuilder builder(L, m_guienv);
	m_le_root = builder.show(m_props->ref_gui_def, parent);

	ASSERT_FORCED(lua_gettop(L) == top, "unbalanced stack!");
	return m_le_root.get();
}

// -------------- Static Lua functions -------------

int GuiScript::l_gui_set_hud(lua_State *L)
{
	MESSY_CPP_EXCEPTIONS_START
	GuiScript *script = static_cast<GuiScript *>(get_script(L));
	int id = -1;
	if (!lua_isnil(L, 1))
		id = luaL_checkinteger(L, 1);
	luaL_checktype(L, 2, LUA_TTABLE);

	HudElement &hud = get_free_slot(L, "HUD", script->m_hud_elements, script->m_hud_id_next, id);
	hud.remove(L);

	{
		lua_rawgeti(L, LUA_REGISTRYINDEX, CUSTOM_RIDX_TRACEBACK);
		lua_call(L, 0, 1);
		hud.backtrace = lua_tostring(L, -1);
		lua_pop(L, 1);
	}

	{
		lua_pushvalue(L, 2);
		hud.lua_ref = luaL_ref(L, LUA_REGISTRYINDEX);
		if (hud.lua_ref < 0)
			luaL_error(L, "Failed to reference HUD table id=%d\n", id);
	}

	hud.processed = false;
	hud.removal_requested = false;
	lua_pushinteger(L, id);
	return 1;
	MESSY_CPP_EXCEPTIONS_END
}

int GuiScript::l_gui_remove_hud(lua_State *L)
{
	MESSY_CPP_EXCEPTIONS_START
	GuiScript *script = static_cast<GuiScript *>(get_script(L));
	int id = luaL_checkinteger(L, 1);

	auto &hud_map = script->m_hud_elements;

	bool ret = false;
	auto it = hud_map.find(id);
	if (it != hud_map.end()) {
		it->second.remove(L);
		ret = true;
	} else {
		logger(LL_WARN, "%s: Cannot find HUD id=%d", __func__, id);
	}
	lua_pushboolean(L, ret);
	return 1;
	MESSY_CPP_EXCEPTIONS_END
}

int GuiScript::l_gui_play_sound(lua_State *L)
{
	MESSY_CPP_EXCEPTIONS_START
	GuiScript *script = static_cast<GuiScript *>(get_script(L));

	const char *sound_name = luaL_checkstring(L, 1);
	GameEvent e(GameEvent::C2G_SOUND_PLAY);
	auto sound = (e.sound = new SoundSpec(sound_name));

	if (!lua_isnoneornil(L, 2)) {
		luaL_checktype(L, 2, LUA_TTABLE);

		// "modifier" table

		lua_getfield(L, 2, "pitch");
		if (!lua_isnil(L, -1))
			sound->pitch = luaL_checknumber(L, -1);
		lua_pop(L, 1);

		if (get_check_field_or_nil(L, 2, "absolute", LUA_TBOOLEAN))
			sound->pos_absolute = lua_toboolean(L, -1);
		lua_pop(L, 1);

		if (get_check_field_or_nil(L, 2, "pos", LUA_TTABLE)) {
			lua_rawgeti(L, -1, 1);
			lua_rawgeti(L, -2, 2);
			sound->pos.X = luaL_checknumber(L, -2);
			sound->pos.Y = luaL_checknumber(L, -1);
			lua_pop(L, 2);
		}
		lua_pop(L, 1);
	}

	if (!script->m_client)
		luaL_error(L, "missing client");

	script->m_client->sendNewEvent(e);
	return 0;
	MESSY_CPP_EXCEPTIONS_END
}

int GuiScript::l_gui_select_block(lua_State *L)
{
	MESSY_CPP_EXCEPTIONS_START
	GuiScript *script = static_cast<GuiScript *>(get_script(L));
	bool block_id_provided = false;
	bid_t block_id;
	if (!lua_isnil(L, 1)) {
		block_id = luaL_checkinteger(L, 1);
		block_id_provided = true;
	}

	BlockUpdate bu_fallback(script->m_bmgr);
	BlockUpdate *bu = script->m_block_update;
	if (!bu)
		bu = &bu_fallback;

	if (block_id_provided) {
		if (!bu->set(block_id))
			luaL_error(L, "invalid block_id=%d", block_id);
	}

	Script::readBlockParams(L, 2, bu->params);
	return 0;
	MESSY_CPP_EXCEPTIONS_END
}

int GuiScript::l_gui_set_hotbar(lua_State *L)
{
	MESSY_CPP_EXCEPTIONS_START
	GuiScript *script = static_cast<GuiScript *>(get_script(L));
	auto &list = script->hotbar_blocks;
	list.clear();

	for (lua_pushnil(L); lua_next(L, 1); lua_pop(L, 1)) {
		// key @ -2, value @ -1
		bid_t block_id = lua_tonumber(L, -1); // downcast
		list.emplace_back(block_id);
	}

	if (list.size() > 20) {
		logger(LL_WARN, "Too many hotbar blocks (n=%zu)", list.size());
		list.resize(20);
	}

	return 0;
	MESSY_CPP_EXCEPTIONS_END
}



// -------------- HUD Elements -------------

void GuiScript::refreshHUD(bool do_remove)
{
	logger(LL_DEBUG, "%s: %d", __func__, (int)do_remove);

	lua_State *L = m_lua;
	for (auto &it : m_hud_elements) {
		HudElement &hud = it.second;

		if (do_remove) {
			hud.remove(L);
		} else {
			// Use same Lua table to rebuild
			hud.processed = false;
		}
	}

	if (do_remove)
		m_hud_elements.clear();
}

void GuiScript::updateHUD(std::array<s16, 4> area)
{
	lua_State *L = m_lua;
	gui::IGUIElement *root = m_guienv->getRootGUIElement();
	GuiBuilder builder(L, m_guienv);
	std::vector<int> to_remove;

	int count_processed = 0;

	for (auto &it : m_hud_elements) {
		HudElement &hud = it.second;

		if (hud.removal_requested) {
			hud.remove(L);
			to_remove.emplace_back(it.first);
			continue;
		}

		if (!hud.processed) {
			hud.processed = true;
			count_processed++;

			const int top = lua_gettop(L);
			hud.layout_element = builder.show(hud.lua_ref, root);
			if (hud.layout_element) {
				hud.layout_element->start(area);
			} else {
				logger(LL_INFO, "HUD id=%d failed to create. %s",
					it.first, hud.backtrace.c_str()
				);
			}
			ASSERT_FORCED(lua_gettop(L) == top, "unbalanced stack!");
		}
	}

	for (int id : to_remove)
		m_hud_elements.erase(id);

	if (count_processed > 0 || !to_remove.empty()) {
		logger(LL_DEBUG, "%s: rm=%d, proc=%d, visible=%d", __func__,
			(int)to_remove.size(), count_processed, (int)m_hud_elements.size()
		);
	}
}

void GuiScript::drawHUDElementsDebug(IrrlichtDevice *device) const
{
	for (auto &it : m_hud_elements) {
		if (!it.second.layout_element)
			continue;

		guilayout::IGUIElementWrapper::draw_wireframe(it.second.layout_element.get(), device, 0xFF00FF00);
	}
}
