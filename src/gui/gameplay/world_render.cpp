#include "world_render.h"
#include "gameplay.h"
#include "client/client.h"
#include "client/localplayer.h"
#include "core/blockmanager.h"
#include "core/packet.h"
#include "core/smileymanager.h"
#include "gui/CBulkSceneNode.h"
#include "gui/guiscript.h" // getParticles
#include "gui/particles.h"
// Irrlicht includes
#include "gui/CParticlesSceneNode.h"
#include <ICameraSceneNode.h>
#include <IBillboardSceneNode.h> // for players
#include <ISceneCollisionManager.h>
#include <ISceneManager.h>
#include <IVideoDriver.h>
#include <SViewFrustum.h>
#include <math.h> // std::exp

#if 1
	#define SANITY_LOG(...) printf(__VA_ARGS__)
#else
	#define SANITY_LOG(...) do {} while (0)
#endif

#if 0
	#define DEBUG_LOG(...) printf(__VA_ARGS__)
#else
	#define DEBUG_LOG(...) do {} while (0)
#endif

static constexpr core::dimension2d<f32> TILESIZE_DIM(16, 16);
#define TILESIZE (TILESIZE_DIM.Width)
static constexpr core::dimension2d<f32> DEFAULT_SMILEY_SIZE(24, 24);

// negative = towards camera
static const float ZINDEX_SMILEY[2] = {
	0, // god off
	-3
};
static const float ZINDEX_OFFSET_MY_PLAYER = -1;

static const float ZINDEX_LOOKUP[(int)BlockDrawType::Invalid + 1] = {
	2, // Solid
	2, // Action
	-2, // Decoration
	5, // Background
	0, // Invalid
};
static const float ZINDEX_SHADOW = 3;

SceneWorldRender::SceneWorldRender(SceneGameplay *parent, Gui *gui)
{
	m_gameplay = parent;
	m_gui = gui;
}

SceneWorldRender::~SceneWorldRender()
{
	if (m_world_smgr) {
		m_world_smgr->clear();
		m_world_smgr->drop();
	}
}


void SceneWorldRender::draw()
{
	if (!m_world_smgr)
		m_world_smgr = m_gui->scenemgr->createNewSceneManager(false);
	m_world_smgr->clear();

	m_animation_timers.clear();

	auto smgr = m_world_smgr;

	// Main node to keep track of all children
	m_blocks_node = smgr->addBillboardSceneNode(nullptr,
		core::dimension2d<f32>(0.01f, 0.01f),
		core::vector3df(0, 0, 0)
	);

	// Main node to keep track of all children
	m_players_node = smgr->addBillboardSceneNode(nullptr,
		core::dimension2d<f32>(0.01f, 0.01f),
		core::vector3df(0, 0, 0)
	);

	// Set up camera

	m_camera = smgr->addCameraSceneNode(nullptr);

	// TODO: Upon resize, the world sometimes blacks out, even though
	// the world scene nodes are added... ?!
	// Also: Position camera without interpolating from (0, 0).
	forceRedraw();
}

void SceneWorldRender::step(float dtime)
{
	do {
		// Update camera position before rendering
		auto player = m_gui->getClient()->getMyPlayer();
		if (!player)
			break;

		float x = player->pos.X *  TILESIZE;
		float y = player->pos.Y * -TILESIZE;
		if (player->did_jerk || m_drawn_rect.getArea() == 0) {
			m_camera_pos.X = x;
			m_camera_pos.Y = y;
		} else {
			float damp = 1.0f - std::exp(-dtime / 0.2f);
			float dx = x - m_camera_pos.X;
			float dy = y - m_camera_pos.Y;
			// Do not move the camera on subtle changes
			if (std::abs(dx) * zoom_level > TILESIZE * 2)
				m_camera_pos.X += dx * damp;
			if (std::abs(dy) * zoom_level > TILESIZE * 2)
				m_camera_pos.Y += dy * damp;
		}

		setCamera(m_camera_pos);
	} while (false);

	// Actually draw the world contents

	updateAnimation(dtime);
	drawBlocksInView();
	updatePlayerPositions(dtime);
	updateParticles(dtime);

	zoom_level = std::clamp(zoom_level, 3, 10);

	{
		auto draw_area = m_gameplay->getDrawArea();
		auto old_viewport = m_gui->driver->getViewPort();
		m_gui->driver->setViewPort(draw_area);

		core::matrix4 proj;
		proj.buildProjectionMatrixOrthoLH(
			draw_area.getWidth() / (zoom_level * 0.25f),
			draw_area.getHeight() / (zoom_level * 0.25f),
			100, 1000);
		m_camera->setProjectionMatrix(proj, true);

		m_world_smgr->drawAll();

		m_gui->driver->setViewPort(old_viewport);
	}
}


