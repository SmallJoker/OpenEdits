#pragma once

#include "core/operators.h" // PositionRange
#include "core/script/scriptevent_fwd.h"
#include "core/types.h" // bid_t
#include <vector2d.h>
#include <string>
#include <vector>

struct BlockParams;
struct BlockProperties;
struct BlockUpdate;
struct lua_State;
class BlockManager;
class Environment;
class MediaManager;
class Player;
class ScriptEventManager;
class SmileyManager;
class World;

class Script {
public:
	static const int SCRIPT_API_VERSION;

	enum Type {
		ST_UNKNOWN,
		ST_SERVER,
		ST_CLIENT
	};

	Script(BlockManager *bmgr, Type type);
	virtual ~Script();

	bool init();
	void close();

	Type getScriptType() const { return m_scripttype; }
	virtual int getAPIversion() const = 0;
	lua_State *getState() const { return m_lua; }
	const BlockManager *getBlockMgr() const { return m_bmgr; }
	ScriptEventManager *getSEMgr() const { return m_emgr; }

	void setMediaMgr(MediaManager *media) { m_media = media; }
	/// @return non-NULL on success
	const char *getAssetPath(const char *name);
	/// Safe file loader
	bool loadFromAsset(const std::string &asset_name);

	virtual bool isElevated() const = 0;
	virtual Player *getMyPlayer() const = 0;

protected:
	void checkIsDuringLoad();
	virtual void initSpecifics() {}
	virtual void closeSpecifics() {}
	virtual Environment *getEnv() { return nullptr; }

	// -------- For unittests
public:
	/// Setter for `env.test_mode` (unittests)
	void setTestMode(const std::string &value);
	/// Getter for `env.test_feedback` (unittests)
	std::string popTestFeedback();
	static int popErrorCount();

	// UNSAFE. Accepts any path.
	/// returns true on success
	bool loadFromFile(const std::string &filename);

	bool hide_global_table = true;

	// -------- Registration
protected:
	/// Includes another script file (asset from cache or disk)
	static int l_include(lua_State *L);
	static int l_require_asset(lua_State *L);
	static int l_register_smileys(lua_State *L);
	static int l_register_pack(lua_State *L);
	static int l_change_block(lua_State *L);
private:
	int m_private_include_depth = 0;


	// -------- Smiley
public:
	void setSmileyMgr(SmileyManager *mgr) { m_smileymgr = mgr; }
	const SmileyManager *getSmileyMgr() const { return m_smileymgr; }

protected:
	SmileyManager *m_smileymgr = nullptr;


	// -------- Callbacks
public:
	void onScriptsLoaded();
protected:
	virtual void implOnScriptsLoaded();

public:
	void onStep(double abstime);

	/// Falls back to id=0 if `props` has no intersect callback
	void onIntersect(const BlockProperties *props);
	void onIntersectOnce(blockpos_t pos, const BlockProperties *props);

	struct CollisionInfo {
		const BlockProperties *props = nullptr;
		int tiletype;
		blockpos_t pos;
		bool is_x = false;
	};
	/// Returns a valid value of BlockProperties::CollisionType
	int onCollide(CollisionInfo ci);
protected:
	/// Returns `true` on success
	/// On success with `nargs > 0`, `lua_settop` must be called manually.
	/// The returned arguments are at -nargs, -nargs+1, -nargs+2, ...
	bool callFunction(int ref, int nres, const char *dbg, int nargs, bool is_block = false);


	// -------- World / events
protected:
	void getPositionRange(int idx, PositionRange &range);

public:
	struct EventDest {
		bool is_player;
		union {
			Player *player;
			World *world;
		};
	};

	/// Reads a `ScriptEvent` from Lua at `idx`.
	void readScriptEvent(EventDest &dst, ScriptEvent &se, int idx) const;

	/// `is_player == false`: args start at #1.
	/// `is_player == true`:  args start at #2.
	void implSendEvent(EventDest dst);
	/// Returns `true` on success
	virtual bool implPredictEvent(const ScriptEvent &se) = 0;

	/// returns how many values were read
	static int readBlockParams(lua_State *L, int idx, BlockParams &params);
	/// returns the amount of pushed values
	static int writeBlockParams(lua_State *L, const BlockParams &params);

protected:
	/// Returns the count of Lua return values
	virtual int implWorldSetTile(PositionRange range,
		const BlockProperties &props, int tile) = 0;


protected:
	static int l_register_event(lua_State *L);
	static int l_send_event(lua_State *L);
	static int l_predict_event(lua_State *L);

public:
	/// Player-placed blocks. Does not include world load, clear or equivalent.
	bool onBlockPlace(const BlockUpdate &bi);
	/// World load, clear
	void onWorldData(World *world);
protected:
	static int l_world_get_id(lua_State *L);
	static int l_world_get_size(lua_State *L);
	static int l_world_get_block(lua_State *L);
	static int l_world_get_blocks_in_range(lua_State *L);
	static int l_world_get_params(lua_State *L);
	static int l_world_set_tile(lua_State *L);


	// -------- Player API
public:
	void setPlayer(Player *player);
	void setWorld(World *world)
	{
		*m_player = nullptr;
		m_world = world;
	}
	void removePlayer(Player *player);

	virtual void implSendTeleport(Player *player, core::vector2df pos) const {}

	// Callbacks
	void onPlayerEvent(const char *event, Player *player);
	void onPlayerEventB(const char *event, Player *player, bool arg);

protected:
	void pushCurrentPlayerRef();
	inline Player *getCurrentPlayer() const { return m_player ? *m_player : nullptr; }

	static int l_world_find_player(lua_State *L);
	static int l_world_get_players(lua_State *L);

	Player **m_player = nullptr; //< this sits inside a PlayerRef


	// -------- Members
protected:
	const Type m_scripttype;

	lua_State *m_lua = nullptr;
	BlockManager *m_bmgr = nullptr;
	MediaManager *m_media = nullptr;
	World *m_world = nullptr;

	ScriptEventManager *m_emgr = nullptr; // owned

	bid_t m_last_block_id = Block::ID_INVALID;

	int m_ref_on_step = -2, // LUA_NOREF
		m_ref_on_block_place = -2,
		m_ref_on_world_data = -2,
		m_ref_on_player_event = -2;

	bool m_loading_complete = false;
};
