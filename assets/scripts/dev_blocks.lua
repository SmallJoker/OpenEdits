local PARTICLE_TEX = "pack_basic.png"
env.require_asset(PARTICLE_TEX)


-- Server --> Client
local EV_ANIMATION
EV_ANIMATION = env.register_event(reg.next_event_id(0) + env.SEF_HAVE_ACTOR, 0, env.PARAMS_TYPE_U8,
	function()
		if not env.have_gui or not gui.spawn_particles then
			return
		end

		env.player:set_smiley({
			texture = "pack_basic.png",
			tile_index = 4,
			size = 1.0,
			visible = false
		})

		gui.spawn_particles(-1, {
			texture = PARTICLE_TEX,
			pos = {
				-- flat array of x, y coordinates
				0, 0,
				0, 0,
				0, 0,
				0, 0,
			},
			time_offsets = { 0.1, 0.8, 2.0, 3.0 },
			age = 0,
			animate = function(self, dtime)
				-- Couldn't this be done in a shader?
				local age = self.age + dtime
				if self.age < 2 and age > 2 then
					env.player:set_smiley({ visible = true })
				end
				self.age = age

				for i, offset in ipairs(self.time_offsets) do
					local t = age + offset
					self.pos[i * 2 - 1] =  1 + 2 * math.cos(t * 0.8)
					self.pos[i * 2 + 0] = -2 + 2 * math.sin(t * 0.8)
				end
				self.size[1] = math.min(2, 8 - age)
				return true
			end,
			tile_index = 3,
			size = {0},
			interval = 0,
			relative_to = env.player,
			expiry = 10, -- seconds
		})
	end
)

local old_event = env.on_player_event
env.on_player_event = function(event, arg)
	old_event(event, arg)

	if false and event == "join" and env.server then
		env.player:send_event(EV_ANIMATION, 0)
	end
end

local speeds = {
	--[player hash] = { x, y }
}

local old_event = env.on_player_event
env.on_player_event = function(event, arg)
	old_event(event, arg)

	if event == "leave" or (event == "godmode" and arg) then
		speeds[env.player:hash()] = nil
	end
end

local function get_sign(v)
	if v >  0.01 then return  1 end
	if v < -0.01 then return -1 end
	return 0
end

local blocks_def = {
	{
		id = 176, -- smoky chimney
		tiles = {
			{ type = env.DRAW_TYPE_ACTION, index = 0 },
		},
	},
	{
		id = 177,
		tiles = {
			{ type = env.DRAW_TYPE_ACTION, index = 5 },
		},
		on_intersect = function()
			env.player:set_acc(0.0000001, 0.0000001) -- prevent overwriting
			local vx, vy = env.player:get_vel()
			local hash = env.player:hash()
			if get_sign(vx) == 0 and get_sign(vy) == 0 then
				-- Most likely a collision occurred
				speeds[hash] = nil
			end
			if not speeds[hash] then
				local ctrl = env.player:get_controls()
				local sx = get_sign(ctrl.dir_x + vx)
				local sy = get_sign(ctrl.dir_y + vy)
				if sx ~= 0 or sy ~= 0 then
					speeds[hash] = (
						math.abs(ctrl.dir_x + vx) > math.abs(ctrl.dir_y + vy)
						and { sx * 10, 0 }
						or  { 0, sy * 10 }
					)
				end
			end
			if speeds[hash] then
				env.player:set_vel(unpack(speeds[hash]))
			end
		end,
	},
}

env.register_pack({
	name = "dev_blocks",
	default_type = env.DRAW_TYPE_ACTION,
	blocks = reg.table_to_pack_blocks(blocks_def)
})

local POOF_TEX = "poof.png"
env.require_asset(POOF_TEX)

if env.have_gui then
	local old_on_step = env.on_step
	local last_time = 0
	env.on_step = function(abstime)
		old_on_step(abstime)

		if abstime - last_time < 1 then
			return
		end
		last_time = abstime

		local results = env.world.get_blocks_in_range(
			{return_pos = true}, {176}, env.world.PRT_ENTIRE_WORLD
		)
		if #results == 0 then
			return
		end

		local to_spawn = {
			texture = POOF_TEX,
			pos = {},
			size = {},
			interval = 0,
			expiry = 10.0,
			animate = function(self, dtime)
				for i = 1, #self.pos, 2 do
					self.pos[i + 0] = self.pos[i + 0] - dtime * 0.1 * (math.random() - 0.5)
					self.pos[i + 1] = self.pos[i + 1] - dtime * 0.2
				end
				for i = 1, #self.size do
					self.size[i] = math.max(0, self.size[i] - dtime * 0.05)
				end
				return true
			end,
		}
		for _, res in ipairs(results) do
			table.insert(to_spawn.pos, res[2] + (math.random() - 0.5))
			table.insert(to_spawn.pos, res[3] - 0.5)
			table.insert(to_spawn.size, 0.5)
		end
		gui.spawn_particles(-1, to_spawn)
	end
end
reg.change_blocks(blocks_def)

