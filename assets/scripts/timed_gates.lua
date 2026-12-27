local ID_TIMED_GATE_1 = 156
local ID_TIMED_GATE_2 = 157

-- TODO: Track worlds in a table and remove its contents on close. --> get_wdata()

-- `[world_id] = true` if the world contains timed gates.
local worlds_with_timed_gates = {}
local world = env.world

-- Server --> Client
local EV_TIMED_SYNC

local set_all_tiles = function(tile)
	if env.API_VERSION < 11 then return false; end

	local modified = false
	for _, id in ipairs({ ID_TIMED_GATE_1, ID_TIMED_GATE_2 }) do
		if env.world.set_tile(id, tile, env.world.PRT_ENTIRE_WORLD) then
			modified = true
		end
	end
	if not modified then
		worlds_with_timed_gates[world.get_id()] = nil
	end
end

EV_TIMED_SYNC = env.register_event(ID_TIMED_GATE_1, 0, env.PARAMS_TYPE_U8,
	set_all_tiles)

if env.API_VERSION < 11 then
	-- Requires predictions (sorry)
	return
end


local old_on_world_data = env.on_world_data
env.on_world_data = function()
	old_on_world_data()

	-- Try once, disable again if nothing was updated.
	worlds_with_timed_gates[world.get_id()] = true
end

for _, block_id in ipairs({ID_TIMED_GATE_1, ID_TIMED_GATE_2}) do
	reg.register_on_block_place({
		check_prev = false,
		fg = block_id,
		action = function(_, _, _)
			worlds_with_timed_gates[world.get_id()] = true
		end
	})
end

local tile_time = 0

local old_on_step = env.on_step or (function() end)
env.on_step = function(abstime)
	old_on_step(abstime)

	local prev_tile_time = tile_time
	tile_time = math.floor(abstime)
	-- Skip initial step in a new world.
	if tile_time - prev_tile_time ~= 1 then
		return
	end

	local tile = tile_time % 10
	for world_id, _ in pairs(worlds_with_timed_gates) do
		--print((env.server and "Server" or "Client") .. " --> FLIP!")
		if not env.server then
			env.predict_event(EV_TIMED_SYNC, tile)
		elseif world.select(world_id) then
			env.send_event(EV_TIMED_SYNC, tile)
		else
			-- World closed.
			worlds_with_timed_gates[world_id] = nil
		end
	end
end


local tile_open  = { type = env.DRAW_TYPE_ACTION }
local tile_solid = { type = env.DRAW_TYPE_SOLID }
local blocks_def = {
	{
		id = ID_TIMED_GATE_1,
		tiles = {
			{ type = env.DRAW_TYPE_ACTION, index = 0 },
			tile_open,  tile_open,  tile_open,  tile_open,
			{ type = env.DRAW_TYPE_SOLID,  index = 5 },
			tile_solid, tile_solid, tile_solid, tile_solid,
		},
	},
	{
		id = ID_TIMED_GATE_2,
		tiles = {
			{ type = env.DRAW_TYPE_SOLID,  index = 5 },
			tile_solid, tile_solid, tile_solid, tile_solid,
			{ type = env.DRAW_TYPE_ACTION, index = 0 },
			tile_open,  tile_open,  tile_open,  tile_open,
		},
	},
}

env.register_pack({
	name = "timed_gates",
	default_type = env.DRAW_TYPE_ACTION,
	blocks = reg.table_to_pack_blocks(blocks_def)
})

reg.change_blocks(blocks_def)
