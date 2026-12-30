# Lua API

Client and server should generally load the same code in
order to provide a lag-free experience by client-side prediction.
By this, the server should be able to reproduce the player's movements
and interactions, which serves as an anti-cheat mechanism.

Main entry point: `main.lua`

 * Applies to client and server


### Compatibility

 * `env.API_VERSION` (integer)
    * To be increased for each API change.
    * v1.6.0: 7
    * v1.7.0: 9
    * v1.8.0: 10
    * v1.9.0: 11
 * `env.SERVER_API_VERSION` (nil/integer)
    * Client only. API version of the server.

### Helper functions

 * `print(...)`
    * Prints the given values to the terminal/console
 * `error(...)`
    * Logs an error but does NOT abort script execution!
    * Includes detailed argument dumping

Utility:

 * `bit`: [Lua Bit Operations Module](https://bitop.luajit.org/)


### Environment World API

Namespace: `env.world`. Associated to the world of the currently
active player of the callback.

 * `get_id()` -> string
    * API_VERSION < 11: Server only
    * Returns `nil` if no world is selected.
 * `select(id)` -> boolean
    * Server only. Returns `true` on success.
 * `get_size()` -> `width, height`
    * (API_VERSION >= 11)
 * `get_block(x, y)` -> `fg, tile, bg`
    * `x, y` (optional): if set to `nil`, the current player position is used.
 * `get_blocks_in_range(options, block_ids, PositionRange ...)`
    * `options` (table): All fields are optional. Defaults specified below.
        * `instances = true`
        * `counts = false`
        * `return_pos = false`
        * `return_tile = false`
        * `return_params = false`
    * `block_ids` (table): Block ID whitelist
        * Format: `{ block_id_1, block_id_2, ... }`
    * `PositionRange`: see `env.world.set_tile`
    * Return value 1: (table)
        * Is `nil` when `get_instances == false`
        * Key: integer-based
        * Value: `{ block_id [, x, y] [, tile] [, params ...] }`
    * Return value 2: (table)
        * Is `nil` when `get_counts == false`
        * Key: Block ID
        * Value (number): Count
 * `update_tiles(block_ids)`
    * Client only
    * `block_ids` (table/number): affected Block IDs
    * Calls to `blockdef.get_visuals`.
 * `set_block(x, y, ...)`
    * Server-side only
    * `...`: Block Parameters (variable)
 * `get_params(x, y)` -> (variable)
    * Retrieves the block parameters based on the type specified by the
      `params` Block Definition field.
 * `set_tile(block_id, tile, PositionRange ...)`
    * Sets the tile index of one or multiple blocks.
    * Returns `true` if blocks were modified.
    * `PositionRange` (optional): defines which blocks that are affected
        * arg 1: one of `env.world.PRT_*`. May be combined with `env.world.PROP_*`.
        * arg 2+: see `script_environment.cpp` / `Script::get_position_range`
 * `find_player(hash or name)` -> (variable)
    * Returns `PlayerRef` if found, `nil` otherwise.
 * `get_players()`
    * Returns a table of `PlayerRef` (ipairs).

Environment-related callbacks in `env`:

 * `.on_step(abstime)`
    * `abstime` (number), absolute timestamp
    * Client: is called with `env.player` and `env.world` set.
    * Server: (neither is set)
 * `.on_block_place(x, y, fg, bg)`
    * Called *before* the block is placed at coordinates `x`, `y`.
    * The server may return `false` to disallow placement.
    * Either `fg` or `bg` may be `nil`.
 * `.on_world_data()`
    * Called after new world data has been loaded.
    * Client: called before assigning the tiles (`get_visuals`) but not on join.
    * `env.player` is unassigned.
    * API_VERSION < 11: Was not called on first join (client and server)


#### Script events

 * `env.register_event(event_id, nil, ...`)
    * `event_id` (integer)
    * `nil`: placeholder.
    * `...`: pattern of the event data (count >= 0)
        * Each index must be of `env.PARAMS_TYPE_*`
        * Example: `env.PARAMS_TYPE_U8U8U8, env.PARAMS_TYPE_STR16`
 * `env.send_event(event_id, [actor,] ...)`
    * `event_id` (integer)
    * `actor` (optional, PlayerRef)
        * Requires API_VERSION >= 11.
        * May be provided if the event is defined with `env.SEF_HAVE_ACTOR`.
        * If not provided, the current player is used.
    * `...`: event data
        * Must match the pattern specified by `env.register_event`.
        * Example: `8, 5, 42, "test value"`
 * `env.event_handlers[event_id] = function(...)`
    * Counterpart for `env.send_event`, run on the other peer
    * `...`: flat value list but without types
    * Return value: (none)
 * `env.predict_event(event_id, ...)` -> boolean
    * Client: Performs one local prediction of the given event ID, as if
      the event was received from the server.
      Failed predictions will at least log an error (subject to change).
        * Returns `true` on success, `false` otherwise.
    * Server: No-op. Returns `true`.


