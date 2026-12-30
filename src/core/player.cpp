#include "player.h"
#include "blockmanager.h"
#include "macros.h" // ASSERT_FORCED
#include "packet.h"
#include "script/script.h"
#include "script/scriptevent.h" // for .clear()
#include "utils.h"
#include "world.h"
#include "worldmeta.h"
#include <rect.h>

// absolute max is 0.5f
// One-block gaps stop working if `time_x` and `time_y` are almost equal.
constexpr float DISTANCE_STEP = 0.3f;
constexpr float VELOCITY_MAX = 200.0f;

Player::Player(peer_t peer_id) :
	peer_id(peer_id),
	m_world(nullptr)
{
	m_prng_state = peer_id;
	// randomize a little bit
	m_prng_state = mulberry32_next(&m_prng_state);
}


Player::~Player()
{
}


void Player::setWorld(RefCnt<World> world)
{
	bool keep_progress = m_world && world && m_world->getMeta().id == world->getMeta().id;

	if (m_world.get())
		m_world->getMeta().online--;

	{
		script_events_to_send.reset();
		script_event_predictions.clear();
	}

	m_world = world;

	if (m_world.get())
		m_world->getMeta().online++;

	// Avoid sending "godmode" events or similar
	m_script = world ? m_script_backup : nullptr;

	if (!keep_progress) {
		m_physics = PlayerPhysics();
		m_physics_default = PlayerPhysics();
		setPosition({0, 0});
		setGodMode(false);

		auto backup = smiley.id;
		smiley = Smiley();
		smiley.id = backup;
	}
}

RefCnt<World> Player::getWorld() const
{
	return m_world;
}

void Player::setScript(Script *script)
{
	m_script_backup = script;
	m_script = m_world ? script : nullptr;
}


void Player::readPhysics(Packet &pkt)
{
	const u16 proto_ver = pkt.data_version;
	ASSERT_FORCED(proto_ver != 0, "invalid proto ver");

	pkt.read(dtime_delay);

	pkt.read(pos.X);
	pkt.read(pos.Y);

	pkt.read(vel.X);
	pkt.read(vel.Y);

	pkt.read(acc.X);
	pkt.read(acc.Y);

	pkt.read<u32>(m_prng_state);
	(void)pkt.read<u8>(); // coins

	const u8 flags = pkt.read<u8>();
	m_controls.jump = flags & (1 << 0);
	const bool have_physics = flags & (1 << 1);

	pkt.read(m_controls.dir.X);
	pkt.read(m_controls.dir.Y);

	do {
		if (!have_physics)
			break;

		// Get the server to broadcast these values a few times
		m_physics.setModified();

		pkt.read(m_physics.controls_accel);
		pkt.read(m_physics.jump_speed);

		if (proto_ver < 15)
			break;

		pkt.read(m_physics.jump_cooldown);
	} while (0);
}

void Player::writePhysics(Packet &pkt, bool send_all) const
{
	const u16 proto_ver = pkt.data_version;
	ASSERT_FORCED(proto_ver != 0, "invalid proto ver");

	pkt.write(dtime_delay);

	pkt.write(pos.X);
	pkt.write(pos.Y);

	pkt.write(vel.X);
	pkt.write(vel.Y);

	pkt.write(acc.X);
	pkt.write(acc.Y);

	pkt.write<u32>(m_prng_state);
	pkt.write<u8>(0); // coins

	const bool have_physics = send_all || m_physics.resend_counter > 0;
	pkt.write<u8>(0
		| (m_controls.jump << 0)
		| (have_physics << 1)
	);

	pkt.write(m_controls.dir.X);
	pkt.write(m_controls.dir.Y);

	do {
		if (!have_physics)
			break;
		if (proto_ver < 11)
			break;

		pkt.write(m_physics.controls_accel);
		pkt.write(m_physics.jump_speed);

		if (proto_ver < 15)
			break;

		pkt.write(m_physics.jump_cooldown);
	} while (0);
}

bool Player::setControls(const PlayerControls &ctrl)
{
	bool changed = !(ctrl == m_controls);

	m_controls = ctrl;

	return changed;
}

void Player::setPosition(core::vector2df newpos)
{
	dtime_delay = 0;
	pos = newpos;
	vel = core::vector2df();
	acc = core::vector2df();

	last_pos = blockpos_t(-1, -1);
	did_jerk = true;
}

PlayerFlags Player::getFlags() const
{
	if (!m_world)
		return PlayerFlags(0);
	return m_world->getMeta().getPlayerFlags(name);
}


void Player::readFlags(Packet &pkt)
{
	playerflags_t changed = pkt.read<playerflags_t>();
	playerflags_t mask = pkt.read<playerflags_t>();
	if (m_world)
		m_world->getMeta().changePlayerFlags(name, changed, mask);
}


