#pragma once
// Types related to Irrlicht

#include <memory>
#include <vector2d.h>

using namespace irr;

namespace irr {
	namespace core {
		// For std::map insertions
		template <>
		inline u16 roundingError()
		{
			return 0;
		}
	}
}

typedef core::vector2d<u16> blockpos_t;
constexpr u16 BLOCKPOS_INVALID = UINT16_MAX;

typedef uint16_t bid_t;

struct Block {
	explicit Block() : Block(0) {}
	explicit Block(bid_t fg) : id(fg), tile(0) {}

	// Used by EEOconverter and unitests.
	enum BlockIDs : bid_t {
		ID_BOOST_L = 114,
		ID_BOOST_R = 115,
		ID_BOOST_U = 116,
		ID_BOOST_D = 117,
		ID_SWITCH = 113,
		ID_SWITCH_DOOR = 184,
		ID_SWITCH_GATE = 185,
		ID_TELEPORTER = 242,
		ID_SPIKES = 361,
		ID_TEXT = 1000,
		ID_INVALID = UINT16_MAX
	};
	static constexpr uint8_t TILES_MAX = (1 << 4) - 1;

	// Apparently we cannot use "union" to write to both fields at once because MSVC is a bitch
	bid_t id : 12;    // Foreground block ID (max. 4000)
	uint8_t tile : 4; // Tile number (client-side only, for rendering)

	bid_t bg = 0; // Background block ID
};

// 4 bytes with GCC, 6 bytes with MSVC
static_assert(sizeof(Block) <= 6, "sizeof(Block) is unexpectedly large");


// Automatic grab & drop for irr::IReferenceCounted classes
// Similar to std::shared_ptr but less thread-safe
template<typename T>
using RefCnt = std::shared_ptr<T>;

