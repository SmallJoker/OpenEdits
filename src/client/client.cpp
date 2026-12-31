#include "client.h"
#include "clientmedia.h"
#include "clientscript.h"
#include "localplayer.h"
#include "core/auth.h"
#include "core/blockmanager.h"
#include "core/connection.h"
#include "core/logger.h"
#include "core/network_enums.h"
#include "core/packet.h"
#include "core/profiler.h"
#include "core/smileymanager.h"
#include "core/utils.h" // to_player_name
#include "core/script/scriptevent.h"
#include "core/worldmeta.h"

#if 0
	#define DEBUGLOG(...) printf(__VA_ARGS__)
#else
	#define DEBUGLOG(...) /* SILENCE */
#endif

static Logger logger("Client", LL_DEBUG);

static uint16_t PACKET_ACTIONS_MAX; // initialized in ctor
extern BlockManager *g_blockmanager; // for client-only use

static const float POSITION_SEND_INTERVAL = 5.0f;

Client::Client(ClientStartData &init, irr::video::IVideoDriver *driver) :
	Environment(g_blockmanager),
	m_rl_scriptevents(1 / 20.0f, 2),
	m_start_data(std::move(init)), // eaten
	m_driver(driver)
{
	logger(LL_PRINT, "Startup ...");

	m_bmgr->setDriver(driver);

	{
		PACKET_ACTIONS_MAX = 0;
		const ClientPacketHandler *handler = packet_actions;
		while (handler->func)
			handler++;

		PACKET_ACTIONS_MAX = handler - packet_actions;
		ASSERT_FORCED(PACKET_ACTIONS_MAX == (int)Packet2Client::MAX_END, "Packet handler mismatch");
	}

	m_pos_send_timer.set(POSITION_SEND_INTERVAL);
}

Client::~Client()
{
	logger(LL_PRINT, "Stopping ...");

	delete m_con;
	m_con = nullptr;

	{
		// In case a packet is being processed
		SimpleLock lock(m_players_lock);
		m_players.clear();
	}

	if (m_script) {
		delete m_script;
		m_script = nullptr;
	}

	if (m_media) {
		delete m_media;
		m_media = nullptr;
	}
}

// -------------- Public members -------------

void Client::prepareScript(ClientScript *script, bool need_audiovisuals)
{
	ASSERT_FORCED(!m_media && !m_script, "m_media or m_script double-init");

	// "Who calls who?" A little diagram.
	//
	//      .---- Script ----.
	//      v                v
	// BlockManager ---> ClientMedia
	//      ^
	//      |
	//     GUI

	m_media = new ClientMedia();
	m_media->download_audiovisuals = need_audiovisuals;
	if (need_audiovisuals)
		m_media->removeOldCache();
	m_media->indexAssets();

	m_bmgr->setMediaMgr(m_media);

	m_script = script ? script : new ClientScript(m_bmgr);
	m_script->setMediaMgr(m_media);
	m_script->setClient(this);
	ASSERT_FORCED(m_script->init(), "No future.");

	m_smileymgr->init(m_driver, m_media);
	m_script->setSmileyMgr(m_smileymgr);
}

void Client::connect()
{
	ASSERT_FORCED(!m_con, "m_con double-init");

	m_con = new Connection(Connection::TYPE_CLIENT, "Client");
	m_con->connect(m_start_data.address.c_str());
	m_con->listenAsync(*this);
}

void Client::step(float dtime)
{
	static Profiler profiler("Client::step");
	ScopeProfiler sp(profiler);

	m_time_prev = m_time;
	m_time = getTimeNowDIV();

	switch (m_state) {
		case ClientState::MediaDownload:
			initScript();
			break;
		case ClientState::LobbyIdle:
			if (!m_start_data.world_id.empty()) {
				GameEvent e(GameEvent::G2C_JOIN);
				e.text = new std::string();
				std::swap(*e.text, m_start_data.world_id);
				OnEvent(e);
			}
		default:
			break;
	}

	// always player lock first, world lock after.
	SimpleLock players_lock(m_players_lock);

	auto world = getWorld();

	// Process block updates
	while (world.get()) { // run once
		SimpleLock lock(world->mutex);
		auto &queue = world->proc_queue;
		if (queue.empty())
			break;

		Packet out;
		out.write(Packet2Server::PlaceBlock);

		// Almost identical to the queue processing in Server::step()
		for (auto it = queue.cbegin(); it != queue.cend(); ++it) {

			out.write<u8>(true); // begin
			// Write BlockUpdate
			it->write(out);

			DEBUGLOG("Client: sending block x=%d,y=%d,id=%d\n",
				it->pos.X, it->pos.Y, it->getId());
		}
		out.write<u8>(false);
		queue.clear();

		m_con->send(0, 0, out);
		break;
	}

	// Run physics engine
	stepPhysics(dtime);

	if (world.get() && m_pos_send_timer.step(dtime)) {
		auto player = getPlayerNoLock(m_my_peer_id);
		if (player && m_last_sent_pos != player->last_pos) {
			sendPlayerMove();
		} // Else: Nothing changed, no need to resend.
		m_pos_send_timer.set(POSITION_SEND_INTERVAL);
	}

	if (world.get() && (int)m_state >= (int)ClientState::WorldPlay) {
		m_script->setPlayer(getPlayerNoLock(m_my_peer_id));
		m_script->onStep((double)m_time / TIME_RESOLUTION);
	}
}