core::line3df SceneWorldRender::getShootLine(core::vector2di mousepos)
{
	auto old_viewport = m_gui->driver->getViewPort();
	m_gui->driver->setViewPort(m_gameplay->getDrawArea());

	auto shootline = m_world_smgr
			->getSceneCollisionManager()
			->getRayFromScreenCoordinates(mousepos, m_camera);

	//printf("start %.1f,%.1f,%.1f\n", shootline.start.X, shootline.start.Y, shootline.start.Z);
	//printf("  end %.1f,%.1f,%.1f\n\n", shootline.end.X, shootline.end.Y, shootline.end.Z);
	m_gui->driver->setViewPort(old_viewport);

	return shootline;
}

static core::recti rect_u16_to_recti(core::rect<u16> inp)
{
	return core::recti(
		inp.UpperLeftCorner.X,  inp.UpperLeftCorner.Y,
		inp.LowerRightCorner.X, inp.LowerRightCorner.Y
	);
}

void SceneWorldRender::forceRedraw()
{
	m_drawn_rect = core::recti(0,0,0,0);
}

void SceneWorldRender::setCamera(core::vector3df pos)
{
	// Move the camera in 1 pixel steps.
	// This eliminates aliasing effects at the cost of "stutters".
	if (1) {
		const float DIV = zoom_level * 0.25f;
		// Some offset to avoid rounding down due to floating-point errors
		pos.X = std::roundf(pos.X * DIV) / DIV + 0.01f;
		pos.Y = std::roundf(pos.Y * DIV) / DIV + 0.01f;
	}

	// Z+ axis goes into the screen
	pos.Z = -100;
	m_camera->setPosition(pos);
	pos.Z = 0;
	m_camera->setTarget(pos);
	m_camera->updateAbsolutePosition();
}

struct BlockDrawData {
	struct BulkData {
		CBulkSceneNode *node = nullptr;
		CBulkSceneNode *shadow_node = nullptr;
		bool is_solid = false;
	};

	/// NOTE: Ensure there are no conflicts between the main block and the overlay!
	static inline size_t hash(bid_t block_id, size_t payload)
	{
		return (payload << 16) | block_id;
	}

	std::map<size_t, BulkData> bulk_map;

	LocalPlayer *player = nullptr;
	World *world = nullptr;

	blockpos_t pos;
	Block b;
	BulkData *bulk = nullptr;
};

