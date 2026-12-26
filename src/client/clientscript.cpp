#include "clientscript.h"
#include "client.h" // for clearTileCacheFor
#include "tilecache.h"
#include "core/player.h"
#include "core/script/playerref.h"
#include "core/script/scriptevent.h"
#include "core/script/script_utils.h"
#include "core/blockmanager.h"
#include "core/profiler.h"
#include "core/world.h"

using namespace ScriptUtils;

static Logger &logger = script_logger;

void ClientScript::initSpecifics()
{
	ASSERT_FORCED(m_client, "Missing Client");

	lua_State *L = m_lua;

	PlayerRef::doRegister(L);
	pushCurrentPlayerRef();

	lua_getglobal(L, "env");
	{
		lua_pushinteger(L, m_client->getServerAPIversion());
		lua_setfield(L, -2, "SERVER_API_VERSION");

		field_set_function(L, "is_me", ClientScript::l_is_me);

		lua_getfield(L, -1, "world");
		{
			field_set_function(L, "update_tiles", ClientScript::l_world_update_tiles);
		}
		lua_pop(L, 1); // world
	}
	lua_pop(L, 1); // env
}

void ClientScript::closeSpecifics()
{
}

int ClientScript::getAPIversion() const
{
	ASSERT_FORCED(m_client, "missing Client");
	return std::min<int>(
		Script::SCRIPT_API_VERSION,
		m_client->getServerAPIversion()
	);
}


Environment *ClientScript::getEnv()
{
	return m_client;
}

int ClientScript::l_is_me(lua_State *L)
{
	ClientScript *script = (ClientScript *)get_script(L);
	const Player *p_me = script->m_my_player;
	if (!p_me)
		luaL_error(L, "player not initialized");

	lua_pushboolean(L, p_me == script->getCurrentPlayer());
	return 1;
}

int ClientScript::l_world_update_tiles(lua_State *L)
{
	MESSY_CPP_EXCEPTIONS_START
	ClientScript *script = (ClientScript *)get_script(L);
	if (!script->isCurrentlyMe())
		luaL_error(L, "wrong player");

	for (lua_pushnil(L); lua_next(L, 1); lua_pop(L, 1)) {
		// key @ -2, value @ -1
		bid_t block_id = lua_tonumber(L, -1); // downcast
		script->m_client->clearTileCacheFor(block_id);
	}
	MESSY_CPP_EXCEPTIONS_END
	return 0;
}

bool ClientScript::implPredictEvent(const ScriptEvent &se)
{
	const bool is_player_specific = se.first & SEF_HAVE_ACTOR;
	Player *player = is_player_specific ? getCurrentPlayer() : m_my_player;
	if (!player)
		throw std::runtime_error("no player");

	bool do_predict = true;
	for (const auto &pred : player->script_event_predictions) {
		if (pred.se.first == se.first) {
			do_predict = false;
			break;
		}
	}
	logger(LL_DEBUG, "%s: event_id=%d, actor=%d, run?=%d",
		__func__, se.first, se.second.peer_id, (int)do_predict
	);
	if (!do_predict)
		return false;

	player->script_event_predictions.emplace_back(
		se, true // ScriptEventPrediction
	);

	try {
		invoked_by_server = true;
		getSEMgr()->runLuaEventCallback(se);
	} catch (...) {
		invoked_by_server = false;
		throw;
	}
	return true;
}

int ClientScript::implWorldSetTile(PositionRange range,
	const BlockProperties &props, int tile)
{
	lua_State *L = m_lua;
	World *world = m_world;
	if (!world)
		luaL_error(L, "no world");

	if (props.tile_dependent_physics && !invoked_by_server) {
		// The server must broadcast this change to all players so they
		// cannot get out of sync (prediction errors)
		luaL_error(L, "Block tile change must be initiated by server");
		return 0;
	}
	// else: We may do it locally for smooth gameplay experience

	bool modified = world->setBlockTiles(invoked_by_server, range, props, tile);
	lua_pushboolean(L, modified);
	return 1;
}

void ClientScript::getVisuals(const BlockProperties *props, const BlockParams &params,
	TileCacheEntry *tce)
{
	if (!props || !tce)
		return;
	if (props->ref_get_visuals == LUA_NOREF)
		return;

	static Profiler profiler(__func__);
	ScopeProfiler sp(profiler);

	m_last_block_id = props->id;

	lua_State *L = m_lua;

	lua_pushinteger(L, tce->tile);
	int nargs = 1 + writeBlockParams(L, params);
	if (!callFunction(props->ref_get_visuals, 2, "get_visuals", nargs, true))
		return;

	int new_tile = tce->tile;

	// First return value @ -2
	if (lua_isnumber(L, -2)) {
		new_tile = lua_tonumber(L, -2);
	}
	// Second return value @ -1
	if (!lua_isnil(L, -1)) {
		std::string str = lua_tostring(L, -1);
		if (str.size() > 200) {
			logger(LL_WARN, "%s(id=%d): overlay str too long", __func__, props->id);
			str = str.substr(0, 200);
		}
		tce->overlay = std::move(str);
	}

	if (new_tile != tce->tile) {
		if (props->tile_dependent_physics) {
			// tile must be changed by the server!
			logger(LL_ERROR, "%s(id=%d): Block tile change must be initiated by server",
				__func__, props->id);
		} else {
			tce->tile = new_tile;
		}
	}

	logger(LL_DEBUG, "%s: id=%d -> tile=%d, str=%s", __func__,
		props->id, tce->tile, tce->overlay.c_str());

	lua_settop(L, 0);
}

