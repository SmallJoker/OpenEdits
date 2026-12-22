#include "script.h"
#include "script_utils.h"
#include "scriptevent.h"
#include "core/blockmanager.h"
#include "core/packet.h"
#include "core/player.h"
#include "core/world.h"
#include "core/worldmeta.h"
#include <algorithm> // std::find

using namespace ScriptUtils;

static Logger &logger = script_logger;

void Script::getPositionRange(int idx, PositionRange &range)
{
	lua_State *L = m_lua;

	using O = PositionRange::Operator;
	using T = PositionRange::Type;

	int combined = luaL_checkinteger(L, idx);
	int type = combined & T::PRT_MASK;
	int op   = combined & O::PROP_MASK;
	if (combined < 0 || type >= T::PRT_MAX_INVALID)
		luaL_error(L, "PRT out of range");
	if (op >= O::PROP_MAX_INVALID)
		luaL_error(L, "PROP out of range");

	auto read_pos = [&] (blockpos_t size, int iidx, blockpos_t *pos) {
		float x = std::max<float>(0, luaL_checknumber(L, iidx + 0) + 0.5f);
		float y = std::max<float>(0, luaL_checknumber(L, iidx + 1) + 0.5f);

		pos->X = std::min<u16>(x, size.X); // floor
		pos->Y = std::min<u16>(y, size.Y);
	};

	range.op   = (O)op;
	range.type = (T)type;
	switch (range.type) {
		case T::PRT_ONE_BLOCK:
			range.minp.X = luaL_checknumber(L, idx + 1) + 0.5f;
			range.minp.Y = luaL_checknumber(L, idx + 2) + 0.5f;
			break;
		case T::PRT_AREA: {
			World *world = m_world;
			ASSERT_FORCED(world, "no world");
			read_pos(world->getSize(), idx + 1, &range.minp);
			read_pos(world->getSize(), idx + 3, &range.maxp);
		} break;
		case T::PRT_CIRCLE: {
			World *world = m_world;
			ASSERT_FORCED(world, "no world");
			read_pos(world->getSize(), idx + 1, &range.minp);
			range.radius = luaL_checknumber(L, idx + 3);
		} break;
		case T::PRT_ENTIRE_WORLD:
			break;
		case T::PRT_MAX_INVALID:
		case T::PRT_MASK:
			// should not occur
			return;
	}
}

void Script::readScriptEvent(EventDest &dst, ScriptEvent &se, int idx) const
{
	se = m_emgr->readEventFromLua(idx);
	const bool is_player_specific = se.first & SEF_HAVE_ACTOR;

	// Treat `env.send_event(...)` the same as `env.player:send_event(...)`,
	// reject the opposite.
	if (dst.is_player && !is_player_specific)
		throw std::runtime_error("wrong send_event used");

	if (is_player_specific && se.second.peer_id == 0) {
		// Add current player as actor
		const Player *origin = getCurrentPlayer();
		if (!origin)
			throw std::runtime_error("missing origin player");

		se.second.peer_id = origin->peer_id;
	}
}

void Script::implSendEvent(EventDest dst)
{
	Player *to_player = nullptr;
	World *to_world = nullptr;
	if (dst.is_player) {
		to_player = dst.player;
		ASSERT_FORCED(to_player, "no player");
	} else {
		to_world = dst.world;
		ASSERT_FORCED(to_world, "no world");
	}

	logger(LL_DEBUG, "%s(%d)", __func__, (int)dst.is_player);

	const bool IS_CLIENT = (m_scripttype == Script::ST_CLIENT);
	if (IS_CLIENT) {
		// The client shall use `env.send_event`.
		if (dst.is_player)
			throw std::runtime_error("for server only");
	}

	ScriptEvent se;
	readScriptEvent(dst, se, dst.is_player ? 2 : 1);

	if (IS_CLIENT) {
		// Use my outgoing queue, don't use WorldMeta.
		to_player = getMyPlayer();
	}

	std::unique_ptr<ScriptEventMap> *dst_map = nullptr;
	if (to_player) {
		// Single target
		dst_map = &to_player->script_events_to_send;
	} else {
		// Stuff to broadcast
		dst_map = &to_world->getMeta().script_events_to_send;
	}

	if (!dst_map->get())
		dst_map->reset(new ScriptEventMap());

	// overwrite if exists
	(*dst_map)->insert_or_assign(se.first, std::move(se.second));
}

