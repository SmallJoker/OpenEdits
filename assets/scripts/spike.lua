local NAN = 0/0
assert(NAN ~= NAN)

local get_pwdata = reg.get_pwdata

local ID_CHECKPOINT = 360
local ID_SPIKES = 361
local KILL_DURATION_S = 2

-- Client --> Server
local EV_CHECKPOINT
EV_CHECKPOINT = env.register_event(ID_CHECKPOINT, 0, env.PARAMS_TYPE_STR16,
	function(str)
		local i = string.find(str, ",", 1, true)
		local px, py = tonumber(string.sub(str, 1, i - 1)), tonumber(string.sub(str, i + 1))
		local fg, _, _ = env.world.get_block(px, py)
		if fg ~= ID_CHECKPOINT then
			return
		end

		local pw_data = get_pwdata(env.player)
		pw_data.checkpoint = { px, py }
	end
)

local delay_killed = {} -- [player] = { time = <>, world = <>, pos = {<>} }
local delay_timestamp = 0
local world = env.world

-- Delayed turn off event
if env.server then
	local old_on_step = env.on_step
	env.on_step = function(abstime)
		old_on_step(abstime)

		delay_timestamp = abstime
		for player_id, def in pairs(delay_killed) do
			repeat
				if def.time > abstime then
					break -- later
				end

				world.select(def.world)
				local player = world.find_player(player_id)
				if player then
					if def.pos then
						player:send_teleport(def.pos[1], def.pos[2])
					else
						reg.respawn_player(player)
					end
				end

				delay_killed[player_id] = nil
			until true
		end
	end
end


-- Client --> Server
local EV_KILLED
EV_KILLED = env.register_event(ID_SPIKES, 0, env.PARAMS_TYPE_U8,
	function()
		local pw_data = get_pwdata(env.player)
		if pw_data.godmode then
			return
		end
		local player_id = env.player:hash()
		if delay_killed[player_id] then
			return
		end

		delay_killed[player_id] = {
			time = delay_timestamp + KILL_DURATION_S,
			world = env.world.get_id(),
			pos = pw_data.checkpoint
		}
	end
)


local POOF_TEX = "poof.png"
env.require_asset(POOF_TEX)

local function kill_current_player()
	env.send_event(EV_KILLED, 0)
	env.player:set_physics({ ctrl_accel = 0, jump_speed = 0 })

	if not env.player.set_smiley then
		return
	end
	-- Effects

	env.player:set_smiley({ visible = false })
	gui.spawn_particles(-1, {
		texture = POOF_TEX,
		pos = { 0, 0 },
		animate = function(self, dtime)
			self.size[1] = self.size[1] + dtime * 0.8
			return true
		end,
		size = {0.5},
		interval = 0,
		relative_to = env.player,
		expiry = KILL_DURATION_S,
	})
end

local old_event = env.on_player_event
env.on_player_event = function(event, arg)
	if event == "teleport" or (event == "godmode" and arg) then
		if env.is_me() then
			-- Spikes: Reset to default
			env.player:set_physics({ ctrl_accel = NAN, jump_speed = NAN })
			if env.player.set_smiley then
				env.player:set_smiley({ visible = true })
			end
		end

		-- Only does something server-side.
		local player_id = env.player:hash()
		delay_killed[player_id] = nil
	end
	if env.server and event == "leave" then
		delay_killed[env.player:hash()] = nil
	end

	old_event(event, arg)
end

reg.register_on_block_place({
	check_prev = true,
	fg = ID_CHECKPOINT,
	action = function(x, y)
		-- Checkpoint erased
		for _, p in ipairs(env.world.get_players()) do
			local pw_data = get_pwdata(p)
			local pos = pw_data.checkpoint
			if pos and pos[1] == x and pos[2] == y then
				pw_data.checkpoint = nil
			end
		end
	end
})

-- Clear any checkpoint data (server (N) and client (1))
local old_on_world_data = env.on_world_data
env.on_world_data = function()
	old_on_world_data()

	for _, p in ipairs(env.world.get_players()) do
		get_pwdata(p).checkpoint = nil
	end
end

local function set_my_checkpoint(px, py)
	local pw_data = get_pwdata(env.player)
	if pw_data.godmode then
		return
	end

	if px then
		px = math.floor(px + 0.5)
		py = math.floor(py + 0.5)
	end

	local prev = pw_data.checkpoint
	if prev then
		env.world.set_tile(ID_CHECKPOINT, 0, env.world.PRT_ONE_BLOCK, prev[1], prev[2])
	end

	if px then
		env.world.set_tile(ID_CHECKPOINT, 1, env.world.PRT_ONE_BLOCK, px, py)
		env.send_event(EV_CHECKPOINT, px .. "," .. py)
	end
	pw_data.checkpoint = px and { px, py }
end


if env.API_VERSION < 8 then
	return -- FOXME: This is wrong. client and server must have the same events and blocks!
end


local blocks_def = {
	{
		id = ID_CHECKPOINT,
		tiles = {
			{ type = env.DRAW_TYPE_DECURATION, alpha = true },
			{ type = env.DRAW_TYPE_ACTION, alpha = true },
		},
		on_intersect_once = function(tile)
			if tile > 0 or not env.is_me() then
				return
			end
			set_my_checkpoint(env.player:get_pos())
		end
	},
	{
		id = ID_SPIKES,
		params = env.PARAMS_TYPE_U8,
		gui_def = {
			values = { rot = 0 },
			from_block = function(values, rot)
				values.rot = rot
			end,
			on_place = function(values, x, y)
				local fg = env.world.get_block(x, y)
				local rot = values.rot
				if fg == ID_SPIKES then
					-- inherit rotation + 1
					rot = env.world.get_params(x, y)
					rot = (rot + 1) % 4
				end

				gui.select_block(nil, rot)
			end,
		},

		on_intersect_once = function(tile)
			if not env.is_me() or get_pwdata(env.player).godmode then
				return
			end

			kill_current_player()
		end,
		on_intersect = function()
			env.player:set_acc(0, 0)
			local vx, vy = env.player:get_vel()
			env.player:set_vel(vx * 0.1, vy * 0.1)
		end,

		tiles = {
			{ type = env.DRAW_TYPE_DECURATION },
			{ type = env.DRAW_TYPE_DECURATION },
			{ type = env.DRAW_TYPE_DECURATION },
			{ type = env.DRAW_TYPE_DECURATION },
		},
		get_visuals = function(tile, rot)
			return rot, nil
		end,
	},
	--[[{
		id = 368, -- fire

	}]]
}

env.register_pack({
	name = "spike",
	default_type = env.DRAW_TYPE_ACTION,
	blocks = reg.table_to_pack_blocks(blocks_def)
})

reg.change_blocks(blocks_def)

