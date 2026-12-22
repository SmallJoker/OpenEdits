#include "client.h"
#include "clientmedia.h"
#include "clientscript.h"
#include "localplayer.h"
#include "core/auth.h"
#include "core/blockmanager.h"
#include "core/logger.h"
#include "core/network_enums.h"
#include "core/packet.h"
#include "core/script/scriptevent.h"
#include "core/worldmeta.h"

#if 0
	#define DEBUGLOG(...) printf(__VA_ARGS__)
#else
	#define DEBUGLOG(...) /* SILENCE */
#endif

static Logger logger("ClientPkt", LL_INFO);

// In sync with Packet2Client
const ClientPacketHandler Client::packet_actions[] = {
	{ ClientState::None,      &Client::pkt_Quack }, // 0
	{ ClientState::None,      &Client::pkt_Hello },
	{ ClientState::None,      &Client::pkt_Message },
	{ ClientState::None,      &Client::pkt_Auth },
	{ ClientState::Connected, &Client::pkt_Lobby },
	{ ClientState::WorldJoin, &Client::pkt_WorldData }, // 5
	{ ClientState::WorldJoin, &Client::pkt_Join },
	{ ClientState::WorldJoin, &Client::pkt_Leave },
	{ ClientState::WorldJoin, &Client::pkt_SetPosition },
	{ ClientState::WorldPlay, &Client::pkt_Move },
	{ ClientState::WorldPlay, &Client::pkt_Chat }, // 10
	{ ClientState::WorldPlay, &Client::pkt_PlaceBlock },
	{ ClientState::WorldPlay, &Client::pkt_ActivateBlock },
	{ ClientState::WorldPlay, &Client::pkt_GodMode },
	{ ClientState::WorldPlay, &Client::pkt_Smiley },
	{ ClientState::WorldPlay, &Client::pkt_PlayerFlags }, // 15
	{ ClientState::WorldPlay, &Client::pkt_WorldMeta },
	{ ClientState::WorldPlay, &Client::pkt_ChatReplay },
	{ ClientState::Connected, &Client::pkt_MediaList },
	{ ClientState::Connected, &Client::pkt_MediaReceive },
	{ ClientState::WorldPlay, &Client::pkt_ScriptEvent }, // 20
	{ ClientState::Invalid, 0 }
};

void Client::pkt_Quack(Packet &pkt)
{
	logger(LL_PRINT, "Quack! %s", pkt.dump().c_str());
}

void Client::pkt_Hello(Packet &pkt)
{
	m_protocol_version = pkt.read<uint16_t>();
	m_my_peer_id = pkt.read<peer_t>();

	pkt.data_version = m_protocol_version;

	auto player = std::make_unique<LocalPlayer>(m_my_peer_id);
	player->name = pkt.readStr16();
	m_start_data.nickname = player->name; // for completeness' sake
	if (m_protocol_version >= 12) {
		m_server_api_version = pkt.read<u16>();
	}

	m_players.emplace(m_my_peer_id, player.release());

	m_auth = Auth();

	logger(LL_DEBUG, "Hello. my peer_id=%u", m_my_peer_id);
}

void Client::pkt_Message(Packet &pkt)
{
	std::string str(pkt.readStr16());
	logger(LL_PRINT, "message=%s", str.c_str());

	GameEvent e(GameEvent::C2G_DIALOG);
	e.text = new std::string(str);
	sendNewEvent(e);
}

