#pragma once

#include "core/blockparams.h"
#include "core/macros.h"
#include "core/types.h"
#include <rect.h>
#include <string>
#include <map>
#include <unordered_set>

class BlockManager;
class Packet;
struct BlockProperties;
struct PositionRange;
struct WorldMeta;

// Requirement for the hash function
static_assert(sizeof(size_t) >= sizeof(u64));

struct BlockUpdate {
	BlockUpdate(const BlockManager *bmgr) : m_mgr(bmgr) {}

	bool set(bid_t block_id);
	inline bool setErase(bool background)
	{
		return set(background * BG_FLAG);
	}

	/// Checks whether the background flag matches the block properties
	bool check(bid_t *block_id, bool *is_bg) const;
	/// Sanitizes the BlockParams (length, ranges, ...)
	bool sanitizeParams();

	inline bool isBackground() const { return (id & BG_FLAG) > 0; }
	inline bid_t getId() const
	{
		return (id != Block::ID_INVALID) ? (id & ~BG_FLAG) : Block::ID_INVALID;
	}

	void read(Packet &pkt);
	void write(Packet &pkt) const;

	// for std::unordered_set<> insertions
	bool operator ==(const BlockUpdate &o) const
	{
		// ID check includes FG/BG
		return pos == o.pos && id == o.id && params == o.params;
	}

	blockpos_t pos;
	BlockParams params;
	peer_t peer_id = -1; // specified by server

	static constexpr bid_t BG_FLAG { 0x8000 };

private:
	// New block ID (BlockUpdate::BG_FLAG for backgrounds)
	bid_t id = Block::ID_INVALID;
	const BlockManager *m_mgr;
};

struct BlockUpdateHash {
	size_t operator ()(const BlockUpdate &v) const
	{
		// 33 bits needs an u64
		return ((u64)v.isBackground() << 32)
			| ((u64)v.pos.Y << 16)
			| ((u64)v.pos.X << 0);
	}
};

struct IWorldMeta {
	// For networking only!
	void readCommon(Packet &pkt);
	void writeCommon(Packet &pkt) const;

	std::string id;
	std::string title;
	std::string owner;
	bool is_public = true;
	u32 plays = 0;
	u16 online = 0;

protected:
	IWorldMeta(const std::string &id) :
		id(id) {}
};

struct LobbyWorld : public IWorldMeta {
	// ID will be overwritten by IWorldMeta::readCommon()
	LobbyWorld() : IWorldMeta("_LOBBY") {}

	blockpos_t size;
};

constexpr u16 PROTOCOL_VERSION_FAKE_DISK = UINT16_MAX;

class World {
public:
	World(const BlockManager *bmgr, const std::string &id);
	/// The block data is NOT copied!
	std::shared_ptr<World> copyNewSkeleton() const;
	~World();

	enum class Method : u8 {
		Dummy = 7, // No-op for testing
		Plain = 41, // Bitmap-alike
		//CompressionV1,
		INVALID
	};

	DISABLE_COPY(World);

	void createEmpty(blockpos_t size);
	void createDummy(blockpos_t size);

	void read(Packet &pkt);
	void write(Packet &pkt, Method method) const;

	inline bool isValidPosition(int x, int y) const
	{
		return x >= 0 && x < m_size.X
			&& y >= 0 && y < m_size.Y;
	}

	bool getBlock(blockpos_t pos, Block *block) const;
	bool setBlock(blockpos_t pos, const Block block);
	blockpos_t getBlockPos(const Block *b) const;
	const Block *getBlockPtr(blockpos_t pos) const;

	bool checkUpdateBlockNeeded(BlockUpdate &bu);
	Block *updateBlock(BlockUpdate bu);
	/// IMPORTANT! 'checkUpdateBlockNeeded' must guard this call!
	Block &updateBlockNoCheck(const BlockUpdate &bu);
	bool setBlockTiles(bool allow_physics_change, PositionRange &range,
		const BlockProperties &props, int tile);

	// BlockParams must be changed with updateBlock to ensure correct types
	const BlockParams *getParamsPtr(blockpos_t pos) const;
	bool getParams(blockpos_t pos, BlockParams *params) const;

	const BlockManager *getBlockMgr() const { return m_bmgr; }

	// Result is added when callback is nullptr or returns true
	std::vector<blockpos_t> getBlocks(bid_t block_id, std::function<bool(Block &b)> callback) const;
	Block *begin() const { return m_data; };
	const Block *end() const { return &m_data[m_size.X * m_size.Y]; };

	blockpos_t getSize() const { return m_size; }
	const WorldMeta &getMeta() const { return *m_meta.get(); }
	WorldMeta &getMeta() { return *m_meta.get(); }

	/// Must be locked after `m_players_lock`.
	mutable std::mutex mutex; // used by Server/Client
	std::unordered_set<BlockUpdate, BlockUpdateHash> proc_queue; // for networking

	static core::rect<u16> make_rect_not_modified()
	{
		// Negative width, height
		return core::rect<u16>(UINT16_MAX, UINT16_MAX, 0, 0);
	}
	void markAllModified()
	{
		modified_rect = core::rect<u16>(0, 0, UINT16_MAX, UINT16_MAX);
	}
	core::rect<u16> modified_rect; //< used by clients to re-render the world

protected:
	inline Block &getBlockRefNoCheck(const blockpos_t pos) const
	{
		return m_data[pos.Y * m_size.X + pos.X];
	}

	void readPlain(Packet &pkt);
	void writePlain(Packet &pkt) const;

	blockpos_t m_size;
	const BlockManager *m_bmgr;
	RefCnt<WorldMeta> m_meta;
	Block *m_data = nullptr;
	std::map<blockpos_t, BlockParams> m_params;
};