bool Client::OnEvent(GameEvent &e)
{
	using E = GameEvent::G2C_Enum;

	switch (e.type_g2c) {
		case E::G2C_INVALID:
			return false;
		case E::G2C_REGISTER:
			{
				m_auth.hash(m_auth.salt_1_const, *e.text);

				Packet pkt;
				pkt.write(Packet2Server::Auth);
				pkt.writeStr16("register");
				pkt.writeStr16(m_auth.output);
				m_con->send(0, 0, pkt);
			}
			return true;
		case E::G2C_LOBBY_REQUEST:
			{
				Packet pkt;
				pkt.write(Packet2Server::GetLobby);
				m_con->send(0, 0, pkt);
			}
			return true;
		case E::G2C_FRIEND_ACTION:
			{
				Packet pkt;
				pkt.write(Packet2Server::FriendAction);
				pkt.write<uint8_t>(e.friend_action->action);
				to_player_name(e.friend_action->player_name);
				pkt.writeStr16(e.friend_action->player_name);
				m_con->send(0, 0, pkt);
			}
			return true;
		case E::G2C_SET_PASSWORD:
			{
				m_auth.hash(m_auth.salt_1_const, e.password->old_pw);
				e.password->old_pw = m_auth.output;

				m_auth.hash(m_auth.salt_1_const, e.password->new_pw);
				e.password->new_pw = m_auth.output;

				Packet pkt;
				pkt.write(Packet2Server::Auth);
				pkt.writeStr16("setpass");
				pkt.writeStr16(e.password->old_pw);
				pkt.writeStr16(e.password->new_pw);
				m_con->send(0, 0, pkt);
			}
			return true;
		case E::G2C_JOIN:
			if (getWorld().get()) {
				// Already joined one. ignore.
				return false;
			}

			{
				m_state = ClientState::WorldJoin;
				m_world_id = *e.text;

				Packet pkt;
				pkt.write(Packet2Server::Join);
				pkt.writeStr16(m_world_id);
				m_con->send(0, 0, pkt);
			}
			return true;
		case E::G2C_CREATE_WORLD:
			if (getWorld().get()) {
				// Already joined one. ignore.
				return false;
			}

			{
				m_state = ClientState::WorldJoin;
				m_world_id.clear();

				Packet pkt;
				pkt.write(Packet2Server::Join);
				pkt.writeStr16("");
				pkt.write<u8>(e.wc_data->mode);
				blockpos_t size { 100, 100 };
				pkt.write(size.X);
				pkt.write(size.Y);
				pkt.writeStr16(e.wc_data->title);
				pkt.writeStr16(e.wc_data->code);
				m_con->send(0, 0, pkt);
			}
			return true;
		case E::G2C_LEAVE:
			if (!getWorld().get()) {
				// Already left the world
				return true;
			}

			{
				Packet pkt;
				pkt.write(Packet2Server::Leave);
				m_con->send(0, 0, pkt);
			}

			return true;
		case E::G2C_CHAT:
			if (e.text->empty())
				return false;

			{
				Packet pkt;
				pkt.write(Packet2Server::Chat);
				pkt.writeStr16(*e.text);
				m_con->send(0, 0, pkt);
			}
			return true;
		case E::G2C_GODMODE:
			{
				Packet pkt;
				pkt.write(Packet2Server::GodMode);
				pkt.write<u8>(e.intval);
				m_con->send(0, 1, pkt);
			}
			return true;
		case E::G2C_SMILEY:
			{
				Packet pkt;
				pkt.write(Packet2Server::Smiley);
				pkt.write<u8>(e.intval);
				m_con->send(0, 1, pkt);
			}
			return true;
		case E::G2C_GET_ASSET_PATH:
			if (!m_media)
				return false;

			e.asset_path.output = m_media->getAssetPath(e.asset_path.input);
			return true;
	}
	return false;
}

// -------------- Functions for the GUI -------------

