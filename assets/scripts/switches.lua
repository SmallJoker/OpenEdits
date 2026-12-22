local ID_SWITCH = 113
local ID_SWITCH_DOOR = 184
local ID_SWITCH_GATE = 185

local EV_SWITCH
EV_SWITCH = env.register_event(ID_SWITCH, 0, env.PARAMS_TYPE_U8,
		function(tile)
	for _, id in ipairs({ ID_SWITCH, ID_SWITCH_DOOR, ID_SWITCH_GATE }) do
		env.world.set_tile(id, tile, env.world.PRT_ENTIRE_WORLD)
	end
	if env.server then
		env.send_event(EV_SWITCH, tile)
	end
end)

local blocks_def = {
	{
		id = ID_SWITCH,
		tiles = {
			{ type = env.DRAW_TYPE_ACTION },
			{ type = env.DRAW_TYPE_ACTION },
		},
		on_intersect_once = function(tile)
			local new_tile = tile == 0 and 1 or 0
			env.predict_event(EV_SWITCH, new_tile)
			env.send_event(EV_SWITCH, new_tile)
		end,
	},
	{
		id = ID_SWITCH_DOOR,
		tiles = {
			{ type = env.DRAW_TYPE_SOLID },
			{ type = env.DRAW_TYPE_ACTION },
		},
	},
	{
		id = ID_SWITCH_GATE,
		tiles = {
			{ type = env.DRAW_TYPE_ACTION },
			{ type = env.DRAW_TYPE_SOLID },
		},
	},
}

env.register_pack({
	name = "switches",
	default_type = env.DRAW_TYPE_ACTION,
	blocks = reg.table_to_pack_blocks(blocks_def)
})

reg.change_blocks(blocks_def)
