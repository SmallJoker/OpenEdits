#include "script.h"
#include "script_utils.h"
#include "core/blockmanager.h"

using namespace ScriptUtils;

static Logger &logger = script_logger;

// -------------- Static Lua functions -------------

namespace {
	struct BlockID {
		bid_t id;
		//const char *name;
	};
};

static BlockID pull_blockid(lua_State *L, int idx)
{
	int id = -1;
	if (lua_isnumber(L, idx)) {
		id = lua_tonumber(L, idx);
	} else {
		// maybe add string indices later?
		id = check_field_int(L, -1, "id");
	}
	if (id < 0 || id >= Block::ID_INVALID)
		luaL_error(L, "Invalid block ID %d", id);

	BlockID ret;
	ret.id = id;
	return ret;
}

static BlockDrawType read_block_drawtype(lua_State *L, int idx)
{
	int type = luaL_checkint(L, idx);
	if (type < 0 || type >= (int)BlockDrawType::Invalid)
		luaL_error(L, "Invalid BlockDrawType value");
	return (BlockDrawType)type;
}

static TileOverlayType read_tile_overlay_type(lua_State *L, int idx)
{
	int type = luaL_checkint(L, idx);
	if (type < 0 || type >= (int)TileOverlayType::Invalid) {
		logger(LL_WARN, "Invalid TileOverlayType value=%d", type);
		// Fallback is OK (no impact on network protocol)
		return TileOverlayType::Invalid;
	}

	return (TileOverlayType)type;
}

// -------------- Script class functions -------------

int Script::l_include(lua_State *L)
{
	Script *script = get_script(L);
	script->checkIsDuringLoad();

	const char *asset_name = luaL_checkstring(L, 1);
	bool is_public = true;
	if (!lua_isnoneornil(L, 2)) {
		std::string scope = luaL_checkstring(L, 2);
		is_public = (scope != "server");
		// TODO: support "client"-only scripts.
	}

	if (!is_public && script->getScriptType() != ST_SERVER)
		return 0; // not available -> skip

	if (!is_public)
		script->m_private_include_depth++;

	bool ok = script->loadFromAsset(asset_name);

	if (!is_public)
		script->m_private_include_depth--;

	if (!ok)
		luaL_error(L, "Failed to load script"); // provides backtrace

	return 0;
}

int Script::l_register_pack(lua_State *L)
{
	MESSY_CPP_EXCEPTIONS_START
	Script *script = get_script(L);
	script->checkIsDuringLoad();
	script->m_last_block_id = Block::ID_INVALID;

	luaL_checktype(L, 1, LUA_TTABLE);
	const char *name = check_field_string(L, 1, "name");

	auto pack = std::make_unique<BlockPack>(name);
	lua_getfield(L, 1, "blocks");
	{
		int table = lua_gettop(L);
		for (lua_pushnil(L); lua_next(L, table); lua_pop(L, 1)) {
			// key @ -2, value @ -1
			(void)luaL_checkint(L, -2);

			BlockID id = pull_blockid(L, -1);
			// maybe add string indices later?

			pack->block_ids.push_back(id.id);
		}
	}
	lua_pop(L, 1); // blocks

	luaL_checktype(L, 1, LUA_TTABLE);
	lua_getfield(L, 1, "default_type");
	pack->default_type = read_block_drawtype(L, -1);
	lua_pop(L, 1); // table

	logger(LL_DEBUG, "%s: name=%s #blocks=%zu",
		__func__, pack->name.c_str(), pack->block_ids.size()
	);
	script->m_bmgr->registerPack(pack.release());

	MESSY_CPP_EXCEPTIONS_END
	return 0;
}

/// The tile def table must be at Lua stack index -1
static void read_tile(lua_State *L, BlockTile &tile, const BlockProperties *props)
{
	tile.is_known_tile = true;

	{
		lua_getfield(L, -1, "type");
		if (!lua_isnil(L, -1))
			tile.type = read_block_drawtype(L, -1);
		else if (tile.type == BlockDrawType::Invalid)
			tile.type = props->pack->default_type;
		lua_pop(L, 1); // type
	}

	{
		lua_getfield(L, -1, "alpha");
		if (!lua_isnil(L, -1))
			tile.have_alpha = lua_toboolean(L, -1);
		lua_pop(L, 1); // alpha
	}

	{
		lua_getfield(L, -1, "override");
		if (!lua_isnil(L, -1)) {
			luaL_checktype(L, -1, LUA_TTABLE);
			tile.visual_override.enabled = true;
			tile.visual_override.id = pull_blockid(L, -1).id;
			tile.visual_override.tile = check_field_int(L, -1, "tile");
		}
		lua_pop(L, 1); // override
	}

	{
		lua_getfield(L, -1, "animation_delay");
		if (!lua_isnil(L, -1)) {
			tile.animation_delay = luaL_checknumber(L, -1);
			if (!std::isfinite(tile.animation_delay))
				luaL_error(L, "invalid delay");
		}
		lua_pop(L, 1); // animation_delay

		lua_getfield(L, -1, "animation_count");
		if (!lua_isnil(L, -1)) {
			size_t count = (u8)luaL_checkinteger(L, -1);
			if (tile.textures.size() < count)
				tile.textures.resize(count);
		}
		lua_pop(L, 1); // animation_count
	}

	{
		lua_getfield(L, -1, "index");
		if (!lua_isnil(L, -1))
			tile.index = (s16)luaL_checkinteger(L, -1);
		lua_pop(L, 1); // skop
	}

	{
		lua_getfield(L, -1, "shader");
		if (!lua_isnil(L, -1))
			tile.shader_name = luaL_checkstring(L, -1);
		lua_pop(L, 1); // skop
	}
}