int Script::readBlockParams(lua_State *L, int idx, BlockParams &params)
{
	using Type = BlockParams::Type;
	switch (params.getType()) {
		case Type::None:
			return 0;
		case Type::STR16:
			{
				size_t len;
				const char *ptr = luaL_checklstring(L, idx, &len);
				params.text->assign(ptr, len);
			}
			return 1;
		case Type::U8:
			params.param_u8 = luaL_checkint(L, idx);
			return 1;
		case Type::U8U8U8:
			params.teleporter.rotation = luaL_checkint(L, idx);
			params.teleporter.id       = luaL_checkint(L, idx + 1);
			params.teleporter.dst_id   = luaL_checkint(L, idx + 2);
			return 3;
		case Type::INVALID:
			break;
		// DO NOT USE default CASE
	}

	luaL_error(L, "unhandled type=%d", params.getType());
	return 0;
}

int Script::writeBlockParams(lua_State *L, const BlockParams &params)
{
	using Type = BlockParams::Type;
	switch (params.getType()) {
		case Type::None:
			return 0;
		case Type::STR16:
			lua_pushstring(L, params.text->c_str());
			return 1;
		case Type::U8:
			lua_pushinteger(L, params.param_u8);
			return 1;
		case Type::U8U8U8:
			lua_pushinteger(L, params.teleporter.rotation);
			lua_pushinteger(L, params.teleporter.id);
			lua_pushinteger(L, params.teleporter.dst_id);
			return 3;
		case Type::INVALID:
			break;
		// DO NOT USE default CASE
	}

	luaL_error(L, "unhandled type=%d", params.getType());
	return 0;
}

int Script::l_register_event(lua_State *L)
{
	MESSY_CPP_EXCEPTIONS_START
	Script *script = get_script(L);
	script->checkIsDuringLoad();

	int event_id_raw = luaL_checkinteger(L, 1);
	uint16_t event_id = (uint16_t)event_id_raw;
	if (event_id_raw != event_id || event_id_raw == UINT16_MAX)
		luaL_error(L, "event id=%d is out of range", event_id);

	// Index 2: placeholder.

	auto &defs = script->m_emgr->getDefs();
	auto [it, is_new] = defs.insert({ event_id, {} });
	auto &def = it->second;
	if (!is_new) {
		logger(LL_WARN, "%s: overwriting id=%d", __func__, event_id);
		def = ScriptEventManager::EventDef();
	}

	const int stack_max = lua_gettop(L);
	for (int idx = 2; idx < stack_max; /*nop*/) {
		int type = luaL_checkinteger(L, ++idx);

		using Type = BlockParams::Type;
		switch ((Type)type) {
			case Type::None:
			case Type::STR16:
			case Type::U8:
			case Type::U8U8U8:
				goto good;
			case Type::INVALID:
				break;
			// DO NOT USE default CASE
		}

		throw std::runtime_error("unknown type");
	good:
		logger_off(LL_DEBUG, "%s: id=%d, type=%d", __func__, event_id, type);
		def.types.push_back((Type)type);
	}

	logger(LL_DEBUG, "%s: id=%d, #types=%zu", __func__, event_id, def.types.size());

	// Return the event ID
	lua_pushinteger(L, event_id);
	return 1;
	MESSY_CPP_EXCEPTIONS_END
}

int Script::l_send_event(lua_State *L)
{
	// World-wide events
	MESSY_CPP_EXCEPTIONS_START
	Script *script = get_script(L);

	script->implSendEvent({
		.is_player = false,
		.world = script->m_world
	});
	return 0;
	MESSY_CPP_EXCEPTIONS_END
}

int Script::l_predict_event(lua_State *L)
{
	// World-wide events
	Script *script = get_script(L);

	if (script->getScriptType() == ST_SERVER) {
		lua_pushboolean(L, true);
		return 1;
	}

	MESSY_CPP_EXCEPTIONS_START
	EventDest dst {
		.is_player = false,
		.world = script->m_world
	};

	ScriptEvent se;
	script->readScriptEvent(dst, se, 1);
	bool success = script->implPredictEvent(se);
	lua_pushboolean(L, success);
	return 1;
	MESSY_CPP_EXCEPTIONS_END
}