std::string Client::getDebugInfo()
{
	std::string str;
	if (m_con)
		str = m_con->getDebugInfo(0);
	str.reserve(1024);

	char buf[255];
	snprintf(buf, sizeof(buf),
		"Protocol version: cur=%i, max=%i\n"
		"Client state: %i\n"
		"Last world ID: %s\n",
		m_protocol_version, PROTOCOL_VERSION_MAX,
		(int)getState(),
		m_world_id.c_str()
	);

	str.append(buf);

	auto player = getMyPlayer();
	if (player.ptr() && player->getWorld()) {
		PlayerPhysics phys = player->getPhysicsRef();
		snprintf(buf, sizeof(buf),
			"Pos: (%.1f, %.1f)\n"
			"Vel: (%.1f, %.1f), Jump: %.1f\n"
			"Acc: (%.0f, %.0f), Ctrl: %.1f\n"
			"Events: %s%s\n",
			player->pos.X, player->pos.Y,
			player->vel.X, player->vel.Y, phys.jump_speed,
			player->acc.X, player->acc.Y, phys.controls_accel,
			(player->did_jerk ? "jerk " : ""),
			(player->godmode ? "god " : "")
		);
		str.append(buf);
	}
	return str;
}


PtrLock<LocalPlayer> Client::getMyPlayer()
{
	m_players_lock.lock();
	return PtrLock<LocalPlayer>(m_players_lock, getPlayerNoLock(m_my_peer_id));
}

PtrLock<map_peer_player_t> Client::getPlayerList()
{
	m_players_lock.lock();
	return PtrLock<map_peer_player_t>(m_players_lock, &m_players);
}

RefCnt<World> Client::getWorld()
{
	auto player = getPlayerNoLock(m_my_peer_id);
	return player ? player->getWorld() : nullptr;
}


bool Client::updateBlock(BlockUpdate bu)
{
	auto world = getWorld();
	if (!world)
		return false;

	SimpleLock lock(world->mutex);

	if (!world->checkUpdateBlockNeeded(bu))
		return false;

	world->proc_queue.emplace(bu);
	return true;
}

void Client::clearTileCacheFor(bid_t block_id)
{
	m_tile_cache_mgr.clearCacheFor(block_id);
}


// -------------- Utility functions -------------

LocalPlayer *Client::getPlayerNoLock(peer_t peer_id)
{
	// It's not really a "peer" ID but player ID
	auto it = m_players.find(peer_id);
	return it != m_players.end()
		? (LocalPlayer *)it->second.get()
		: nullptr;
}

// -------------- Networking -------------

void Client::disconnect(const char *reason)
{
	GameEvent e(GameEvent::C2G_DIALOG);
	e.text = new std::string(reason ? reason : "Disconnect requested.");
	sendNewEvent(e);
	m_con->disconnect(Connection::PEER_ID_FIRST);
}

Packet Client::createPacket(Packet2Server type) const
{
	Packet pkt;
	pkt.data_version = m_protocol_version;
	pkt.write(type);
	return pkt;
}

void Client::sendPlayerMove()
{
	auto player = getPlayerNoLock(m_my_peer_id);
	if (!player)
		return;

	player->step(0.0001f); // update controls

	Packet pkt = createPacket(Packet2Server::Move);
	player->writePhysics(pkt);
	player->getPhysicsRef().sent();
	m_con->send(0, 1 | Connection::FLAG_UNRELIABLE, pkt);

	m_last_sent_pos = player->last_pos;
	m_pos_send_timer.set(POSITION_SEND_INTERVAL);
}


void Client::onPeerConnected(peer_t)
{
	m_state = ClientState::Connected;
	logger(LL_PRINT, "Connected to server");

	ASSERT_FORCED(m_media, "Missing ClientMedia");

	Packet pkt;
	pkt.write(Packet2Server::Hello);
	pkt.write(PROTOCOL_VERSION_MAX);
	pkt.write(PROTOCOL_VERSION_MIN);
	pkt.writeStr16(m_start_data.nickname);
	pkt.write<u8>(m_media->download_audiovisuals);

	m_con->send(0, 0, pkt);
}

void Client::onPeerDisconnected(peer_t)
{
	m_state = ClientState::None;

	// send event for client destruction
	{
		GameEvent e2(GameEvent::C2G_DISCONNECT);
		sendNewEvent(e2);
	}
	logger(LL_PRINT, "Disconnected from the server");
}

