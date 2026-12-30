#pragma once

#include <line3d.h>
#include <map>
#include <rect.h>
#include <vector3d.h>

namespace irr {
	namespace scene {
		class ICameraSceneNode;
		class ISceneNode;
		class ISceneManager;
	}
	namespace video {
		class ITexture;
		class SMaterial;
	}
}

using namespace irr;

class CBulkSceneNode;
class Gui;
class SceneGameplay;
struct BlockDrawData; // Internal
struct BlockTile;

class SceneWorldRender {
public:
	SceneWorldRender(SceneGameplay *parent, Gui *gui);
	~SceneWorldRender();

	void draw();
	void step(float dtime);

	core::vector3df getCameraPos() { return m_camera_pos; }
	core::line3df getShootLine(core::vector2di mousepos);

	int zoom_level = 6; ///< in 0.25 steps. 4 -> TILESIZE

	void forceRedraw();
	inline void forceShowNametags(bool v) { m_nametag_force_show = v; }

private:
	SceneGameplay *m_gameplay = nullptr;
	Gui *m_gui = nullptr;

	void setCamera(core::vector3df pos);

	scene::ISceneNode *m_blocks_node = nullptr;
	scene::ISceneNode *m_players_node = nullptr;
	scene::ICameraSceneNode *m_camera = nullptr;

	core::vector3df m_camera_pos;  // setter camera position (smoothed)
	scene::ISceneManager *m_world_smgr = nullptr;

	void drawBlocksInView();
	void assignNewForeground(BlockDrawData &bdd);
	void assignNewBackground(BlockDrawData &bdd);
	void drawBlockParams(BlockDrawData &bdd);
	CBulkSceneNode *drawBottomRightText(video::ITexture *texture);
	CBulkSceneNode *drawFullSizeText(video::ITexture *texture);

	/// Returns `true` if fully solid
	bool assignBlockTexture(const BlockTile &tile, scene::ISceneNode *node);
	core::recti m_drawn_rect; // excess area, more drawn than needed

	void updateAnimation(float dtime);
	struct Animation {
		video::SMaterial *mat = nullptr;
		size_t index = 0;
		float timer = 0;
	};
	std::map<const BlockTile *, Animation> m_animation_timers;

	void updatePlayerPositions(float dtime);
	s32 m_player_node_id_counter = 1;
	float m_nametag_show_timer = 0;
	bool m_nametag_force_show = false;

	void updateParticles(float dtime);
};