void SceneWorldRender::drawBlocksInView()
{
	Client *client = m_gui->getClient();
	auto world = client->getWorld();
	if (!world)
		return;

	const int
		x_center = std::round(m_camera_pos.X /  TILESIZE),
		y_center = std::round(m_camera_pos.Y / -TILESIZE);
	int x_extent = 18,
		y_extent = 12;

	{
		// Updated in the last draw cycle (no need to set viewport now)
		const auto &panes = m_camera->getViewFrustum()->planes;
		core::vector3df center = m_camera_pos;
		center.Z = 0;

		core::vector3df intersection_x, intersection_y;
		panes[scene::SViewFrustum::VF_RIGHT_PLANE].getIntersectionWithLine(
			center, core::vector3df(1, 0, 0), intersection_x
		);
		panes[scene::SViewFrustum::VF_BOTTOM_PLANE].getIntersectionWithLine(
			center, core::vector3df(0, 1, 0), intersection_y
		);
		// Change to -2 offset for debugging
		x_extent = std::ceil(intersection_x.X /  TILESIZE) - x_center + 1;
		y_extent = std::ceil(intersection_y.Y / -TILESIZE) - y_center + 1;

		if (x_extent < 0 || y_extent < 0)
			return; // window being resized
	}

	//printf("center: %i, %i, %i, %i\n", x_center, y_center, x_extent, y_extent);

	// TODO: It is only necessary to update Block IDs that were invalidated by
	// 'env.world.update_tiles'. That will pay out in large worlds.
	client->updateAllBlockTiles(false);

	// Prevent cute little deadlock with incoming packets: player first, world after.
	PtrLock<LocalPlayer> player = client->getMyPlayer();
	SimpleLock lock(world->mutex);

	const auto world_size = world->getSize();
	const core::recti world_border(
		core::vector2di(0, 0),
		core::vector2di(world_size.X, world_size.Y)
	);

	/// Whether we rendered enough in the last iteration
	bool all_visible;
	{
		core::recti visible_rect(
			core::vector2di(x_center - x_extent, y_center - y_extent),
			core::vector2di(x_center + x_extent, y_center + y_extent)
		);
		visible_rect.clipAgainst(world_border);

		core::recti clipped = m_drawn_rect;
		clipped.clipAgainst(visible_rect); // overlapping area

		all_visible = clipped.getArea() >= visible_rect.getArea();
	}

	/// Whether the rendered blocks changed
	bool blocks_modified = world->modified_rect.isValid();
	if (blocks_modified) {
		core::recti modified = rect_u16_to_recti(world->modified_rect);
		modified.LowerRightCorner += 1; // max pos inclusive

		world->modified_rect = World::make_rect_not_modified();
		DEBUG_LOG("rect: %d,%d,%d,%d\n",
			modified.UpperLeftCorner.X, modified.UpperLeftCorner.Y,
			modified.LowerRightCorner.X, modified.LowerRightCorner.Y
		);

		blocks_modified = modified.isRectCollided(m_drawn_rect);
	}

	DEBUG_LOG("draw: modified=%d, all_visible=%d\n", blocks_modified, all_visible);
	if (!blocks_modified && all_visible)
		return;

	// Remove soon-to-be dangling pointers
	for (auto &it : m_animation_timers)
		it.second.mat = nullptr;

	m_blocks_node->removeAll();


	// Draw more than necessary to skip on render steps when moving only slightly
	m_drawn_rect = core::recti(
		core::vector2di(x_center - x_extent - 2, y_center - y_extent - 2),
		core::vector2di(x_center + x_extent + 2, y_center + y_extent + 2)
	);
	m_drawn_rect.clipAgainst(world_border);
	const auto upperleft = m_drawn_rect.UpperLeftCorner; // move to stack
	const auto lowerright = m_drawn_rect.LowerRightCorner;

	BlockDrawData bdd;
	bdd.player = player.ptr();
	bdd.world = world.get();

	// This is very slow. Isn't there a faster way to draw stuff?
	// also camera->setFar(-camera_pos.Z + 0.1) does not filter them out (bug?)
	for (int y = upperleft.Y; y <= lowerright.Y; y++)
	for (int x = upperleft.X; x <= lowerright.X; x++) {
		bdd.pos = blockpos_t(x, y);
		if (!world->getBlock(bdd.pos, &bdd.b))
			continue;

		// Let's hope those two get "optimized away"
		Block &b = bdd.b;

		bdd.bulk = nullptr;

		do {
			// Unique ID for each appearance type
			size_t tile_hash = b.tile;

			// Apply visual override
			const auto props = g_blockmanager->getProps(b.id);
			if (props) {
				const auto vo = props->getTile(b).visual_override;
				if (vo.enabled) {
					//printf("apply override id=%d tile=%d\n", b.id, b.tile);
					b.id = vo.id;
					b.tile = vo.tile;
					tile_hash = vo.tile;
				}
			}

			if (b.id != 0) {
				size_t hash_node_id = BlockDrawData::hash(bdd.b.id, tile_hash);
				bdd.bulk = &bdd.bulk_map[hash_node_id];
				if (!bdd.bulk->node) {
					// Yet not cached: Add.
					assignNewForeground(bdd);
				}

				bdd.bulk->node->addTile({x, -y});
			}

			drawBlockParams(bdd);
		} while (false);

		{
			// Add background

			bdd.bulk = &bdd.bulk_map[b.bg];
			if (!bdd.bulk->node) {
				// Yet not cached: Add.
				assignNewBackground(bdd);
			}

			bdd.bulk->node->addTile({x, -y});
		}
	}

	for (auto &kv : bdd.bulk_map) {
		if (kv.second.shadow_node) {
			kv.second.shadow_node->copyTilesFrom(kv.second.node, 0x7F000000);
		}
	}
}