void Player::writeFlags(Packet &pkt, playerflags_t mask) const
{
	PlayerFlags pf = getFlags();
	pkt.write<peer_t>(peer_id);
	pkt.write<playerflags_t>(pf.flags & mask);
	pkt.write<playerflags_t>(mask);
}

static inline float newton_raphson(float t, float a, float v)
{
	float dsdt = a * t + v; // slope

	// If the slope is negative, try to reach the negative distance target.
	float s = (0.5f * a * t + v) * t - (DISTANCE_STEP * ((dsdt > 0) * 2 - 1));
	return t - s / dsdt;
}

template<float core::vector2df::*AX>
static float get_next_step_dtime(const Player &p)
{
	const float
		a = p.acc.*AX,
		v = p.vel.*AX;
	const float v_abs = std::abs(v);

	float dtime = 10.0f; // something large

	if (std::abs(a) > 1.0f) {
		if (v * a < -0.1f) {
			// Time of the parabola peak, when: v + a * t_peak == 0
			float t_peak = -v / a;
			if (t_peak > 0)
				dtime = std::min(dtime, t_peak);
		}

		// Newton-Raphson method because the Quadratic formula disappointed me
		// For some reason, this is slower than `sqrt`.
		float t_nr = (v_abs > 0.5f)
			? DISTANCE_STEP / v_abs
			: 0.08f; // educated guess
		t_nr = newton_raphson(t_nr, a, v);
		t_nr = newton_raphson(t_nr, a, v);
		if (t_nr > 0.0f) {
			dtime = std::min(dtime, t_nr);
		} else {
			fprintf(stderr, "step: dtime <= 0! v=%.2f a=%.2f", v, a);
		}
		return dtime;
	}

	if (v_abs > 0.1f)
		return DISTANCE_STEP / v_abs;
	return dtime;
}

void Player::step(float dtime)
{
	/*
		NOTE: This is an incomplete delay compensation
		1. Player creates movement packet
		2. Client may send the packet at a delay due to enet_host_service
		3. Network delay Client ----> Server (covered by server)
		4. Server may distribute the packet at a delay due to enet_host_service
		5. Network delay Server ----> Client (covered by client)
		6. Client delay for rendering (covered by dtime)
	*/

	// Allow up to 30% faster execution to catch up slowly.
	// A too high percentage results a jittery appearance of other players.
	float compensation = std::min<float>(dtime_delay, dtime * 0.3f);
	dtime_delay -= compensation;
	dtime += compensation;

	if (!m_world || dtime <= 0)
		return;

	if (m_jump_cooldown > 0)
		m_jump_cooldown -= dtime;
	did_jerk = false;

	inside_player_step = true;

	//printf("dtime: %g, v=%g, a=%g\n", dtime, vel.getLength(), acc.getLength());
	if (m_script)
		m_script->setPlayer(this);

	const float initial_dtime = dtime;

	// Boost blocks: at d = 0.3 usually 7 iterations @ 60 Hz -> 420 per second
	const int allowed_iterations = std::max(5.0f, dtime / DISTANCE_STEP * 150.0f);
	int iteration;
	for (iteration = 0; dtime > 0.0001f; ++iteration) {
		float tx = get_next_step_dtime<&core::vector2df::X>(*this);
		float ty = get_next_step_dtime<&core::vector2df::Y>(*this);
		float dtime2 = std::min(dtime, std::min(tx, ty));

		if (iteration > allowed_iterations) {
			fprintf(stderr, "Player:step() takes too long. "
				"Needs approx. %i + %i more iterations. STOP!\n",
				iteration, (int)(dtime / dtime2)
			);
			dtime = dtime2;
			break;
		}

		if (0) {
			printf("step: pos=(%.1f, %.1f) vel=(%.1f, %.1f), acc=(%.1f, %.1f) -> dt=%.4f\n",
				pos.X, pos.Y, vel.X, vel.Y, acc.X, acc.Y, dtime2);
		}

		const auto old_pos = pos.Y;
		stepInternal(dtime2);
		dtime -= dtime2;

		// Avoid false-positives when teleporting.
		if (!did_jerk && std::abs(pos.Y - old_pos) > DISTANCE_STEP * 1.2f) {
			fprintf(stderr, "dtime calc error! dtime2=%.4f, posY=%.1f, diff=%+.2f\n",
				dtime2, old_pos, pos.Y - old_pos);
		}
	}
	if (0 && iteration > 10) {
		printf("%d iterations, %.1f / s\n", iteration, iteration / initial_dtime);
	}

	inside_player_step = false;
}

