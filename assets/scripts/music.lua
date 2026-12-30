local SOUND_PIANO = "piano_c4.mp3"
local PIANO_KEY_NAMES = {
	-- ' as a shorter notation for # to fit everyhing in the overlay
	"C", "C'", "D", "D'", "E", "F", "F'", "G", "G'", "A", "A'", "B"
}
local PIANO_KEY_OFFSETS = {
	["#"] = 1,
	["'"] = 1,
	["b"] = -1,
}

env.require_asset(SOUND_PIANO)

local function u8_to_int(v)
	-- 255  ->  -1
	return v > 127 and (v - 256) or v
end

local function play_piano_note(note)
	if not gui then return end

	note = u8_to_int(note)
	local tone_diff = note + 48 - 60;
	local pitch = math.pow(2.0, tone_diff / 12)

	gui.play_sound(SOUND_PIANO, {
		pitch = pitch,
		absolute = false,
		pos = env.API_VERSION >= 12 and {(tone_diff + 12) / 20, 0} or nil,
	})
end

local function param_to_note_str(note)
	-- param = 0 : octave = 3, key = "C"
	note = u8_to_int(note)
	local octave = math.floor(note / 12 + 3)
	return PIANO_KEY_NAMES[note % 12 + 1] .. tostring(octave)
end

local function note_str_to_param(str)
	-- Notations: C, C', C#, C#3, Db, Db3
	local _, _, letter, offset, octave = str:find("([A-Ha-h])([#'b]?)([-0-9]*)")

	if letter:find("[a-z]") then
		-- To uppercase
		letter = string.char(string.byte(letter) - 0x20)
	end
	letter = (("CCDDEFFGGAAB"):find(letter, 1, true)) - 1
	offset = PIANO_KEY_OFFSETS[offset] or 0
	octave = tonumber(octave) or 0

	local param = (octave - 3) * 12 + letter + offset
	if param > -127 and param < 0 then
		param = 256 + param
	elseif param > 50 then
		return nil
	end
	return param
end

local DRUM_SOUNDS = {
	-- [1] = asset name, [2] = modifier
	[0] = { "drums_kick0.mp3" },
	{ "drums_kick1.mp3" },
	{ "drums_snare0.mp3" },
	{ "drums_rimshot.mp3" },
	[4] = {}, [5] = {}, [6] = {}, -- hihat, close
	[7] = { "drums_clap.mp3" },
	[8] = {}, -- crash, left
	[9] = { "drums_shaker.mp3" },
	[10] = {}, [11] = {}, [12] = {}, [13] = {}, -- tom-toms
	[14] = { "drums_hihat_hit.mp3" }, [15] = {}, -- hard, soft
	[16] = {}, -- crash, right
	[17] = {}, [18] = {}, -- cymbal: soft hit, hard hit
	[19] = {}, -- cow bell
}

for i, def in pairs(DRUM_SOUNDS) do
	if def[1] then
		env.require_asset(def[1])
	end
end

local function play_drum_note(note)
	if not gui then return end

	local def = DRUM_SOUNDS[note]
	if not def or not def[1] then
		return
	end
	gui.play_sound(def[1], def[2])
end


local blocks_def = {
	{
		id = 77, -- ID_PIANO
		params = env.PARAMS_TYPE_U8,
		on_intersect_once = function(note)
			if not gui or not env.is_me() then
				return
			end

			local px, py = env.player:get_pos()
			local note = env.world.get_params(px, py)
			play_piano_note(note)
		end,

		-- Appearance

		tiles = {
			{ type = env.DRAW_TYPE_ACTION, alpha = true },
		},
		overlay = {
			type = gui.TOVT_TEXT_BR,
			fg_color = 0xFFFFFFFF,
			bg_color = 0xFF7B31EA,
		},
		gui_def = {
			type = gui.ELMT_TABLE, grid = { 2, 1 }, fields = {
				{ type = gui.ELMT_TEXT, text = "Note" },
				{ type = gui.ELMT_INPUT, name = "note" },
			},
			values = { ["note"] = "C4" },
			from_block = function(values, note)
				values.note = param_to_note_str(note)
				play_piano_note(note)
			end,
			on_input = function(values, k, v)
				values[k] = v
			end,
			on_place = function(values, x, y)
				local param = note_str_to_param(values.note)
				if param then
					gui.select_block(nil, param)
				end
			end,
		},
		get_visuals = function(tile, note)
			return 0, param_to_note_str(note)
		end,
	},
	{
		id = 83, -- Drums
		params = env.PARAMS_TYPE_U8,
		on_intersect_once = function(node)
			if not gui or not env.is_me() then
				return
			end

			local px, py = env.player:get_pos()
			local note = env.world.get_params(px, py)
			play_drum_note(note)
		end,

		-- Appearance

		tiles = {
			{ type = env.DRAW_TYPE_ACTION, alpha = true },
		},
		overlay = {
			type = gui.TOVT_TEXT_BR,
			fg_color = 0xFFFFFFFF,
			bg_color = 0xFF7B31EA,
		},
		gui_def = {
			type = gui.ELMT_TABLE, grid = { 2, 1 }, fields = {
				{ type = gui.ELMT_TEXT, text = "Effect" },
				{ type = gui.ELMT_INPUT, name = "drum" },
			},
			values = { ["drum"] = 0 },
			from_block = function(values, note)
				values.drum = note
				play_drum_note(note)
			end,
			on_input = function(values, k, v)
				values[k] = tonumber(v) or values[k]
			end,
			on_place = function(values, x, y)
				gui.select_block(nil, values.drum)
			end,
		},
		get_visuals = function(tile, note)
			return 0, note
		end,
	}
}

env.register_pack({
	name = "music",
	default_type = env.DRAW_TYPE_ACTION,
	blocks = reg.table_to_pack_blocks(blocks_def)
})

reg.change_blocks(blocks_def)