void Client::pkt_Auth(Packet &pkt)
{
	const std::string action = pkt.readStr16();

	if (action == "login1") {
		// Confirm password

		LoginMethod method = LoginMethod::PasswordNoSave;
		if (m_protocol_version >= 13) {
			if (m_start_data.remember_password)
				method = LoginMethod::PasswordNewToken;
			if (!m_start_data.token.empty())
				method = LoginMethod::Token;
		}

		const std::string db_salt = pkt.readStr16();
		std::string challenge = pkt.readStr16();

		if (challenge.size() != Auth::CHALLENGE_LENGTH) {
			disconnect("Invalid challenge length");
			return;
		}

		if (m_protocol_version >= 13) {
			const s64 server_time = pkt.read<s64>();
			const s64 delta_time = time(nullptr) - server_time;

			// Replay
			if (std::abs(delta_time) > 30) {
				disconnect("Server - Client time is out of sync!");
				return;
			}

			challenge.append(Auth::time_to_string(server_time));
		}

		m_auth.salt_1_const = db_salt;

		// See also: Server::pkt_Auth()
		logger(LL_DEBUG, "%s: method=%d", action.c_str(), (int)method);
		switch (method) {
			case LoginMethod::PasswordNoSave:
				m_auth.hash(m_auth.salt_1_const, m_start_data.password);
				m_start_data.password.clear();

				m_auth.rehash(challenge);
				// --> (Unique Salt + Password) + Challenge
				break;
			case LoginMethod::PasswordNewToken:
				m_auth.hash(m_auth.salt_1_const, m_start_data.password);
				m_start_data.password.clear();

				m_auth.rehash(challenge);
				m_start_data.token = m_auth.output;
				m_auth.rehash(challenge);
				// --> ((Unique Salt + Password) + Challenge) + Challenge
				break;
			case LoginMethod::Token:
				m_auth.hash(m_start_data.token, challenge);
				break;
			case LoginMethod::INVALID: break;
		}

		Packet out;
		out.write(Packet2Server::Auth);
		out.writeStr16("login2");
		if (m_protocol_version >= 13)
			out.write((u8)method);
		out.writeStr16(m_auth.output); // challenge result
		m_con->send(0, 0, out);
		return;
	}

	if (action == "register") {
		// Requesting a signup
		m_auth.salt_1_const = pkt.readStr16();
		m_start_data.token.clear();

		m_state = ClientState::Register;
		return;
	}

	if (action == "registered") {
		// Record successful login
		GameEvent e(GameEvent::C2G_SIGNED_IN);
		sendNewEvent(e);
		return;
	}

	if (action == "signed_in") {
		LoginMethod method = LoginMethod::PasswordNoSave;
		if (pkt.data_version >= 14) {
			method = (LoginMethod)pkt.read<u8>();
			s64 token_expiry = pkt.read<s64>();

			// Set to zero on token login (assume unchanged)
			if (token_expiry)
				m_start_data.token_expiry = token_expiry;
		}

		if (method == LoginMethod::PasswordNoSave) {
			m_start_data.token.clear();
		}

		GameEvent e(GameEvent::C2G_SIGNED_IN);
		sendNewEvent(e);

		m_state = ClientState::MediaDownload;
		return;
	}

	if (action == "pass_set") {
		GameEvent e(GameEvent::C2G_CHANGE_PASS);
		sendNewEvent(e);
		return;
	}

	logger(LL_ERROR, "Unknown auth action '%s'", action.c_str());
}

void Client::pkt_MediaList(Packet &pkt)
{
	ASSERT_FORCED(m_media, "Missing ClientMedia");

	m_media->readMediaList(pkt);

	logger(LL_DEBUG, "%s: missing=%zu, done=%zu",
		__func__, m_media->countMissing(), m_media->countDone()
	);

	if (m_media->countMissing() > 0) {
		// Request the files for caching
		Packet out = createPacket(Packet2Server::MediaRequest);
		m_media->writeMediaRequest(out);
		m_con->send(0, 0, out);
	}
}

void Client::pkt_MediaReceive(Packet &pkt)
{
	ASSERT_FORCED(m_media, "Missing ClientMedia");

	m_media->readMediaData(pkt);

	size_t count_done = m_media->countDone(),
		bytes_done = m_media->bytes_done;
	logger(LL_DEBUG, "%s: have %zu/%zu (%zu/%zu bytes)",
		__func__,
		count_done, count_done + m_media->countMissing(),
		bytes_done, bytes_done + m_media->bytes_missing
	);
}

