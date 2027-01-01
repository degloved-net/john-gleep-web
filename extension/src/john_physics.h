#pragma once

#include <cstdint>
#include <vector>

#include <godot_cpp/classes/ref_counted.hpp>
#include <godot_cpp/variant/color.hpp>
#include <godot_cpp/variant/packed_float32_array.hpp>
#include <godot_cpp/variant/packed_int32_array.hpp>
#include <godot_cpp/variant/packed_vector2_array.hpp>
#include <godot_cpp/variant/string.hpp>
#include <godot_cpp/variant/vector2.hpp>

class JohnPhysics : public godot::RefCounted {
	GDCLASS(JohnPhysics, godot::RefCounted)

	static constexpr int NEAR_MAX = 6;
	static constexpr int CONTACT_SLOTS = 8;
	static constexpr int CONTACT_FRAMES = 7;
	static constexpr int SENSOR_MAX = 4;

	enum ContactKind {
		CONTACT_BALL,
		CONTACT_CIRCLE,
		CONTACT_WALL,
		CONTACT_POLYGON,
	};

	enum Wall {
		WALL_LEFT,
		WALL_RIGHT,
		WALL_CEILING,
		WALL_FLOOR,
	};

	struct Circle {
		godot::Vector2 position;
		float solid_radius = 0.0f;
		float sensor_radius = 0.0f;
		bool steer_target = false;
		bool active = true;
	};

	struct Polygon {
		std::vector<godot::Vector2> points;
		std::vector<godot::Vector2> outline;
		godot::Vector2 position;
		float rotation = 0.0f;
		godot::Vector2 last_position;
		float last_rotation = 0.0f;
		godot::Vector2 velocity;
		float spin = 0.0f;
		float reach = 0.0f;
		bool solid = true;
		bool sensor = false;
		bool active = true;
	};

	struct Ball {
		godot::Vector2 position;
		godot::Vector2 velocity;
		godot::Vector2 push;
		int push_count = 0;
		godot::Vector2 force;
		float gravity_scale = 1.0f;
		float damp = 0.0f;
		float bounce = 0.0f;
		float friction = 0.0f;
		float radius = 0.0f;
		bool solid = true;
		bool heavy = false;
		bool exits = true;
		bool polygons = true;
		bool continuous = false;
		bool contact_reports = false;
		float spin = 0.0f;
		float angle = 0.0f;
		float age = 0.0f;
		float inverse_mass = 1.0f;
		float wobble = 0.0f;
		float steer_force = 0.0f;
		float steer_deadzone = 0.0f;
		float steer_offset = 0.0f;
		int sensors[SENSOR_MAX] = {};
		int sensor_count = 0;
		int near[NEAR_MAX] = {};
		int near_count = 0;
		int contact_keys[CONTACT_SLOTS] = {};
		int contact_frames[CONTACT_SLOTS] = {};
		bool active = true;
		bool drawn = false;
		float draw_rotation = 0.0f;
		godot::Vector2 draw_scale;
		godot::Color draw_color = godot::Color(0.0f, 0.0f, 0.0f, 0.0f);
		float draw_shimmer = 0.0f;
		float draw_shake = 0.0f;
		float draw_hit = 0.0f;
		float draw_cell = 0.0f;
	};

	float ball_radius = 24.0f;
	float ball_damp = 0.6f;
	float spin_damp = 1.0f;
	float ball_bounce = 0.6f;
	float ball_friction = 0.1f;
	float left_wall = -1e30f;
	float right_wall = 1e30f;
	float ceiling = -1e30f;
	float ceiling_grace = 0.0f;
	float exit_line = 1e30f;
	float floor_line = 1e30f;
	float world_gravity_scale = 1.0f;
	godot::Vector2 world_force;
	bool ball_collisions = false;

	int steer_rows = 0;
	int steer_columns = 0;
	float steer_top = 0.0f;
	float steer_row_spacing = 0.0f;
	float steer_column_spacing = 0.0f;
	uint32_t noise = 0x9e3779b9;

	std::vector<Circle> circles;
	std::vector<Polygon> polygons;
	std::vector<Ball> balls;
	std::vector<int> free_balls;
	std::vector<int> free_circles;
	std::vector<int> free_polygons;
	int ball_count = 0;