void Player::stepInternal(float dtime)
{
	m_collision = core::vector2d<s8>(0, 0);

	pos += ((0.5f * acc * dtime) + vel) * dtime;
	vel += acc * dtime;
	acc = core::vector2df(0, 0);

	if (0) printf("dtime=%.4f, y=%.2f, y.=%.1f, y..=%.0f\n", dtime, pos.Y, vel.Y, acc.Y);

	{
		// Don't make it get any worse
		if (std::fabs(vel.X) > VELOCITY_MAX)
			vel.X = get_sign(vel.X) * VELOCITY_MAX;

		if (std::fabs(vel.Y) > VELOCITY_MAX)
			vel.Y = get_sign(vel.Y) * VELOCITY_MAX;
	}

	auto worldsize = m_world->getSize();
	if (pos.X < 0) {
		pos.X = 0;
		vel.X = 0;
		m_collision.X = -1;
	} else if (pos.X > worldsize.X - 1) {
		pos.X = worldsize.X - 1;
		vel.X = 0;
		m_collision.X = 1;
	}
	if (pos.Y < 0) {
		pos.Y = 0;
		vel.Y = 0;
		m_collision.Y = -1;
	} else if (pos.Y > worldsize.Y - 1) {
		pos.Y = worldsize.Y - 1;
		vel.Y = 0;
		m_collision.Y = 1;
	}

	// Evaluate center position
	blockpos_t bp = getCurrentBlockPos();
	const BlockProperties *props;
	{
		Block block;
		m_world->getBlock(bp, &block);

		props = m_world->getBlockMgr()->getProps(block.id);
	}

	if (props && bp != last_pos && m_script) {
		m_script->onIntersectOnce(bp, props);

		blockpos_t bp2 = getCurrentBlockPos();
		if (bp != bp2)
			did_jerk = true;
		bp = bp2;
	}

	if (!godmode) {
		if (!stepCollisions(dtime))
			return; // fail!

		// *Should* not have changed again. Update anyway.
		bp = getCurrentBlockPos();
	}

	last_pos = bp;

	// Controls handling
	if (m_controls.jump && m_jump_cooldown <= 0 && m_physics.jump_speed != 0.0f) {
		if (get_sign(m_collision.X * acc.X) == 1 && vel.X == 0) {
			vel.X += m_collision.X * -m_physics.jump_speed;
			m_jump_cooldown = m_physics.jump_cooldown;
		} else if (get_sign(m_collision.Y * acc.Y) == 1 && vel.Y == 0) {
			vel.Y += m_collision.Y * -m_physics.jump_speed;
			m_jump_cooldown = m_physics.jump_cooldown;
		}
	}

	// Do NOT normalize "m_controls.dir" directly. It must represent the pressed keys.
	core::vector2df dir_normal = m_controls.dir;
	{
		float factor = dir_normal.getLength();
		// Allow slower movement but not faster (analog joystick)
		if (factor > 1)
			factor = 1;

		if (factor > 0)
			dir_normal *= 1 / factor;
	}

	// Apply direction unless dictated by Lua
	{
		if (acc.X == 0)
			acc.X += dir_normal.X * m_physics.controls_accel;
		if (acc.Y == 0)
			acc.Y += dir_normal.Y * m_physics.controls_accel;
		//printf("ctrl x=%g,y=%g\n", m_controls.dir.X, m_controls.dir.Y);
	}

	{
		// Stokes friction to stop movement after releasing keys
		const float viscosity = props ? props->viscosity : 1.0f;
		const float coeff_s = godmode ? 1.5f : 6.0f * viscosity; // Stokes
		// TODO: Too high viscosity causes unwanted inversion of movement!
		if (std::fabs(acc.X) < 0.01f && !dir_normal.X)
			acc.X += -coeff_s * vel.X;
		if (std::fabs(acc.Y) < 0.01f && !dir_normal.Y)
			acc.Y += -coeff_s * vel.Y;

		const float sign_x = get_sign(vel.X);
		const float sign_y = get_sign(vel.Y);

		// https://en.wikipedia.org/wiki/Drag_equation (simplified)
		const float coeff_n = 0.04f;
		acc.X += coeff_n * (vel.X * vel.X) * -sign_x;
		acc.Y += coeff_n * (vel.Y * vel.Y) * -sign_y;
	}

	// snap to grid
	if (acc.X * vel.X < 0.1f) {
		// slowing down
		if (std::abs(vel.X) < 0.1f && std::abs(pos.X - bp.X) < 0.1f) {
			pos.X = std::roundf(pos.X);
			vel.X = 0;
		}
	}
	if (acc.Y * vel.Y < 0.1f) {
		// slowing down
		if (std::abs(vel.Y) < 0.1f && std::abs(pos.Y - bp.Y) < 0.1f) {
			pos.Y = std::roundf(pos.Y);
			vel.Y = 0;
		}
	}
}