### Player API (PlayerRef)

In callbacks, `env.player` is assigned to the current active player.

A `userdata` object.

 * `:get_name()` -> string
 * `:hash()` -> (undefined)
    * Unique identifier (per connection) for faster array access
 * `:get_flags()` -> integer
    * Returns the player flags (permissions, restrictions)
    * Values: see `PlayerFlagsEnum`
 * `:send_event(...)`
    * See `env.send_event`. For servers only.
 * `:next_prn()` -> integer
    * Gets the next pseudo-random number
 * `:send_teleport(x, y)`
    * Teleports the player. For servers only.
 * `:get_pos()` -> `x, y`
    * The block underneath is at `(floor(x + 0.5), floor(y + 0.5))`.
 * `:set_pos(x, y)`
    * `x`, `y` (nil/number): Sets the player position. Only non-nil values are applied.
 * `:get_vel()` -> `x, y`
 * `:set_vel(x, y)`
 * `:get_acc()` -> `x, y`
 * `:set_acc(x, y)`
    * `x`, `y` (nil/number): A non-zero value disables the player movment controls
      for the given axis.
 * `:get_controls()` -> table
    * Table fields:
       * `jump` (bool)
       * `dir_x`, `dir_y` (number)
       * Note: `dir_(x|y)` may have any value range.
 * `:get_physics()` -> table
    * Table fields: (all optional)
       * `ctrl_accel` (number): controls-induced player acceleration
       * `jump_speed` (number): jump speed. Should be positive.
       * `jump_cooldown` (number): Time between jumps.
       * `NAN` values will reset parameters to their defaults.
 * `:set_physics(def, [set_defaults])`
    * `def` (table): see `:get_physics`
    * `set_defaults` (optional, boolean): Whether to change the defaults,
      default `false`. API_VERSION >= 12 only.
    * For clients only. Distributed automatically.
 * `:set_smiley(def)`
    * Client only.
    * `def` table fields: (all optional)
       * `texture` (string): Overrides the player smiley.
         Override is undone with the value `""`.
       * `tile_index` (number): Index in the `texture`.
       * `size` (number): `NAN` resets to default.
       * `visible` (boolean)
 * `env.is_me()` -> bool
    * Client: Returns whether `env.player` is the controlled player.
    * Server: Returns `false`.

The following functions `next_prn`, `set_pos`, `set_vel` and `set_acc` are only
allowed inside of the current player physics engine step.
This is to avoid desync issues between the server and client(s).

Player-related fields in `env`:

 * `.on_player_event(event, ...)`
    * Callback to overwrite at load time
    * List of events (`event`) and payload (`...`):
       * `"prejoin"`: before any players or flags are sent to the client.
       * `"join"`: after all init data was sent to the client
       * `"leave"`: before the player is removed from the world
       * `"godmode", status`
       * `"teleport"`: after teleporting


### Server API

Namespace: `env.server`. Only available for servers.

 * `register_command(name, Command Definition)`
    * `name` (string): Name of the command. Is prefixed by `/` automatically.

Command Definition: (table)

 * `run(msg)`
    * `description` (string): Description of the command action.
    * `syntax` (string): Human-readable format of the command syntax.
       * e.g. `"PLAYERNAME [X] [Y]"`, where `X` and `Y` are optional.
    * `msg` (string): Message part after the command
    * Return values:
       * (boolean): success indicator
       * (string): message to send
       * Both or none may be returned.


### Client GUI API