bool Script::onBlockPlace(const BlockUpdate &bu)
{
	bool ret = true;

	if (m_ref_on_block_place < 0)
		return ret; // not defined

	lua_State *L = m_lua;

	const blockpos_t pos = bu.pos;
	const bid_t id = bu.getId();
	m_last_block_id = id;

	lua_pushinteger(L, pos.X);
	lua_pushinteger(L, pos.Y);
	if (bu.isBackground()) {
		lua_pushnil(L); // fg
		lua_pushinteger(L, id); // bg
	} else {
		lua_pushinteger(L, id);
		lua_pushnil(L);
	}
	if (!callFunction(m_ref_on_block_place, 1, "on_block_place", 4, true))
		return ret;

	logger(LL_DEBUG, "%s: (%d,%d) id=%d", __func__, pos.X, pos.Y, id);

	// First return value @ -1
	if (!lua_isnil(L, -1)) {
		if (m_scripttype == Script::ST_CLIENT)
			luaL_error(L, "disallowed return value");
		ret = lua_toboolean(L, -1);
	}

	lua_settop(L, 0);
	return ret;
}

void Script::onWorldData(World *world)
{
	if (m_ref_on_world_data < 0)
		return;

	setWorld(world);

	if (!callFunction(m_ref_on_world_data, 0, "on_world_data", 0, false))
		return;

	lua_settop(m_lua, 0);
}

int Script::l_world_get_id(lua_State *L)
{
	Script *script = get_script(L);
	const World *world = script->m_world;
	if (world) {
		lua_pushstring(L, world->getMeta().id.c_str());
	} else {
		lua_pushnil(L);
	}
	return 1;
}

int Script::l_world_get_size(lua_State *L)
{
	MESSY_CPP_EXCEPTIONS_START
	Script *script = get_script(L);

	World *world = script->m_world;
	ASSERT_FORCED(world, "no world");

	blockpos_t size = world->getSize();
	lua_pushinteger(L, size.X);
	lua_pushinteger(L, size.Y);

	MESSY_CPP_EXCEPTIONS_END
	return 2;
}

int Script::l_world_get_block(lua_State *L)
{
	MESSY_CPP_EXCEPTIONS_START
	Script *script = get_script(L);

	blockpos_t pos;
	if (!lua_isnil(L, 1)) {
		// automatic floor
		pos.X = luaL_checknumber(L, 1) + 0.5f;
		pos.Y = luaL_checknumber(L, 2) + 0.5f;
	} else {
		Player *player = script->getCurrentPlayer();
		ASSERT_FORCED(player, "no player");
		pos = player->getCurrentBlockPos();
	}

	World *world = script->m_world;
	ASSERT_FORCED(world, "no world");

	Block b;
	if (!world->getBlock(pos, &b))
		luaL_error(L, "invalid position");

	lua_pushinteger(L, b.id);
	lua_pushinteger(L, b.tile);
	lua_pushinteger(L, b.bg);
	MESSY_CPP_EXCEPTIONS_END
	return 3;
}

