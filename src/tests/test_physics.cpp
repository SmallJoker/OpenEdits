#include "unittest_internal.h"
#include "core/world.h"
#include "server/remoteplayer.h"

static bool fuzzy_check(core::vector2df a, core::vector2df b, float maxdiff = 0.1f)
{
	float diff = (a - b).getLengthSQ();
	if (diff < maxdiff * maxdiff)
		return true;
	printf("Expected: (%g,%g), got (%g,%g)\n", b.X, b.Y, a.X, a.Y);
	return false;
}

static void log_callback_failure(const Player &p)
{
	printf("Step check failed @ pos=(%.1f, %.1f), vel=(%.2f, %.2f), acc=(%.2f, %.2f)\n",
		p.pos.X, p.pos.Y,
		p.vel.X, p.vel.Y,
		p.acc.X, p.acc.Y
	);
}

static bool run_steps(Player &p, float dtime,
		bool (*run_cb)(Player &) = nullptr)
{
	constexpr float stepsize = 0.05f; // seconds
	for (; dtime > 0.0f; dtime -= stepsize) {
		p.step(std::min(stepsize, dtime));
		if (run_cb && !run_cb(p)) {
			log_callback_failure(p);
			return false;
		}
	}
	return true;
}

/// Returns a number between [0, 2]
static float get_rand(Player &p)
{
	return (float)p.getNextPRNum() / 0x80000000;
}