void Client::pkt_Lobby(Packet &pkt)
{
	world_list.clear();
	while (pkt.getRemainingBytes()) {
		bool is_ok = pkt.read<u8>();
		if (!is_ok)
			break;

		LobbyWorld world;
		world.readCommon(pkt);
		world.size.X = pkt.read<u16>();
		world.size.Y = pkt.read<u16>();

		world_list.emplace_back(world);
	}

	// Friends
	friend_list.clear();
	while (pkt.getRemainingBytes()) {
		bool is_ok = pkt.read<u8>();
		if (!is_ok)
			break;

		LobbyFriend f;
		f.type = (LobbyFriend::Type)pkt.read<u8>();
		f.name = pkt.readStr16();
		f.world_id = pkt.readStr16();

		friend_list.emplace_back(f);
	}


	{
		GameEvent e(GameEvent::C2G_LOBBY_UPDATE);
		sendNewEvent(e);
	}
}

void Client::pkt_WorldData(Packet &pkt)
{
	SimpleLock lock(m_players_lock);
	LocalPlayer *player = getPlayerNoLock(m_my_peer_id);

	u8 mode = pkt.read<u8>();
	if (!mode) {
		quitToLobby(player);
		return;
	}

	ASSERT_FORCED(player, "LocalPlayer not initialized");
	auto world_old = player->getWorld();

	RefCnt<World> world;
	if (world_old) {
		// Already joined
		world = world_old;
	} else {
		world = std::make_shared<World>(m_bmgr, m_world_id);
	}

	world->getMeta().readCommon(pkt);
	world->getMeta().readSpecific(pkt);
	blockpos_t size;
	pkt.read<u16>(size.X);
	pkt.read<u16>(size.Y);
	world->createEmpty(size);
	bool have_world_data = (mode == 1);
	if (have_world_data) {
		world->read(pkt);
	} // else: clear

	// World kept alive by at least one player (-> me)
	for (auto &p : m_players)
		p.second->setWorld(world);
	m_tile_cache_mgr.init(m_script, world);

	if (m_state == ClientState::WorldPlay) {
		// On join, this packet arrives too early.
		if (m_script)
			m_script->onWorldData(world.get());
	}

	{
		GameEvent e(GameEvent::C2G_META_UPDATE);
		sendNewEvent(e);
	}
	{
		GameEvent e(GameEvent::C2G_MAP_UPDATE);
		sendNewEvent(e);
	}

	DEBUGLOG("pkt_WorldData: done.\n");
}

void Client::pkt_Join(Packet &pkt)
{
	ASSERT_FORCED(m_script, "missing script");
	SimpleLock lock(m_players_lock);

	const peer_t peer_id = pkt.read<peer_t>();
	LocalPlayer *player = getPlayerNoLock(peer_id);

	if (!player) {
		// normal case. player should yet not exist!
		player = new LocalPlayer(peer_id);
		m_players.emplace(peer_id, player);
	}
	auto world = getWorld();
	player->setWorld(world);
	player->setScript(m_script);

	player->name = pkt.readStr16();
	const bool godmode= pkt.read<u8>();
	player->smiley.id = pkt.read<u8>();
	player->readPhysics(pkt);

	m_script->onPlayerEvent("join", player);
	player->setGodMode(godmode); // "godmode" callback

	if (peer_id == m_my_peer_id) {
		m_state = ClientState::WorldPlay;

		GameEvent e(GameEvent::C2G_JOIN);
		sendNewEvent(e);

		m_script->onWorldData(world.get());

		// Force update all
		m_tile_cache_mgr.removed_caches_counter = -1;
		updateAllBlockTiles(false);
	}

	{
		GameEvent e(GameEvent::C2G_PLAYER_JOIN);
		e.player = player;
		sendNewEvent(e);
	}
}

void Client::pkt_Leave(Packet &pkt)
{
	SimpleLock lock(m_players_lock);

	const peer_t peer_id = pkt.read<peer_t>();

	std::unique_ptr<Player> player;
	{
		auto it = m_players.find(peer_id);
		if (it == m_players.end())
			return; // not found
		player = std::move(it->second);
	}
	assert(player);
	player->setScript(nullptr);
	m_players.erase(peer_id);

	if (m_script)
		m_script->onPlayerEvent("leave", player.get());

	{
		GameEvent e(GameEvent::C2G_PLAYER_LEAVE);
		e.player = player.get();
		sendNewEvent(e);
	}

	if (m_script)
		m_script->removePlayer(player.get());

	// HACK: keep alive until the function finishes !
	// gameplay.cpp might access the World object at the same time,
	// which somehow results in a double-free ??
	RefCnt<World> world(player->getWorld());

	if (peer_id == m_my_peer_id)
		quitToLobby(player.release());

	player.reset(); // explicit free
}

