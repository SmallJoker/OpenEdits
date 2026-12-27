local player_data = assert(reg._player_data)
local player = env.player
local dprint = false and print or function() end

local old_event = env.on_player_event
env.on_player_event = function(event, arg)
	dprint((env.server and "Server" or "Client"),
		"event:" .. event, player:get_name(), arg)

	local id = player:hash()
	if event == "join" then
		player_data[id] = {
			godmode = false,
			coins = 0,
		}
		if not env.server and env.API_VERSION >= 12 then
			env.player:set_physics(reg.PLAYER_PHYSICS, true)
		end
		if env.is_me() then
			reg.my_player_id = id
		end
	end

	if event == "godmode" then
		-- TODO: sent too early
		local pd = player_data[id]
		if not pd then
			return
		end
		assert(type(arg) == "boolean", "bad fn overwrite")
		pd.godmode = arg
	end

	old_event(event, arg)

	if event == "leave" then
		player_data[id] = nil
		if env.is_me() then
			reg.my_player_id = nil
		end
	end
end