Namespace: `gui`. Only available for GUI clients.

 * `set_hud(id, HUD Definition)` -> `id`
    * `id` (optional, integer): HUD element ID to overwrite
    * `HUD Definition` (table): same as `gui_def`.
    * Return value: HUD element ID
 * `remove_hud(id)` -> `boolean`
    * Return value: `true` on success
 * `play_sound(asset_name, modifier)`
    * Depends on `env.require_asset`
    * `modifier` (optional, table)
       * `pitch` (number): sound pitch. Default: `1.0`
       * `absolute` (boolean): Whether `pos` is absolute, default `true`.
       * `pos` (table): `{ x, y }`
 * `select_block(block_id, ...)`
    * `block_id` (nil/number): Block ID to select
    * `...`: Block Parameters (variable)
    * Generally to be used in the `gui_def.on_place` callback
 * `set_hotbar({ block_id_1, ... })`
    * Sets the initial block hotbar.
 * `spawn_particles(id, Particles Definition)` -> `id`
    * `id` (optional, integer): Particles ID to overwrite
    * Return value: Particles ID

Block Definition field `gui_def`:

 * (GUI Element Definition) fields
 * `values` (table): default values of the GUI elements
    * This is mandatory if any of the depending callbacks are defined.
 * `focus` (optional, string): which field to focus automatically.
 * `from_block(values, ...)`
    * Executed when copying a block (Ctrl + RMB)
    * `values` (table): reference to `gui_def.values`
    * `...`: Block Parameters (variable)
 * `on_input(values, k, v)`
    * Executed upon value change of a GUI element
    * `values` (table): reference to `gui_def.values`
    * `k` (string): changed GUI element name
    * `v` (variable): value of the GUI element
 * `on_place(values, x, y)`
    * Executed once per click (& drag)
    * `values` (table): reference to `gui_def.values`
    * `x`, `y`: The clicked block position
    * `gui.select_block` may be used to set the selected Block Parameters.

GUI Element Definition: (table)

 * `type`: Type of the element. One of `gui.ELMT_*`.
 * `grid` (table): Table size
    * For types: `gui.ELMT_TABLE`
    * Format: `{ width, height }`
 * `fields` (table): Contents of the container
    * For types: `gui.ELMT_TABLE`
    * Value: GUI Element Definition
 * `text` (string): Text to display
    * For types: `gui.ELMT_TEXT`
 * `name` (string): Key to use in the `values` table.
    * For types: `gui.ELMT_INPUT`

HUD Definition: (table)

 * Same fields as GUI Element Definition
 * The fields `focus`, `from_block` and `on_place` are ignored.

Particles Definition: (table)

 * `pos` (table): List of x,y positions, `{ {x1, y1}, ... }`.
    * May be of any length. Other properties are repeated if needed.
 * `animate(self, dtime)` (optional, function)
    * Intended to mutate `pos`.
    * `self`: Particles Definition
    * `dtime` (number): Seconds since last call
    * Return `true` if any parameter was changed
    * Return `false` to remove the particles
 * `interval` (optional, number): Delay between `animate` calls.
 * `expiry` (number): Maximum lifetime in seconds
 * `texture` (string): Texture to use
 * `tile_index` (optional, number): An animation frame index
 * `relative_to` (optional, PlayerRef): Player to follow
 * `size` (table): Appearance size
    * Separate width + height:  `{ {w1, h1}, ... }`
    * Identical width + height: `{ s1, ... }`


### Registration

These functions must be run at load time.

 * `env.include(asset_name, [scope])`
    * Adds another script to the required assets and executes it.
    * `scope` (string): optional. Default: `nil`
       * value `nil`: distributes and runs the script on server and client
       * value `"server"`: script is only available and run on server-side
       * Note the `scope ~= nil` avoids registrations. There would be mismatches.
    * Use `scope = "server"` instead of `if env.server` guards! Whereas it's not loaded
      on client-side, the clients could still request the file.
 * `env.require_asset(asset_name)`
    * To use for dynamically used assets, such as audio playback.
    * `asset_name` (string): file name without extension
 * `env.register_smileys(info, {def, def2, ...})`
    * Registers the smileys as provided by `smileys.png`
    * `info` (table)
       * `name` (string): Internal name of the smiley. A corresponding
          texture named `smileys_{name}.png` is required.
    * `def` (table): One entry per smiley. Fields:
       * `description` (string): Human-readable name


#### Packs

 * `env.register_pack(Pack Definition)`
    * Registers a new pack