	godot::PackedInt32Array hits;
	godot::PackedInt32Array contacts;
	godot::PackedInt32Array exited;
	bool contact_relay = false;
	bool clattered = false;
	float hit_flash = 0.0f;
	int64_t step_usec = 0;
	int frame = 0;
	int deep_overlaps = 0;
	int pass = 0;

	std::vector<int> grid_balls;
	std::vector<int> grid_cells;
	std::vector<int> cell_starts;
	std::vector<int> cell_cursors;
	std::vector<int> cell_balls;

	Ball *find_ball(int id);
	const Ball *find_ball(int id) const;

	static void add_sensor(int kind, int other, int *sensors, int &count);
	void move_polygons(float delta);
	void drive(float delta, Ball &ball);
	void integrate(float delta, Ball &ball) const;
	void advance(float delta, Ball &ball, int id, int *sensors, int &sensor_count);
	void bounce(const godot::Vector2 &normal, const godot::Vector2 &surface, Ball &ball) const;
	void collide_walls(Ball &ball, int id);
	void collide_near(Ball &ball) const;
	void collide_pair(int first, int second);
	void collide_balls();
	void report_sensors(Ball &ball, int id, const int *sensors, int sensor_count);
	void report_contact(Ball &ball, int id, int kind, int other);

protected:
	static void _bind_methods();

public:
	godot::String get_version() const;
	void configure(double radius, double damp, double new_spin_damp, double new_bounce, double friction);
	void set_walls(double left, double right);
	void set_ceiling(double y, double grace);
	void set_exit(double y);
	void set_floor(double y);
	void set_world_gravity_scale(double scale);
	void set_world_force(const godot::Vector2 &force);
	void set_ball_collisions(bool enabled);
	void set_steer_grid(int rows, int columns, double top, double row_spacing, double column_spacing);

	int add_circle(const godot::Vector2 &position, double solid_radius, double sensor_radius);
	void remove_circle(int id);
	void clear_circles();
	void set_circle_position(int id, const godot::Vector2 &position);
	void set_circle_radii(int id, double solid_radius, double sensor_radius);
	void set_circle_steer_target(int id, bool enabled);

	int add_polygon(const godot::PackedVector2Array &points, const godot::Vector2 &position, double rotation, bool solid, bool sensor);
	void remove_polygon(int id);
	void clear_polygons();
	void set_polygon_transform(int id, const godot::Vector2 &position, double rotation);
	void set_polygon_parts(int id, bool solid, bool sensor);

	int add_ball(const godot::Vector2 &position, const godot::Vector2 &velocity);
	void remove_ball(int id);
	void clear_balls();
	bool has_ball(int id) const;
	int get_ball_count() const;
	void pull_balls(const godot::Vector2 &position, double radius, double dead_zone, double impulse);

	godot::Vector2 get_position(int id) const;
	void set_position(int id, const godot::Vector2 &position);
	godot::Vector2 get_velocity(int id) const;
	void set_velocity(int id, const godot::Vector2 &velocity);
	void set_gravity_scale(int id, double scale);
	void set_force(int id, const godot::Vector2 &force);
	double get_damp(int id) const;
	void set_damp(int id, double damp);
	void set_bounce(int id, double value);
	void set_friction(int id, double friction);
	void set_radius(int id, double radius);
	void set_solid(int id, bool solid);
	void set_heavy(int id, bool heavy);
	void set_exits(int id, bool exits);
	void set_polygon_collisions(int id, bool enabled);
	void set_continuous(int id, bool continuous);
	void set_mass(int id, double mass);
	void set_wobble(int id, double strength);
	void set_steer(int id, double force, double deadzone, double offset);
	void set_contact_reports(int id, bool enabled);
	godot::PackedInt32Array get_touches(int id) const;

	void set_draw(int id, double rotation, const godot::Vector2 &scale, const godot::Color &color, double shimmer, double shake, double cell);
	void set_draw_hit(int id, double until);
	void set_hit_flash(double until);
	int get_draw_count() const;
	godot::PackedFloat32Array get_draw_buffer(int instance_count) const;

	void step(double delta);
	int64_t get_step_usec() const;
	godot::PackedVector2Array get_positions() const;
	godot::PackedVector2Array get_velocities() const;
	godot::PackedFloat32Array get_angles() const;
	godot::PackedFloat32Array get_spins() const;
	godot::PackedInt32Array get_hits() const;
	godot::PackedInt32Array get_contacts() const;
	void set_contact_relay(bool enabled);
	bool get_clattered() const;
	godot::PackedInt32Array get_exits() const;
};