void Client::pkt_SetPosition(Packet &pkt)
{
	SimpleLock lock(m_players_lock);

	pkt.read<u8>(); // reset progress

	while (pkt.getRemainingBytes()) {
		peer_t peer_id = pkt.read<peer_t>();
		if (!peer_id)
			break;

		core::vector2df pos;
		pkt.read(pos.X);
		pkt.read(pos.Y);

		LocalPlayer *player = getPlayerNoLock(peer_id);
		if (player) {
			player->setPosition(pos);
			m_script->onPlayerEvent("teleport", player);
		}
	}
}

void Client::pkt_Move(Packet &pkt)
{
	SimpleLock lock(m_players_lock);
	LocalPlayer dummy(0);

	while (pkt.getRemainingBytes()) {
		peer_t peer_id = pkt.read<peer_t>();
		if (!peer_id)
			break;

		LocalPlayer *player = getPlayerNoLock(peer_id);
		if (!player || peer_id == m_my_peer_id) {
			// don't care
			player = &dummy;
		}

		// maybe do interpolation?
		player->readPhysics(pkt);
		player->dtime_delay += m_con->getPeerRTT(0) / 2.0f;
	}
}

void Client::pkt_Chat(Packet &pkt)
{
	SimpleLock lock(m_players_lock);

	peer_t peer_id = pkt.read<peer_t>();
	LocalPlayer *player = nullptr;
	if (peer_id != 0) {
		// Non-SYSTEM message
		player = getPlayerNoLock(peer_id);
		if (!player)
			return;
	}

	std::string message(pkt.readStr16());

	GameEvent e(GameEvent::C2G_PLAYER_CHAT);
	e.player_chat = new GameEvent::PlayerChat();
	e.player_chat->player = player;
	e.player_chat->message = message;

	sendNewEvent(e);
}

void Client::pkt_ChatReplay(Packet &pkt)
{
	auto player = getMyPlayer();
	if (!player)
		return;

	auto &meta = player->getWorld()->getMeta();
	while (pkt.getRemainingBytes() > 0) {
		WorldMeta::ChatHistory entry;
		entry.timestamp = pkt.read<s64>();
		if (!entry.timestamp)
			break;

		entry.name = pkt.readStr16();
		entry.message = pkt.readStr16();
		meta.chat_history.push_back(std::move(entry));
	}

	GameEvent e(GameEvent::C2G_CHAT_HISTORY);
	sendNewEvent(e);
}

// Similar to Server::stepSendBlockUpdates
void Client::pkt_PlaceBlock(Packet &pkt)
{
	SimpleLock players_lock(m_players_lock);
	LocalPlayer *player = getPlayerNoLock(m_my_peer_id);
	if (!player)
		return;

	auto world = player->getWorld();
	if (!world)
		throw std::runtime_error("pkt_PlaceBlock: world not ready");

	SimpleLock world_lock(world->mutex);

	peer_t prev_peer_id = 0;
	// peer ID == 0 --> placed by server.
	if (m_script)
		m_script->setPlayer(nullptr);

	BlockUpdate bu(m_bmgr);
	while (pkt.getRemainingBytes()) {
		peer_t peer_id = pkt.read<peer_t>();

		bu.peer_id = peer_id;
		bu.read(pkt);

		if (!world->checkUpdateBlockNeeded(bu))
			continue;

		if (m_script) {
			if (peer_id != prev_peer_id) {
				prev_peer_id = peer_id;
				m_script->setPlayer(getPlayerNoLock(peer_id));
			}
			(void)m_script->onBlockPlace(bu);
		}

		Block &b = world->updateBlockNoCheck(bu);
		if (!bu.isBackground()) {
			m_tile_cache_mgr.clearCacheAt(&b);
			b.tile = getBlockTile(player, &b);
		}
	}

	{
		GameEvent e(GameEvent::C2G_MAP_UPDATE);
		sendNewEvent(e);
	}
}