void unittest_physics()
{
	// Run physics simulations to check whether the player movement works as expected

	Block b_left(1);
	Block b_up(2);
	Block b_right(3);
	Block b_0g(4);

	RemotePlayer p1(1337, 42);
	{
		// Test gravity arrows
		auto w1_obj = std::make_shared<World>(g_blockmanager, "physics_arrows");
		World &w1 = *w1_obj.get();
		w1.createEmpty({10, 10});
		p1.setWorld(w1_obj);

		// Must reach the ground
		run_steps(p1, 2);
		CHECK(fuzzy_check(p1.pos, {0, 9}));

		// No motion after respawn
		p1.setPosition({0, 0});
		w1.setBlock({0, 0}, b_0g);
		run_steps(p1, 2);
		CHECK(fuzzy_check(p1.pos, {0, 0}));

		// Horizontal >>><<<
		for (int i = 1; i <= 6; ++i)
			w1.setBlock(blockpos_t(i, 4), i <= 3 ? b_right : b_left);
		p1.setPosition({1, 4});
		run_steps(p1, 10);
		CHECK(p1.pos.Y == 4);

		w1.createEmpty({10, 10});

		// Vertical ____<< (unstable), lands on ground
		w1.setBlock({0, 6}, b_up);
		w1.setBlock({0, 7}, b_up);
		p1.setPosition({0, 3});
		run_steps(p1, 10);
		CHECK(fuzzy_check(p1.pos, {0, 9}));

		// Vertical ____<<< (stable)
		w1.setBlock({0, 8}, b_up);
		p1.setPosition({0, 3});
		run_steps(p1, 10);
		CHECK(p1.pos.Y < 8.49f);
	}
	p1.setWorld(nullptr);


	Block b_solid(9);
	{
		// Test player inputs
		auto w2_obj = std::make_shared<World>(g_blockmanager, "physics_ctrl");
		World &w2 = *w2_obj.get();
		w2.createEmpty(blockpos_t(10, 10));
		p1.setWorld(w2_obj);

		static float highest_y;
		auto jump_move_right = [](Player &p) {
			PlayerControls ctrl;
			ctrl.dir.X = 1; // move right
			ctrl.jump = true;
			p.setControls(ctrl);

			highest_y = 99;
			run_steps(p, 4, [](Player &p) -> bool {
				if (0) printf("%.5f\n", p.pos.Y);

				highest_y = std::min(p.pos.Y, highest_y);

				if (p.vel.Y < -10.0f) {
					// Stop jumping
					auto ctrl = p.getControls();
					ctrl.jump = false;
					p.setControls(ctrl);
				}
				return true;
			});
			// Reset for next test
			p.setControls(PlayerControls());
		};

		// Player | 1x3 pillar -> jump over
		w2.setBlock({2, 7}, b_solid);
		w2.setBlock({2, 8}, b_solid);
		w2.setBlock({2, 9}, b_solid);
		p1.setPosition({1, 9});

		jump_move_right(p1);
		CHECK(fuzzy_check(p1.pos, {9, 9}));
		CHECK(highest_y < 5.7f);

		// Player | 1x4 pillar -> cannot jump over
		p1.setPosition({1, 9});
		w2.setBlock({2, 6}, b_solid);

		jump_move_right(p1);
		CHECK(fuzzy_check(p1.pos, {1, 9}));


		auto check_gap_movement = [jump_move_right](Player &p, int offset) {
			p.setPosition({1, 9});
			p.vel.X = 10.0f;
			jump_move_right(p);

			if (fuzzy_check(p.pos, {9, 9})) {
				// Wheck whether we went up and down, then through the gap
				if (highest_y < (8.9f - offset))
					fprintf(stderr, "\t!! BUG: Gap sneak Y+%d is unreliable\n", offset);
			} else {
				fprintf(stderr, "\t!! BUG: Gap sneak Y+%d does not work\n", offset);
			}
		};

		// Gap of 1 block at player.Y + 1
		// 6  X
		// 7  X
		// 8   (gap, at Y+1)
		// 9 oX
		w2.setBlock({2, 8}, Block(0));
		check_gap_movement(p1, 1);

		// Gap of 1 block at player.Y + 2
		w2.setBlock({2, 7}, Block(0));
		w2.setBlock({2, 8}, b_solid);
		check_gap_movement(p1, 2);
	}
	p1.setWorld(nullptr);

	{
		// Fun stuff happening at high velocities
		auto w3_obj = std::make_shared<World>(g_blockmanager, "physics_high_v");
		World &w3 = *w3_obj.get();

		w3.createEmpty(blockpos_t(50, 50));
		p1.setWorld(w3_obj);
		p1.getPhysicsRef(true).jump_speed = 10.0f; // do not jump too high

		// Player moving towards boost blocks, moved to the world border.
		// o>>>>
		// XXXXX  (until Y=49)
		for (int x = 40; x < 50; ++x) {
			if (x > 40)
				w3.setBlock(blockpos_t(x, 2), Block(Block::ID_BOOST_R));
			w3.setBlock(blockpos_t(x, 3), b_solid);
		}
		p1.setPosition({40, 2});

		run_steps(p1, 1);
		CHECK(fuzzy_check(p1.pos, {40, 2}));

		p1.vel.X = 10;
		run_steps(p1, 2);
		CHECK(fuzzy_check(p1.pos, {49, 2}));


		// Player moving right while falling, towards a vertical wall
		for (int y = 10; y < 50; ++y)
			w3.setBlock(blockpos_t(40, y), b_solid);

		for (int i = 0; i < 10; ++i) {
			if (0) printf("==> Loop %d\n", i);
			// RPNG seed given by peer ID
			p1.setPosition({38, 10 + get_rand(p1)});
			p1.vel = core::vector2df(80.0f, 100.0f);

			bool ok = run_steps(p1, 3, [](Player &p) -> bool {
				if (p.pos.Y > 45.0f)
					return true;

				PlayerControls ctrl;
				ctrl.dir.X = (int)(p.pos.Y * 1024) & 1; // move right, pause, repeat
				ctrl.jump = true;
				p.setControls(ctrl);

				return p.vel.Y >= 0.0f; // player must not jump (Y negative)
			});
			if (!ok)
				fprintf(stderr, "\t!! BUG: Erroneous flat wall collision (iteration %d)\n", i);
			CHECK(std::abs(p1.pos.X - 39) < 0.001f);
		}


		// Escape through gaps at high Y speeds
		//    012
		// 3   Xv
		// 4    o  (<- move left)
		// 5  XX^
		w3.setBlock({1, 3}, b_solid);
		w3.setBlock({2, 3}, Block(Block::ID_BOOST_D));
		p1.setPosition({2, 4});
		w3.setBlock({0, 5}, b_solid);
		w3.setBlock({1, 5}, b_solid);
		w3.setBlock({2, 5}, Block(Block::ID_BOOST_U));

		p1.setControls(PlayerControls());
		run_steps(p1, 1);
		CHECK(fuzzy_check(p1.pos, {2, 4}, 1.5f));

		PlayerControls ctrl;
		ctrl.dir.X = -1; // move left
		p1.setControls(ctrl);

		run_steps(p1, 1);
		CHECK(fuzzy_check(p1.pos, {0, 4}));
	}
	p1.setWorld(nullptr);
}