void Client::processPacket(peer_t peer_id, Packet &pkt)
{
	// one server instance, multiple worlds
	int action = (int)pkt.read<Packet2Client>();
	if (action >= PACKET_ACTIONS_MAX) {
		logger(LL_ERROR, "Packet action %u out of range: %s", action, pkt.dump(20).c_str());
		return;
	}

	const ClientPacketHandler &handler = packet_actions[action];
	if ((int)handler.min_player_state > (int)m_state) {
		logger(LL_ERROR, "not ready for action=%d", action);
		return;
	}

	SimpleLock lock(m_players_lock);
	try {
		pkt.data_version = m_protocol_version;
		(this->*handler.func)(pkt);
	} catch (std::out_of_range &e) {
		Player *player = getPlayerNoLock(peer_id);
		logger(LL_ERROR, "Packet out_of_range. action=%d, player=%s, msg=%s",
			action,
			player ? player->name.c_str() : "(null)",
			e.what()
		);
	} catch (std::exception &e) {
		Player *player = getPlayerNoLock(peer_id);
		logger(LL_ERROR, "Packet exception. action=%d, player=%s, msg=%s",
			action,
			player ? player->name.c_str() : "(null)",
			e.what()
		);
	}
}

void Client::stepPhysics(float dtime)
{
	auto world = getWorld();
	if (!world.get())
		return;

	// This must be larger than the server step.
	const float prediction_expiry = std::max(2.0f, 4.0f * m_con->getPeerRTT(0));

	FOR_PLAYERS(, player, m_players) {
		player->step(dtime);

		// Handle events yet not confirmed by Client::pkt_ScriptEvent
		auto &preds = player->script_event_predictions;
		for (auto it = preds.begin(); it != preds.end();) {
			it->age += dtime;
			if (it->age < prediction_expiry) {
				++it;
				continue;
			}
			logger(LL_ERROR, "Event prediction timed out: "
				"event_id=%d, by_player=%s, after=%.1f s. Out of sync with server!",
				it->se.first,
				player->name.c_str(),
				it->age
			);
			it = preds.erase(it);
		}
	}

	auto player = getPlayerNoLock(m_my_peer_id);
	ScriptEventMap *se = player->script_events_to_send.get();
	if (se && !se->empty()) {
		// Read back by `Server::pkt_ScriptEvent`
		Packet pkt;
		pkt.write(Packet2Server::ScriptEvent);
		size_t count = m_script->getSEMgr()->writeBatchNT(pkt, false, se);
		pkt.write<u16>(UINT16_MAX); // end of batch
		if (count > 0)
			m_con->send(0, 1, pkt);
		se->clear();
	}
	m_rl_scriptevents.step(dtime);
}

void Client::initScript()
{
	ASSERT_FORCED(m_media && m_script, "Missing media or script");

	if (m_media->countDone() == 0 || m_media->countMissing() > 0)
		return; // not yet

	if (!m_script->loadFromAsset("main.lua"))
		goto error;

	{
		GameEvent e(GameEvent::C2G_INIT_SHADERS);
		e.intval = -1;
		sendNewEvent(e);
	}

	m_script->onScriptsLoaded();
	m_script->setMyPlayer(getPlayerNoLock(m_my_peer_id));
	m_smileymgr->populateTextures();
	m_state = ClientState::LobbyIdle;
	// maybe generate an event?
	return; // OK

error:
	const char *msg = "Failed to initialize Client script. Check the logs.";
	logger(LL_ERROR, "%s", msg);
	disconnect(msg);
	m_state = ClientState::None;
}


uint8_t Client::getBlockTile(const Player *player, const Block *b)
{
	return m_tile_cache_mgr.getOrCache(b).tile;
}

void Client::updateAllBlockTiles(bool reset_tiles)
{
	auto player = getPlayerNoLock(m_my_peer_id);
	auto world = player->getWorld();

	SimpleLock lock(world->mutex);

	if (m_script)
		m_script->setPlayer(player);

	if (reset_tiles)
		m_tile_cache_mgr.clearAll();

	if (m_tile_cache_mgr.removed_caches_counter == 0)
		return; // nothing to update

	if ((int)m_state < (int)ClientState::WorldPlay)
		return; // yet not ready (`get_visuals` depends on player data)

	m_tile_cache_mgr.cache_miss_counter = 0;
	m_tile_cache_mgr.removed_caches_counter = 0;

	// Restore visuals to Block::tile after new world data
	for (Block *b = world->begin(); b < world->end(); ++b) {
		if (reset_tiles)
			b->tile = 0;
		b->tile = getBlockTile(player, b);
	}
	if (m_tile_cache_mgr.cache_miss_counter > 0) {
		world->markAllModified();
	}
}

void Client::quitToLobby(Player *p_to_keep)
{
	const peer_t peer_ignored = p_to_keep->peer_id;
	for (auto &p : m_players) {
		if (p.second.get() == p_to_keep) {
			p.second.release(); // do NOT free myself
		}
	}
	m_players.clear();

	// Keep myself in the list
	if (p_to_keep) {
		m_players.emplace(peer_ignored, p_to_keep);
		p_to_keep->setWorld(nullptr);
	}

	m_tile_cache_mgr.reset();

	m_state = ClientState::LobbyIdle;

	GameEvent e(GameEvent::C2G_LEAVE);
	sendNewEvent(e);
}