static int remove_event_prediction(Player *player, const ScriptEvent &se)
{
	int removed = 0;
	auto &preds = player->script_event_predictions;
	for (auto it = preds.begin(); it != preds.end();) {
		if (it->se == se) {
			it = preds.erase(it);
			removed++;
			continue;
		}
		++it;
	}
	return removed;
}

void Client::pkt_ScriptEvent(Packet &pkt)
{
	if (!m_script || m_rl_scriptevents.isActive())
		return;
	if (pkt.data_version < 9)
		return; // incompatible

	auto my_player = getMyPlayer();
	auto world = my_player->getWorld();
	SimpleLock world_lock(world->mutex);

	// TODO: Use a script lock because this runs in a separate thread.

	// Similar to `Server::pkt_ScriptEvent` but with peer_id + Event
	auto *smgr = m_script->getSEMgr();
	ScriptEvent se;

	try {
		m_script->invoked_by_server = true;
		while (smgr->readNextEvent(pkt, true, se)) {
			if (m_rl_scriptevents.add(1))
				break; // discard. rate limit reached.

			logger(LL_DEBUG, "Got event_id=%d, my_peer_id=%d, actor=%d",
				se.first, m_my_peer_id, se.second.peer_id
			);

			if (se.first & SEF_HAVE_ACTOR) {
				Player *p = getPlayerNoLock(se.second.peer_id);
				if (!p)
					continue;

				if (remove_event_prediction(p, se) > 0) {
					// Prediction success (player-specific)
					continue;
				}

				m_script->setPlayer(p);
			} else {
				if (remove_event_prediction(my_player.ptr(), se) > 0) {
					// Prediction success (world-wide)
					continue;
				}

				m_script->setWorld(world.get());
			}

			smgr->runLuaEventCallback(se);
		}

		m_script->invoked_by_server = false;
		m_script->setPlayer(nullptr);
	} catch (...) {
		m_script->invoked_by_server = false;
		m_script->setPlayer(nullptr);
		throw;
	}
}

void Client::pkt_ActivateBlock(Packet &pkt)
{
	// superseded by ScriptEvent
}

void Client::pkt_GodMode(Packet &pkt)
{
	peer_t peer_id = pkt.read<peer_t>();
	if (!peer_id)
		return;

	bool state = pkt.read<u8>();

	SimpleLock lock(m_players_lock);
	LocalPlayer *player = getPlayerNoLock(peer_id);
	if (player) {
		player->setGodMode(state);
		player->acc = core::vector2df();
	}

	// Allow multiple changes per packet
	if (pkt.getRemainingBytes())
		pkt_GodMode(pkt);
}

void Client::pkt_Smiley(Packet &pkt)
{
	SimpleLock lock(m_players_lock);

	peer_t peer_id = pkt.read<peer_t>();
	LocalPlayer *player = getPlayerNoLock(peer_id);
	if (!player)
		return;

	player->smiley.id = pkt.read<u8>();
	player->smiley.modified = true;
}

void Client::pkt_PlayerFlags(Packet &pkt)
{
	LocalPlayer dummy(0);

	while (pkt.getRemainingBytes()) {
		peer_t peer_id = pkt.read<peer_t>();
		if (!peer_id)
			break;

		auto player = getPlayerNoLock(peer_id);
		if (!player)
			player = &dummy;

		player->readFlags(pkt);

		if (player == &dummy)
			continue;

		logger(LL_DEBUG, "pkt_PlayerFlags: player=%s, flags=%08X",
			player->name.c_str(), player->getFlags().flags
		);
		GameEvent e(GameEvent::C2G_PLAYERFLAGS);
		e.player = player;
		sendNewEvent(e);
	}
}

void Client::pkt_WorldMeta(Packet &pkt)
{
	auto player = getMyPlayer();
	if (!player)
		return;

	auto &meta = player->getWorld()->getMeta();
	meta.readCommon(pkt);

	GameEvent e(GameEvent::C2G_META_UPDATE);
	sendNewEvent(e);
}

void Client::pkt_Deprecated(Packet &pkt)
{
	logger(LL_WARN, "Ignoring deprecated packet %s", pkt.dump().c_str());
}
