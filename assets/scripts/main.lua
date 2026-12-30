assert(env.API_VERSION >= 7, "Your game version is too old.")

env.include("constants.lua")
env.include("smileys.lua")

-------------- Utils: Callbacks

env.on_step = function(abstime) end
env.on_player_event = function(event, arg) end

--[[
EE-like:
	GRAVITY_ACCEL = 200,
	BOOST_V = 100
	env.player:set_physics({ jump_speed = 42 })
]]

reg = {
	GRAVITY_ACCEL = env.API_VERSION >= 12 and 150 or 100, -- m/s²
	PLAYER_PHYSICS = {
		ctrl_accel = 70,
		jump_speed = 36,
		jump_cooldown = 0.15,
	},

	-- Per-world player data. Created on join, removed on leave
	_player_data = {},
}

do
	local callbacks = {}
	env.on_block_place = function(x, y, fg, bg)
		local old_fg, old_tile, old_bg = env.world.get_block(x, y)
		for _, def in ipairs(callbacks) do
			if fg and def.fg == (def.check_prev and old_fg or fg) then
				def.action(x, y, (def.check_prev and old_tile or nil))
			end
			if bg and def.bg == (def.check_prev and old_bg or bg) then
				def.action(x, y)
			end
		end
	end

	reg.register_on_block_place = function(def)
		assert(type(def.check_prev) == "boolean") -- check previous id?
		assert(def.fg or def.bg)
		assert(type(def.action) == "function") -- function(x, y, [tile])
		callbacks[#callbacks + 1] = def
	end
end

reg.get_pwdata = function(player)
	return reg._player_data[type(player) == "userdata" and player:hash() or player]
end


-------------- Utils: Registration


-- Block registration utility functions
function reg.table_to_pack_blocks(block_defs)
	local t = {}
	for _, v in pairs(block_defs) do
		t[#t + 1] = v.id
	end
	return t
end

function reg.change_blocks(block_defs)
	for _, v in pairs(block_defs) do
		env.change_block(v.id, v)
	end
end

local last_event_id = 0x1000
function reg.next_event_id(flags)
	while last_event_id < 0x2000 do
		last_event_id = last_event_id + 1
		if not env.event_handlers[last_event_id] then
			return last_event_id + flags
		end
	end
	assert(false)
end


---------- Blocks tab


env.register_pack({
	name = "basic",
	default_type = env.DRAW_TYPE_SOLID,
	blocks = { 9, 10, 11, 12, 13, 14, 15 }
})

env.register_pack({
	name = "beta",
	default_type = env.DRAW_TYPE_SOLID,
	blocks = { 37, 38, 39, 40, 41, 42 }
})

env.register_pack({
	name = "factory",
	default_type = env.DRAW_TYPE_SOLID,
	blocks = { 45, 46, 47, 48, 49 }
})

env.include("keys_doors.lua")
env.register_pack({
	name = "doors",
	default_type = env.DRAW_TYPE_SOLID,
	blocks = reg.table_to_pack_blocks(reg.blocks_doors)
})
reg.change_blocks(reg.blocks_doors)

env.include("candy.lua")


---------- Action tab


local GRAVITY = reg.GRAVITY_ACCEL
local player = env.player
local blocks_action = {
	-- Cannot use indices: unordered `pairs` iteration.
	{
		id = 0,
		minimap_color = 0xFF000000,
		--tiles = { { type = env.DRAW_TYPE_ACTION, shader = "demo_shader" } },
		on_intersect = function()
			player:set_acc(nil, GRAVITY)
		end,
	},
	{
		id = 1,
		on_intersect = function()
			player:set_acc(-GRAVITY, nil)
		end,
	},
	{
		id = 2,
		on_intersect = function()
			player:set_acc(nil, -GRAVITY)
		end,
	},
	{
		id = 3,
		on_intersect = function()
			player:set_acc(GRAVITY, nil)
		end,
	},
	{
		id = 4,
		viscosity = 0.1,
		on_intersect = function()
			-- nop (overwrite block_id=0
		end,
	}
}

env.register_pack({
	name = "action",
	default_type = env.DRAW_TYPE_ACTION,
	blocks = reg.table_to_pack_blocks(blocks_action)
})
reg.change_blocks(blocks_action)

env.include("boost.lua")

env.register_pack({
	name = "keys",
	default_type = env.DRAW_TYPE_ACTION,
	blocks = reg.table_to_pack_blocks(reg.blocks_keys)
})
reg.change_blocks(reg.blocks_keys)

env.include("coins.lua")
env.include("teleporter.lua")
env.include("hidden.lua")
env.include("music.lua")
env.include("owner.lua")
env.include("spike.lua")
env.include("switches.lua")
env.include("timed_gates.lua")
--env.include("dev_blocks.lua")


---------- Decoration tab


env.register_pack({
	name = "spring",
	default_type = env.DRAW_TYPE_DECORATION,
	blocks = { 233, 234, 235, 236, 237, 238, 239, 240 }
})


---------- Backgrounds tab


env.register_pack({
	name = "simple",
	default_type = env.DRAW_TYPE_BACKGROUND,
	blocks = { 500, 501, 502, 503, 504, 505, 506 }
})


---------- Finish

env.include("server_commands.lua", "server")
env.include("player_data.lua")

if gui.set_hotbar then
	gui.set_hotbar({ 0, 4, 2, 10, 11, 12, 13, 65 })
end