Pack Definition: (table)

 * `name` (string): Internal name of the pack. A corresponding
   texture named `pack_{name}.png` is required.
 * `default_type`: one of `env.DRAW_TYPE_*`. Defines the default
   appearance and the tab in which the pack shows up.
 * `blocks` (table): List of block ID's contained in this pack


#### Blocks

 * `env.change_block(id, Block Definition)`
    * The block must first be registered by `env.register_pack`.

**Block Draw Types**

| `DRAW_TYPE_*` | Collides? [1] | alpha OFF [2] | alpha ON [2] | Z [3] |
|---------------|---------------|---------------|--------------|-------|
| `*SOLID`      | Yes           | Opaque        | 1 bit        |  2    |
| `*ACTION`     | No            | 1 bit         | 8 bits       |  2    |
| `*DECORATION` | No            | 1 bit         | 8 bits       | -1    |
| `*BACKGROUND` | Never         | Opaque        | N/A          |  5    |

Notes:

 * [1]: By default. Can be overwritten by `on_collide` except for `*BACKGROUND`.
 * [2]: Render mode of the tile texture. Value of `(Tile Definition).alpha`.
 * [3]: Z-Index. Positive = away from the camera.
   The player is at `0` (default) or `-3` (godmode). (C++: `ZINDEX_LOOKUP`)

Block Definition - regular fields:

 * `gui_def`: See [Client GUI API]
 * `minimap_color` (optional, number)
    * Color in the format `0xAARRGGBB`
 * `params` (optional, number)
    * Defines what kind of data can be saved for this block.
    * Warning: Changing this type will truncate existing saved data.
    * Default: `env.PARAMS_TYPE_NONE`
 * `tiles = { Tile Definition, ... }` (optional)
    * Tile Definition (table)
        * `type` (optional): one of `env.DRAW_TYPE_*`.
          Defaults to the draw type specified by the pack.
        * `alpha` (optional, boolean): whether to force-draw the alpha channel.
          By default, this is inherited from the draw type of the tile.
        * `override` (optional, table): format `{ id = Block ID, tile = number }`
          Replaces the appearance of the block with the tile of another block.
        * `animation_delay` (optional, number): delay between animation frames.
        * `animation_count` (optional, integer): count of animation frames.
        * `index` (optional, integer): where to continue indexing frames (zero-indexed).
          Intended to be used for backwards compatibility. Default: `-1` (disabled)
        * `shader` (optional, string): name of the shader without
          the `.vert`/`.geom`/`.frag` file extension.
            * Given macros: `API_VERSION`
            * Vertex Shader uniforms: See `#common vertex` expansion.
    * Tile limit: 8 for `type != env.DRAW_TYPE_BACKGROUND`, otherwise 1.
 * `overlay` (optional, table)
    * Defines the appearance of the overlay value returned by `get_visuals`.
    * Fields:
        * `type` (number): one of `gui.TOVT_*` (TODO)
        * `fg_color` (optional, number): foreground color of the text
        * `bg_color` (optional, number): background color of the text
 * `viscosity` (optional, number)
    * Higher values slow the player down more
    * Default: `1.0`

Block Definition - callbacks:

 * `get_visuals(tile, ...)` -> (multiple)
    * Used by client only. This may be trigged by `env.world.update_tiles` and
      the world rendering functions.
    * `tile` (number): current tile
    * `...`: Block Parameters (variable)
    * Return values:
        * (int): New tile number. See [Guideline for tile changes] below.
        * (optional, string|int): Overlay value of the tile
 * `on_collide(bx, by, is_x)` -> `env.COLLISION_TYPE_*`/`nil`
    * Called when colliding with the block at position `(bx, by)`.
    * `is_x` (boolean): Indicates the direction of collision
 * `on_intersect()` -> `nil`
    * Called while the player's center position is within the block.
 * `on_intersect_once(tile)` -> `nil`
    * Called once when entering the block, with or without godmode.
    * `tile` (number): The tile index of the block

**Guideline for tile changes**

If a block has multiple tiles, the following cases exist:

1. All tiles have the same *physical properties*, e.g. the player never collides.
2. The *physical properties* are different on at least one tile, i.e. the physics
   depend on the shown tile.

The *physical properties* depend on `(Tile Definition).type` and `on_collide`.
Hence, the following rule of thumb exists:

1. The same: The tiles may be changed freely by the client. (`env.world.set_tile`)
2. Differing: Tile changes must be initiated by the server. ([Script events])
