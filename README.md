# OpenEdits

![preview image v1.4.0](screenshot.jpeg)

A 2D game block building inspired by Everybody Edits.
Code structure inspired by Luanti/Minetest practices.

The project direction can be found in [doc/DIRECTION.md](doc/DIRECTION.md).

## Gameplay

**Account management**

 * Any specified username is automatically converted to uppercase.
 * `GUESTxxx` usernames are treated as temporary.
     * Registration is nethier needed nor possible.
 * The account registration is rate limited by IP address.
 * When the `[ ] Remember` checkbox is checked, a sign-in token is saved to the
   user config directory.
     * Linux: `$XDG_CONFIG_HOME/OpenEdits/`
     * Windows: `%APPDATA%/OpenEdits/`
     * Other platforms: (not implemented, please contribute)


**Hotkeys**

 * W/A/S/D or arrow keys: move player
 * Space: Jump
 * LMB: Place the selected block
 * RMB or Shift+LMB: Block eraser
 * RMB + Ctrl: Select clicked block including params
 * Mouse scroll: Zoom in/out
     * Warning: Rendering performs pretty badly. Do not scroll out too far.
 * 1-9: Hotbar block selector
     * Use RMB to drag & drop a block from the selector into the hotbar
 * `/` or T or Enter: Open chat box
     * Enter: Submit
     * ESC: Cancel and close
     * Tab: Nickname autocompletion
     * Up/Down: Previous chat message / empty chat message
 * E: Toggle block selector
 * G: Toggle god mode
 * M: Toggle minimap
 * F1: Toggle debug information
 * Ctrl + F: Search worlds (lobby only)


**Chat commands**

 * See `/help` and `/help COMMAND` (in-game)
 * `/save` to save a persistent world (requires `owner` flag)


Permission/player flag examples:

 * `/fset FOOBAR tmp-edit-draw` temporary edit access (until rejoin)
 * `/fset FOOBAR godmode` persistent god mode access (after the world is saved)
 * `/fdel FOOBAR owner` removes all persistent access except for "banned"
 * `/ffilter` lists all players with any specified flags


**Command line arguments**

 * `--version` outputs the current game version
 * `--unittest` runs the included tests to sanity check
 * `--decompress FILEPATH` decompresses an EELVL file (for development purposes)
 * `--server` starts a server-only instance without GUI
 * `--setpass USERNAME PASSWORD|@FILE`
     * Changes the password of the specified player.
 * `--setrole USERNAME ROLE`
     * `ROLE` can be one of: `normal`, `moderator`, `admin`.
     * Can be executed while a server is already running.
 * `--go USERNAME PASSWORD|@FILE [WORLD_ID]`
     * Starts a local server and joins the world ID (if provided)
 * `--is-up ADDRESS`
     * Checks whether the server is online. Exit code 0 when online.

Options to override the defaults:

 * `--driver NAME`
     * One of `opengl` (default), `opengl3`, `gles2`.
 * `--logger LIST`
     * Same as `OE_DEBUG`, but as command-line argument
 * `--vsync 0/1`
     * Whether to use VSync (default: on)
 * `--fps-max NUMBER`
     * Software-based framerate limit


**World import/export**

 * `*.eelvl` files in `worlds/imports/` are listed by the server as playable read-only worlds
     * Helpful level archive: <https://archive.offlinee.com/>
 * Clients may use `.export FILENAME` to export the current world to `worlds/exports/`
 * See `worlds/README.txt` for further information


## Development

**Environment variables**

 * `OE_DEBUG=+foo,-bar,+all` override the default log levels
     * `+` prefix: verbose logging
     * `-` prefix: ignore anything below error level
     * `all`: Changes *all* loggers
     * Specific log level overrides take priority over `all`.
     * `OE_DEBUG=?` lists the available loggers


**Lua API** (This game can be modded!)

 * API reference: [lua_api.md](doc/lua_api.md)
 * Entry point: `assets/scripts/main.lua`


## [Downloads](https://github.com/SmallJoker/OpenEdits/releases)


### Linux

1. Extract the archive to any location
2. Run `OpenEdits`
3. In case of issues: run with `gdb`. Debug symbols are included.

### Windows

1. Extract the archive to any location
2. Run the executable
3. In case of issues: use a debugger such as x64dbg or `gdb` (in mingw-w64)


## Compiling