static const BlockTile FALLBACK_TILE;

void SceneWorldRender::assignNewForeground(BlockDrawData &bdd)
{
	auto smgr = m_gui->scenemgr;

	const BlockProperties *props = g_blockmanager->getProps(bdd.b.id);
	const BlockTile &tile = props ? props->getTileRef(bdd.b) : FALLBACK_TILE;
	auto z = ZINDEX_LOOKUP[(int)tile.type];

	// New scene node
	bdd.bulk->node = new CBulkSceneNode(m_blocks_node, smgr, -1,
		core::vector3df(0, 0, z),
		TILESIZE_DIM
	);
	bdd.bulk->node->drop();
	bdd.bulk->is_solid = assignBlockTexture(tile, bdd.bulk->node);

	//bdd.bulk->node->setDebugDataVisible(scene::EDS_BBOX);

	{
		// Add shadow.
		auto node = new CBulkSceneNode(m_blocks_node, smgr, -1,
			core::vector3df(TILESIZE * 0.15f, -TILESIZE * 0.15f, ZINDEX_SHADOW),
			TILESIZE_DIM
		);
		node->drop();

		// Render the same
		node->getMaterial(0) = bdd.bulk->node->getMaterial(0);

		// Except that we want semi-transparent shadows. Blend (vertex * texture) alpha.
		node->getMaterial(0).MaterialType = video::EMT_ONETEXTURE_BLEND;
		node->getMaterial(0).MaterialTypeParam = video::pack_textureBlendFunc(
			video::EBF_SRC_ALPHA, video::EBF_ONE_MINUS_SRC_ALPHA,
			video::EMFN_MODULATE_1X, video::EAS_VERTEX_COLOR | video::EAS_TEXTURE
		);

		bdd.bulk->shadow_node = node;
	}
}

void SceneWorldRender::assignNewBackground(BlockDrawData &bdd)
{
	auto smgr = m_gui->scenemgr;

	const BlockProperties *props = g_blockmanager->getProps(bdd.b.bg);
	const BlockTile &tile = props
		? props->tiles[0] // backgrounds cannot change (yet?)
		: FALLBACK_TILE;
	auto z = ZINDEX_LOOKUP[(int)BlockDrawType::Background];

	// New scene node
	bdd.bulk->node = new CBulkSceneNode(m_blocks_node, smgr, -1,
		core::vector3df(0, 0, z),
		TILESIZE_DIM
	);
	bdd.bulk->node->drop();

	// Set up scene node
	assignBlockTexture(tile, bdd.bulk->node);
}


void SceneWorldRender::drawBlockParams(BlockDrawData &bdd)
{
	const Block *b = bdd.world->getBlockPtr(bdd.pos);
	const BlockProperties *props = g_blockmanager->getProps(b->id);

	if (props && props->overlay.type == TileOverlayType::Invalid)
		return;

	const TileCacheEntry entry = m_gui->getClient()->getTileCacheMgr().getOrCache(b);
	if (entry.overlay.empty())
		return;

	DEBUG_LOG("ADD OVERLAY @ %d,%d str=%s\n",
		bdd.pos.X, bdd.pos.Y, entry.overlay.c_str()
	);

	const size_t upper_hash = 0
		| (size_t)0xFF // any tile
		| std::hash<std::string>{}(entry.overlay) << 8;
	const size_t hash_node_id = BlockDrawData::hash(b->id, upper_hash);

	auto overlay = &bdd.bulk_map[hash_node_id];
	if (!overlay->node) {
		auto texture = m_gameplay->generateTexture(
			entry.overlay.c_str(),
			props->overlay.fg_color,
			props->overlay.bg_color
		);

		switch (props->overlay.type) {
		case TileOverlayType::Text_BottomRight:
			overlay->node = drawBottomRightText(texture);
			break;
		case TileOverlayType::Text_FullSize:
			overlay->node = drawFullSizeText(texture);
			break;
		case TileOverlayType::Invalid:
			ASSERT_FORCED(false, "unreachable?");
		}
	}
	overlay->node->addTile({bdd.pos.X, -bdd.pos.Y});
}