int Script::l_world_get_blocks_in_range(lua_State *L)
{
	MESSY_CPP_EXCEPTIONS_START
	Script *script = get_script(L);
	World *world = script->m_world;
	ASSERT_FORCED(world, "no world");

	luaL_checktype(L, 1, LUA_TTABLE);
	luaL_checktype(L, 2, LUA_TTABLE);

	// Argument 1: Options
	struct {
		bool instances;
		bool counts;

		bool return_pos;
		bool return_tile;
		bool return_params;
	} opt;

	lua_getfield(L, 1, "instances");
	opt.instances = lua_isnil(L, -1) || lua_toboolean(L, -1);
	lua_pop(L, 1);

	lua_getfield(L, 1, "counts");
	opt.counts = !lua_isnil(L, -1) && lua_toboolean(L, -1);
	lua_pop(L, 1);

	lua_getfield(L, 1, "return_pos");
	opt.return_pos = !lua_isnil(L, -1) && lua_toboolean(L, -1);
	lua_pop(L, 1);

	lua_getfield(L, 1, "return_tile");
	opt.return_tile = !lua_isnil(L, -1) && lua_toboolean(L, -1);
	lua_pop(L, 1);

	lua_getfield(L, 1, "return_params");
	opt.return_params = !lua_isnil(L, -1) && lua_toboolean(L, -1);
	lua_pop(L, 1);

	// Argument 2: Block ID whitelist
	std::vector<bid_t> bid_whitelist;
	for (lua_pushnil(L); lua_next(L, 2); lua_pop(L, 1)) {
		// key @ -2, value @ -1
		bid_t block_id = lua_tonumber(L, -1); // downcast
		bid_whitelist.emplace_back(block_id);
	}

	std::vector<int> bid_counts;
	bid_counts.resize(bid_whitelist.size());

	// Argument 3: Range
	PositionRange range;
	script->getPositionRange(3, range);

	if (opt.instances)
		lua_createtable(L, 100, 0); // guessed average
	else
		lua_pushnil(L);

	const int value_count = 0
		+ 1 // block_Id
		+ 2 * opt.return_pos
		+ 1 * opt.return_tile
		+ 2 * opt.return_params; // guessed average

	int ret_index = 0;
	blockpos_t pos;
	Block b;
	for (bool ok = range.iteratorStart(world, &pos); ok; ok = range.iteratorNext(&pos)) {
		world->getBlock(pos, &b);
		auto it = std::find(bid_whitelist.begin(), bid_whitelist.end(), b.id);
		if (it == bid_whitelist.end())
			continue;

		bid_counts[it - bid_whitelist.begin()]++;

		if (!opt.instances)
			continue;

		lua_createtable(L, value_count, 0);
		int n = 1; // b.id
		lua_pushinteger(L, b.id);

		if (opt.return_pos) {
			lua_pushinteger(L, pos.X);
			lua_pushinteger(L, pos.Y);
			n += 2;
		}

		if (opt.return_tile) {
			lua_pushinteger(L, b.tile);
			++n;
		}

		if (opt.return_params) {
			auto params = world->getParamsPtr(pos);
			if (params)
				n += Script::writeBlockParams(L, *params);
		}

		// Traverse the stack backwards to insert the pushed values
		while (n --> 0) {
			// insert the topmost value
			lua_rawseti(L,
				-n - 2, // position of the table
				n + 1  // table index
			);
		}

		luaL_checktype(L, -1, LUA_TTABLE); // sanity check
		lua_rawseti(L, -2, ++ret_index);
	}

	if (opt.counts) {
		lua_createtable(L, bid_counts.size(), 0);
		for (size_t i = 0; i < bid_whitelist.size(); ++i) {
			lua_pushinteger(L, bid_whitelist[i]);
			lua_pushinteger(L, bid_counts[i]);
			lua_rawset(L, -3);
		}
	} else {
		lua_pushnil(L);
	}

	MESSY_CPP_EXCEPTIONS_END
	return 2;
}

int Script::l_world_get_params(lua_State *L)
{
	logger(LL_DEBUG, "-> call %s\n", __func__);

	Script *script = get_script(L);
	World *world = script->m_world;
	ASSERT_FORCED(world, "no world");

	blockpos_t pos;
	pos.X = luaL_checknumber(L, 1) + 0.5f;
	pos.Y = luaL_checknumber(L, 2) + 0.5f;

	const BlockParams *params = world->getParamsPtr(pos);
	if (!params)
		return 0;

	return Script::writeBlockParams(L, *params);
}

int Script::l_world_set_tile(lua_State *L)
{
	logger(LL_DEBUG, "-> call %s\n", __func__);

	Script *script = get_script(L);

	int block_id = luaL_checkinteger(L, 1);
	int tile     = luaL_checkinteger(L, 2); // may be negative for PROP_ADD

	const BlockProperties *props = script->getBlockMgr()->getProps(block_id);
	if (!props)
		luaL_error(L, "unknown block_id=%d", block_id);

	PositionRange range;
	script->getPositionRange(3, range);

	return script->implWorldSetTile(range, *props, tile);
}