### Dependencies

 * CMake (cmake-gui recommended for desktops)
 * [Irrlicht-Mt](https://github.com/SmallJoker/irrlicht-mt) : GUI/rendering library
 * [enet](http://enet.bespin.org/) : networking library
 * LuaJIT  : server-defined scripts
 * SQLite3 : auth & world saving
 * Threads (pthread?)
 * zlib: world compression (including EELVL import/export)
 * [OpenAL-soft](https://github.com/kcat/openal-soft): sound (for GUI builds only)

Dependency tree:

	OpenEdits
	├── enet
	├── irrlicht-mt (for server)
	├── irrlicht-mt (for client)
	│   ├── SDL2/SDL3
	│   ├── libjpeg
	│   ├── libpng
	│   │   └── zlib
	│   └── zlib
	├── lua(jit)
	├── openal-soft (client, optional)
	├── sqlite3
	└── zlib

Debian/Ubuntu:

	# For all builds
	sudo apt install libenet-dev libluajit-5.1-dev libsqlite3-dev zlib1g-dev
	# Client builds only
	sudo apt install libjpeg-dev libpng-dev libopenal-dev

Windows:

* C99 standard library is required. msvcrt uses C89, thus MinGW or Clang are recommended over MSVC.

Project compiling:

	cmake -S . -B build
	cd build
	cmake --build . --parallel

**Headless server compiling**

1. Install the minimal required libraries
2. Put the IrrlichtMt headers (include directory) somewhere
3. `cmake -S . -B build -DBUILD_CLIENT=0 -DIRRLICHTMT_BUILD_DIR="/path/to/irrlicht/include/"`
4. `cd build` -> build `cmake --build . --parallel` -> start `./OpenEdits-server`

**Distributing** (simplified)

	cd build
	make install
	bash ../misc/pack.sh


## Licenses

Code: [LGPL 2.1](LICENSE.txt)+

**Imported code**

 * [minimp3](https://github.com/lieff/minimp3) (CC 0), used in GUI builds only
 * [SHA3IUF](https://github.com/brainhub/SHA3IUF) (MIT)
 * [FindENet.cmake](https://www.orxonox.net/browser/code/trunk/cmake/tools) (GPL 2)
 * [FindLuaJIT.cmake](https://github.com/minetest/minetest/tree/master/cmake/Modules) (LGPL 2.1+)

### Fonts

DejaVu Sans bitmaps (Bitstream Vera license, extended MIT)

 * Converted with https://github.com/kahrl/irrtum

### Images

Images that are not listed below were created by SmallJoker (CC BY 4.0).

*Unfortunately, `iconfinder.com` ceased to exist in November 2025.*

DailyYouth (CC BY 3.0)

 * [`icon_chat.png`](https://www.iconfinder.com/icons/3643728/balloon_chat_conversation_speak_word_icon)

IconMarket (CC BY 4.0)

 * [`icon_minimap.png`](https://icon-icons.com/icon/compass-direction-location-navigation/148671) (desaturated)

ZUMMACO (CC BY 3.0)

 * [`ìcon_leave.png`](https://www.iconfinder.com/icons/7030313/sign_out_ui_basic_logout_app_user_interface_ui_icon)

Microsoft Fluent Emoji (MIT)

 * [`icon_copy.png`](https://github.com/microsoft/fluentui-emoji/blob/main/assets/Bookmark%20tabs/High%20Contrast/bookmark_tabs_high_contrast.svg) (modified)

### Sounds

Sounds that are not listed below were created by SmallJoker (CC BY 4.0).

 * [`piano_c4.mp3`](https://freepats.zenvoid.org/Piano/acoustic-grand-piano.html) - Gonzalo, Roberto (CC 0)
 * [`drums_clap.mp3`](https://freesound.org/people/Sorinious_Genious/sounds/561092/) - Sorinious_Genious (CC 0)
 * [`drums_hihat_hit.mp3`](https://freesound.org/people/pjcohen/sounds/93913/) - pjcohen (CC 0)
 * [`drums_kick0.mp3`](https://freesound.org/people/britishpirate93/sounds/160581/) - britishpirate93 (CC BY 3.0)
 * [`drums_kick1.mp3`](https://freesound.org/people/YellowTree/sounds/503434/) - YellowTree (CC BY 4.0)
 * [`drums_rimshot.mp3`](https://freesound.org/people/Sajmund/sounds/132418/) - Sajmund (CC 0)
 * [`drums_shaker.mp3`](https://freesound.org/people/PanPiper5/sounds/659914/) - PanPiper5 (CC 0)
 * [`drums_snare0.mp3`](https://freesound.org/people/johnthewizar/sounds/264801/) - johnthewizar (CC 0)
