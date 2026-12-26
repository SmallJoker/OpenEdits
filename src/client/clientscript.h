#pragma once

#include "core/script/script.h"

class Client;
struct TileCacheEntry;

class ClientScript : public Script {
public:
	ClientScript(BlockManager *bmgr) :
		Script(bmgr, ST_CLIENT) {}

	void initSpecifics() override;
	void closeSpecifics() override;

	int getAPIversion() const override;

	void setClient(Client *cli) { m_client = cli; }
	void setMyPlayer(Player *player) { m_my_player = player; }

	bool isElevated() const override { return invoked_by_server; }
	Player *getMyPlayer() const override { return m_my_player; }

	bool invoked_by_server = false; /// server-sent events.

protected:
	Environment *getEnv() override;

	inline bool isCurrentlyMe() const { return getCurrentPlayer() == m_my_player; }

	static int l_is_me(lua_State *L);
	static int l_world_update_tiles(lua_State *L);

	bool implPredictEvent(const ScriptEvent &se) override;

	int implWorldSetTile(PositionRange range,
		const BlockProperties &props, int tile) override;

	// -------- Callbacks
public:
	// Returns the tile number (for now)
	void getVisuals(const BlockProperties *props, const BlockParams &params,
		TileCacheEntry *tce);

protected:
	Player *m_my_player = nullptr;

	Client *m_client = nullptr;
};