bool Player::stepCollisions(float dtime)
{
	blockpos_t bp = getCurrentBlockPos();
	Block block;
	bool ok = m_world->getBlock(bp, &block);
	if (!ok) {
		fprintf(stderr, "step(): this should not be reached!\n");
		return false;
	}

	// `on_intersect` may change the player velocity, in e.g. in boost blocks.
	// However, the collisions must be processed using the values that caused them:
	const core::vector2df old_vel = vel;

	auto props = m_world->getBlockMgr()->getProps(block.id);
	// single block effect
	if (props && props->step) {
		props->step(*this, bp);
	} else if (m_script) {
		m_script->onIntersect(props);
	}

	{
		// Position changes (e.g. portal)
		blockpos_t bp2 = getCurrentBlockPos();
		if (bp != bp2)
			did_jerk = true;
		bp = bp2;
	}

	// Collide with direct neighbours, outside afterwards.
	const core::vector2di SCAN_DIR[8] = {
		{  0,  1 },
		{  0, -1 },
		{  1,  0 },
		{ -1,  0 },

		{  1,  1 },
		{  1, -1 },
		{ -1,  1 },
		{ -1, -1 },
	};
	/*
		"X" is the current player position
		+-------> +x
		| 7 1 5
		| 3 X 2
		| 6 0 4
		v
		+y
	*/
	for (const auto dir : SCAN_DIR) {
		int bx = bp.X + dir.X,
			by = bp.Y + dir.Y;

		collideWith(dtime, bx, by, old_vel);
	}
	return true;
}

void Player::collideWith(float dtime, int x, int y, const core::vector2df old_vel)
{
	Block b;
	blockpos_t bp(x, y);
	bool ok = m_world->getBlock(bp, &b);
	if (!ok)
		return;

	auto props = m_world->getBlockMgr()->getProps(b.id);
	if (!props)
		return;

	const bool have_on_collide_script = props->haveOnCollide();
	const BlockDrawType tiletype = props->getTile(b).type;

	if (tiletype != BlockDrawType::Solid && !have_on_collide_script)
		return;

	core::rectf player(0, 0, 1, 1);
	// Use an oversized block to (usually) have one axis of length 1.
	core::rectf block(-1, -1, 2, 2);
	core::vector2df diff(x - pos.X, y - pos.Y);
	block += diff * 2.0f;

	player.clipAgainst(block);
	if (player.getArea() < 0.001f)
		return;

	float time_x = 99.0f,
		time_y = 99.0f;

	{
		const float
			v_abs_x = std::abs(old_vel.X),
			v_abs_y = std::abs(old_vel.Y);

		// Prevent division by near-zero
		if (v_abs_x > 0.125f)
			time_x = player.getWidth() / v_abs_x;
		if (v_abs_y > 0.125f)
			time_y = player.getHeight() / v_abs_y;
	}

	const bool is_x = time_x < time_y; // "Which collided first?"

	// Do not collide when going away from the intersecting face
	// Testing: do a hook jump and move downwards again.
	int v_sign;
	if (is_x) {
		v_sign = get_sign(old_vel.X);
		if (v_sign == -get_sign(diff.X))
			return;
	} else {
		v_sign = get_sign(old_vel.Y);
		if (v_sign == -get_sign(diff.Y))
			return;
	}

	using CT = BlockProperties::CollisionType;
	CT type = CT::Position; // default for BlockDrawType::Solid
	if (have_on_collide_script) {
		Script::CollisionInfo ci;
		ci.props = props;
		ci.tiletype = (int)tiletype;
		ci.pos = bp;
		ci.is_x = is_x;
		type = (CT)m_script->onCollide(ci);
	}

	switch (type) {
		case CT::Position:
			if (0) {
				printf("collide @ (%d %d), x?=%d, isect=(%.2f, %.2f), "
					"v=(%.1f, %.1f), t=(%.3f, %.3f)\n",
					x, y, (int)is_x, player.getWidth(), player.getHeight(),
					old_vel.X, old_vel.Y, time_x, time_y);
			}

			if (is_x) {
				pos.X = std::roundf(pos.X);
				if (v_sign)
					m_collision.X = v_sign;
			} else {
				pos.Y = std::roundf(pos.Y);
				if (v_sign)
					m_collision.Y = v_sign;
			}

			// fall through
		case CT::Velocity:
			if (is_x)
				vel.X = 0;
			else
				vel.Y = 0;

			// fall through
		case CT::None:
			break;
	}
}

u32 Player::getNextPRNum()
{
	return mulberry32_next(&m_prng_state);
}

ScriptEventManager *Player::getSEMgr() const
{
	return m_script ? m_script->getSEMgr() : nullptr;
}

void Player::setGodMode(bool value)
{
	godmode = value;
	if (!value) {
		// Force position resend, re-run callbacks
		last_pos = blockpos_t(-1, -1);
	}

	if (m_script)
		m_script->onPlayerEventB("godmode", this, godmode);
}