CBulkSceneNode *SceneWorldRender::drawBottomRightText(video::ITexture *texture)
{
	auto dim_i = texture->getOriginalSize();
	core::dimension2df dim;
	dim.Height = TILESIZE * 0.4f;
	dim.Width = (float)dim_i.Width / dim_i.Height * dim.Height;

	// Align right
	auto node = new CBulkSceneNode(m_blocks_node, m_gui->scenemgr, -1,
		core::vector3df(TILESIZE - dim.Width - 1, 1, 0.5),
		TILESIZE_DIM
	);
	node->drop();

	node->setVertexSize(dim);
	node->getMaterial(0).setTexture(0, texture);
	node->getMaterial(0).MaterialType = video::EMT_TRANSPARENT_ALPHA_CHANNEL_REF;

	return node;
}

CBulkSceneNode *SceneWorldRender::drawFullSizeText(video::ITexture *texture)
{
	auto dim_i = texture->getOriginalSize();
	core::dimension2df dim;
	dim.Height = TILESIZE * 4 / 5;
	dim.Width = (float)dim_i.Width / dim_i.Height * dim.Height;

	// Align right
	auto node = new CBulkSceneNode(m_blocks_node, m_gui->scenemgr, -1,
		core::vector3df(0, (TILESIZE - dim.Height) / 2, 0.5),
		TILESIZE_DIM
	);
	node->drop();

	node->setVertexSize(dim);
	auto &mat = node->getMaterial(0);
	mat.setTexture(0, texture);
	mat.MaterialType = video::EMT_TRANSPARENT_ALPHA_CHANNEL_REF;

	return node;
}

static video::SMaterialLayer LAYER_DEFAULTS;

namespace {
struct Init {
	Init() {
		LAYER_DEFAULTS.MinFilter = video::ETMINF_LINEAR_MIPMAP_NEAREST;
		LAYER_DEFAULTS.LODBias = -6; // slightly sharper edges
		LAYER_DEFAULTS.TextureWrapU = video::ETC_MIRROR;
		LAYER_DEFAULTS.TextureWrapV = video::ETC_MIRROR;
		LAYER_DEFAULTS.TextureWrapW = video::ETC_MIRROR;
	}
} foobar;
}

bool SceneWorldRender::assignBlockTexture(const BlockTile &tile, scene::ISceneNode *node)
{
	auto &mat = node->getMaterial(0);
	mat.ZWriteEnable = video::EZW_AUTO;
	// For EMT_TRANSPARENT_ALPHA_CHANNEL_REF : alpha threshold to clip
	mat.MaterialTypeParam = 0.5f;

	mat.TextureLayers[0] = LAYER_DEFAULTS;

	size_t index = 0;
	if (tile.textures.size() > 1) {
		auto insertion = m_animation_timers.emplace(&tile, Animation());
		Animation &anim = insertion.first->second;
		anim.mat = &mat;
		index = anim.index;
	}

	video::ITexture *texture = tile.textures[index];
	if (!texture) {
		// Needed to render unknown blocks
		mat.setTexture(0, g_blockmanager->getMissingTexture());
		return true;
	}
	mat.setTexture(0, texture);

	mat.MaterialType = (video::E_MATERIAL_TYPE)SceneGameplay::get_tile_material(tile);
	return mat.MaterialType == video::EMT_SOLID;
}


void SceneWorldRender::updateAnimation(float dtime)
{
	for (auto &it : m_animation_timers) {
		Animation &anim = it.second;
		if (!anim.mat)
			continue;

		const BlockTile *tile = it.first;

		anim.timer += dtime;
		if (anim.timer < tile->animation_delay)
			continue;
		anim.timer -= tile->animation_delay;

		anim.index = (anim.index + 1) % it.first->textures.size();
		anim.mat->setTexture(0, it.first->textures[anim.index]);
	}
}

static void apply_alpha_material(video::SMaterial &mat)
{
	mat.MaterialType = video::EMT_TRANSPARENT_ALPHA_CHANNEL;
	mat.forEachTexture([](video::SMaterialLayer &layer) {
		layer.LODBias = -6;
	});
}