int Script::l_change_block(lua_State *L)
{
	MESSY_CPP_EXCEPTIONS_START
	Script *script = get_script(L);
	script->checkIsDuringLoad();

	const BlockID id = pull_blockid(L, 1);
	luaL_checktype(L, 2, LUA_TTABLE);

	const bid_t block_id = id.id;
	script->m_last_block_id = block_id;

	BlockProperties *props = script->m_bmgr->getPropsForModification(block_id);
	if (!props)
		return luaL_error(L, "block_id=%i not found", block_id);

	// ---------- Physics


	function_ref_from_field(L, 2, "on_intersect_once", props->ref_intersect_once);
	function_ref_from_field(L, 2, "on_intersect",      props->ref_on_intersect);
	function_ref_from_field(L, 2, "on_collide",        props->ref_on_collide);

	lua_getfield(L, 2, "viscosity");
	if (!lua_isnil(L, -1)) {
		lua_Number viscosity = luaL_checknumber(L, -1);
		props->viscosity = viscosity;
	}
	lua_pop(L, 1);

	// ---------- Audiovisuals

	lua_getfield(L, 2, "minimap_color");
	if (!lua_isnil(L, -1)) {
		lua_Integer minimap_color = luaL_checkinteger(L, -1);
		props->color = minimap_color;
	}
	lua_pop(L, 1);

	lua_getfield(L, 2, "tiles");
	if (!lua_isnil(L, -1)) {
		int table = lua_gettop(L);
		luaL_checktype(L, table, LUA_TTABLE);
		auto &tiles = props->tiles;

		// Allow selective changes, e.g. [2] = { type = ..., alpha = ... }
		lua_pushnil(L);
		while (lua_next(L, table)) {
			// key @ -2, value @ -1?
			luaL_checktype(L, -1, LUA_TTABLE);
			size_t i = luaL_checkint(L, -2) - 1;
			if (i >= tiles.size())
				tiles.resize(i + 1);
			if (i > Block::TILES_MAX)
				luaL_error(L, "max=%d tile count exceeded. block_id=%d", Block::TILES_MAX, id);

			BlockTile &tile = tiles.at(i);
			tile = BlockTile(); // reset this def
			read_tile(L, tile, props);

			lua_pop(L, 1); // value
		}
	} // else: 1 tile with default type
	lua_pop(L, 1);

	lua_getfield(L, -1, "overlay");
	if (!lua_isnil(L, -1)) {
		luaL_checktype(L, -1, LUA_TTABLE);

		lua_getfield(L, -1, "type");
		props->overlay.type = read_tile_overlay_type(L, -1);
		lua_pop(L, 1);

		lua_getfield(L, -1, "fg_color");
		if (!lua_isnil(L, -1))
			props->overlay.fg_color = luaL_checkinteger(L, -1);
		lua_pop(L, 1);

		lua_getfield(L, -1, "bg_color");
		if (!lua_isnil(L, -1))
			props->overlay.bg_color = luaL_checkinteger(L, -1);
		lua_pop(L, 1);
	}
	lua_pop(L, 1); // overlay


	// ---------- GUI

#if BUILD_CLIENT
	function_ref_from_field(L, 2, "get_visuals", props->ref_get_visuals);
	function_ref_from_field(L, 2, "gui_def",     props->ref_gui_def, LUA_TTABLE);
	if (props->ref_gui_def >= 0) {
		lua_getfield(L, -1, "gui_def");
		lua_getfield(L, -1, "type");
		props->have_gui = !lua_isnil(L, -1);
		lua_pop(L, 2);
	}
#endif
	if (!BUILD_CLIENT) {
		(void)get_check_field_or_nil(L, 2, "get_visuals", LUA_TFUNCTION);
		(void)get_check_field_or_nil(L, 2, "gui_def",     LUA_TTABLE);
		lua_pop(L, 2);
	}

	lua_getfield(L, 2, "gui_def");
	check_gui_def(L, -1);
	lua_pop(L, 1);


	// ---------- Other

	lua_getfield(L, 2, "params");
	if (!lua_isnil(L, -1)) {
		int value = luaL_checkinteger(L, -1);
		if (value < 0 || value > (int)BlockParams::Type::INVALID)
			luaL_error(L, "Invalid params type");
		props->paramtypes = (BlockParams::Type)value;
	}
	lua_pop(L, 1);

	logger(LL_DEBUG, "Changed block_id=%i\n", block_id);

	MESSY_CPP_EXCEPTIONS_END
	return 0;
}
