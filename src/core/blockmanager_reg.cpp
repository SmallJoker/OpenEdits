#include "blockmanager.h"
#include "player.h"

static constexpr float GRAVITY_DEFAULT = 100.0f;

static BP_STEP_CALLBACK(step_default_down)
{
	player.acc.Y = +GRAVITY_DEFAULT;
}

static BP_STEP_CALLBACK(step_arrow_left)
{
	player.acc.X = -GRAVITY_DEFAULT;
}

static BP_STEP_CALLBACK(step_arrow_up)
{
	player.acc.Y = -GRAVITY_DEFAULT;
}

static BP_STEP_CALLBACK(step_arrow_right)
{
	player.acc.X = +GRAVITY_DEFAULT;
}

static BP_STEP_CALLBACK(step_arrow_none)
{
}

static constexpr float BOOST_SPEED = 120.0f;
static BP_STEP_CALLBACK(step_boost_left)  { player.vel.X = -BOOST_SPEED; }
static BP_STEP_CALLBACK(step_boost_right) { player.vel.X = +BOOST_SPEED; }
static BP_STEP_CALLBACK(step_boost_up)    { player.vel.Y = -BOOST_SPEED; }
static BP_STEP_CALLBACK(step_boost_down)  { player.vel.Y = +BOOST_SPEED; }

void BlockManager::registerUnittestPacks()
{
	BlockPack *pack;

	{
		pack = new BlockPack("action");
		pack->default_type = BlockDrawType::Action;
		pack->block_ids = { 0, 1, 2, 3, 4 };
		registerPack(pack);

		m_props[0]->color = 0xFF000000;
		m_props[0]->step = step_default_down;
		m_props[1]->step = step_arrow_left;
		m_props[2]->step = step_arrow_up;
		m_props[3]->step = step_arrow_right;
		m_props[4]->step = step_arrow_none;
		m_props[4]->viscosity = 0.25f;
	}

	{
		pack = new BlockPack("basic");
		pack->default_type = BlockDrawType::Solid;
		pack->block_ids = { 9, 10, 11, 12, 13, 14, 15 };
		registerPack(pack);
	}

	{
		pack = new BlockPack("teleporter");
		pack->default_type = BlockDrawType::Action;
		pack->block_ids = { Block::ID_TELEPORTER };
		registerPack(pack);

		auto props = getPropsForModification(Block::ID_TELEPORTER);
		props->paramtypes = BlockParams::Type::Teleporter;
		props->setTiles({
			BlockDrawType::Action, BlockDrawType::Action,
			BlockDrawType::Action, BlockDrawType::Action
		});
	}

	{
		pack = new BlockPack("boost");
		pack->default_type = BlockDrawType::Action;
		pack->block_ids = {
			Block::ID_BOOST_L, Block::ID_BOOST_R,
			Block::ID_BOOST_U, Block::ID_BOOST_D
		};
		registerPack(pack);

		m_props[Block::ID_BOOST_L]->step = step_boost_left;
		m_props[Block::ID_BOOST_R]->step = step_boost_right;
		m_props[Block::ID_BOOST_U]->step = step_boost_up;
		m_props[Block::ID_BOOST_D]->step = step_boost_down;
	}

	{
		pack = new BlockPack("simple");
		pack->default_type = BlockDrawType::Background;
		pack->block_ids = { 500, 501, 502, 503, 504, 505, 506 };
		registerPack(pack);
	}

	sanityCheck();
}