void SceneWorldRender::updatePlayerPositions(float dtime)
{
	Client *client = m_gui->getClient();

	auto smgr = m_world_smgr;
	auto tex_god_aura = m_gui->driver->getTexture("assets/textures/god_aura.png");
	auto tex_speech   = m_gui->driver->getTexture("assets/textures/speech_indicator.png");
	auto smileymgr = client->getSmileyMgr();

	do {
		if (m_nametag_force_show) {
			m_nametag_show_timer = 420; // show it
			break;
		}

		// Hide nametags after a certain duration
		// Nested because "getMyPlayer" contains a lock
		auto me = client->getMyPlayer();
		if (!me)
			break;

		if (me->vel.getLengthSQ() < 10 * 10)
			m_nametag_show_timer += dtime;
		else
			m_nametag_show_timer = 0;
	} while (0);

	enum : s32 {
		OFFSET_FACE = 0, // in m_players_node

		// Children of the player node. Use ascending IDs such
		// that deep node ID searches do not match them by accident.
		OFFSET_GOD_AURA,
		OFFSET_NAMETAG,
		OFFSET_SPEECH,
		// free space for other player decorations (effects?)
		OFFSET_MAX = 10
	};

	std::list<scene::ISceneNode *> children = m_players_node->getChildren();
	const auto players = client->getPlayerList();
	const peer_t my_peer_id = client->getMyPeerId();
	for (auto &p_it : *players.ptr()) {
		const auto player = dynamic_cast<LocalPlayer *>(p_it.second.get());

		core::vector2di bp(player->pos.X + 0.5f, player->pos.Y + 0.5f);
		if (!m_drawn_rect.isPointInside(bp))
			continue;

		// Draw the current player in front of all others
		const float offset = ZINDEX_OFFSET_MY_PLAYER * (player->peer_id == my_peer_id);
		core::vector3df nf_pos(
			player->pos.X *  TILESIZE,
			player->pos.Y * -TILESIZE,
			ZINDEX_SMILEY[player->godmode] + offset
		);

		if (player->node_id < 0) {
			player->node_id = m_player_node_id_counter;
			m_player_node_id_counter += OFFSET_MAX;
		}

		const s32 node_id = player->node_id;

		scene::ISceneNode *nf = nullptr;
		for (auto &c : children) {
			if (c && c->getID() == (node_id + OFFSET_FACE)) {
				nf = c;
				c = nullptr; // mark as handled
			}
		}

		bool update_smiley = player->smiley.modified;
		player->smiley.modified = false;

		if (nf) {
			nf->setPosition(nf_pos);
		} else {
			// Smiley
			update_smiley = true;

			nf = smgr->addBillboardSceneNode(m_players_node,
				DEFAULT_SMILEY_SIZE,
				nf_pos,
				(node_id + OFFSET_FACE)
			);

			auto &nf_mat = nf->getMaterial(0);
			apply_alpha_material(nf_mat);

			// Add nametag
			auto nt_texture = m_gameplay->generateTexture(player->name);
			auto nt_size = nt_texture->getOriginalSize();
			auto nt = smgr->addBillboardSceneNode(nf,
				core::dimension2d<f32>(nt_size.Width * 0.5f, nt_size.Height * 0.5f),
				core::vector3df(0, 1 - TILESIZE, -5),
				(node_id + OFFSET_NAMETAG)
			);

			auto &nt_mat = nt->getMaterial(0);
			nt_mat.setTexture(0, nt_texture);
		}

		// Assign smiley texture
		if (update_smiley) {
			video::ITexture *tex = nullptr;
			int index = 0;
			const auto &smiley = player->smiley;

			if (smiley.override_texture) {
				tex = m_gui->driver->getTexture(smiley.override_texture);
				index = smiley.override_index;
			} else {
				// Use player-specified smiley
				auto pair = smileymgr->getSmileyAt(smiley.id);
				tex = pair.first->texture;
				index = pair.second;
			}

			float scale = DEFAULT_SMILEY_SIZE.Width / TILESIZE;
			if (!std::isnan(smiley.size))
				scale = smiley.size;

			DEBUG_LOG("set index=%d, visible=%d, scale=%.2f\n", index, smiley.is_visible, scale);

			((scene::IBillboardSceneNode *)nf)->setSize(TILESIZE_DIM * scale);

			auto &mat = nf->getMaterial(0);
			mat.setTexture(0, tex);

			if (smiley.is_visible) {
				mat.ZBuffer = video::ECFN_LESSEQUAL; // default
			} else {
				// why does this work?
				mat.ZBuffer = video::ECFN_NEVER;
			}

			auto dim = tex->getOriginalSize();
			int max_tiles = dim.Width / dim.Height;
			// Assign smiley texture offset
			auto &m = mat.getTextureMatrix(0);
			m.setTextureTranslate((float)index / max_tiles, 0.0f);
			m.setTextureScale(1.0f / max_tiles, 1.0f);
		}

		const bool nametags_visible = m_nametag_show_timer > 1.0;
		scene::ISceneNode *ga = nullptr,
			*ci = nullptr;
		for (auto &c : nf->getChildren()) {
			const s32 offset = c->getID() - node_id;
			switch (offset) {
				case OFFSET_GOD_AURA:
					ga = c;
					break;
				case OFFSET_NAMETAG:
					c->setVisible(nametags_visible);
					break;
				case OFFSET_SPEECH:
					ci = c;
					break;
			}
		}

		// Update god aura if needed
		if (player->godmode == (!!ga)) {
			// OK, no change needed.
		} else if (player->godmode) {
			auto node = smgr->addBillboardSceneNode(nf,
				TILESIZE_DIM * 2.0f,
				core::vector3df(0, 0, 0.1),
				(node_id + OFFSET_GOD_AURA)
			);

			auto &mat = node->getMaterial(0);
			apply_alpha_material(mat);
			mat.setTexture(0, tex_god_aura);
		} else {
			ga->remove();
		}

		const bool speech_visible = player->speech_countdown > 0.0f;

		if (speech_visible == (!!ci)) {
			// OK, no change needed.
		} else if (speech_visible) {
			auto node = smgr->addBillboardSceneNode(nf,
				core::dimension2d<f32>(8, 8),
				core::vector3df(9, 7, -0.1),
				(node_id + OFFSET_SPEECH)
			);

			auto &mat = node->getMaterial(0);
			apply_alpha_material(mat);
			mat.setTexture(0, tex_speech);
		} else {
			// TODO: A fade animation (shrink or alpha) would be nice.
			ci->remove();
		}
	}

	// Remove any remaining entries
	for (auto c : children) {
		if (c)
			m_players_node->removeChild(c);
	}

	//printf("drawing %zu players\n", m_players->getChildren().size());
}


void SceneWorldRender::updateParticles(float dtime)
{
	m_gui->script->updateParticles(dtime);

	auto &particles = m_gui->script->getParticles();
	Client *client = m_gui->getClient();

	// Update position
	for (auto &it : particles) {
		Particles &p = it.second;

		bool regen_node =
			!p.scene_node
			|| p.scene_node->getReferenceCount() == 1;
		bool do_update = regen_node
			|| p.relative_to != 0;

		if (!do_update)
			continue;

		core::vector3df pos;
		LocalPlayer *player = client->getPlayerNoLock(p.relative_to);
		if (player) {
			pos.X = player->pos.X *  TILESIZE;
			pos.Y = player->pos.Y * -TILESIZE;
		}

		if (!regen_node) {
			auto node = p.scene_node.get();
			node->setPosition(pos);
			node->updateAbsolutePosition();
			continue;
		}

		if (p.scene_node.get())
			p.scene_node->remove();

		// 2 references: 1x ISceneManager, 1x irr_ptr
		auto node = new CParticlesSceneNode(m_blocks_node, m_world_smgr, -1,
			pos, TILESIZE_DIM, p);
		p.scene_node.reset(node);

		node->setBoundingBoxUnscaled(p.bbox);

		video::SMaterial &mat = node->getMaterial(0);
		video::ITexture *tex = m_gui->driver->getTexture(p.texture_path);
		{
			auto tex_size = tex->getOriginalSize();
			int count = tex_size.Width / tex_size.Height;
			auto &m = mat.getTextureMatrix(0);
			m.setTextureTranslate((float)p.tile_index / count, 0.0f);
			m.setTextureScale(1.0f / count, 1.0f);
		}
		mat.setTexture(0, tex);
		mat.MaterialType = video::EMT_TRANSPARENT_ALPHA_CHANNEL_REF;
		mat.MaterialTypeParam = 0.5f;
	}
}

