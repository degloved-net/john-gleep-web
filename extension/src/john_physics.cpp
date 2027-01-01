#include "john_physics.h"
#include "sin_cos.h"

#include <chrono>
#include <climits>
#include <cmath>

#include <godot_cpp/core/class_db.hpp>

using namespace godot;

static constexpr float GRAVITY = 980.0f;
static constexpr float NEAR_MARGIN = 48.0f;
static constexpr float BALL_MARGIN = 2.0f;
static constexpr float DEEP_OVERLAP = 4.0f;
static constexpr float PUSH_BOOST = 8.0f;
static constexpr float FAR_AWAY = 1e30f;
static constexpr int GRID_MAX = 512;
static constexpr int SUBSTEP_MAX = 8;
static constexpr int PASS_MAX = 4;

static inline float length_squared(const Vector2 &v) {
	return v.x * v.x + v.y * v.y;
}

static inline float length(const Vector2 &v) {
	return std::sqrt(length_squared(v));
}

static inline float dot(const Vector2 &a, const Vector2 &b) {
	return a.x * b.x + a.y * b.y;
}

static inline float clamp(float value, float low, float high) {
	return value < low ? low : (value > high ? high : value);
}

static inline int to_int(float value) {
	return value >= -2147483648.0f && value < 2147483648.0f ? (int)value : INT_MIN;
}

static inline float rebound(float bounce) {
	return bounce < 1.0f ? bounce + 1.0f : 2.0f;
}

static inline int contact_key(int kind, int other) {
	return kind << 24 | other;
}

void JohnPhysics::add_sensor(int kind, int other, int *sensors, int &count) {
	const int key = contact_key(kind, other);
	for (int i = 0; i < count; i++) {
		if (sensors[i] == key) {
			return;
		}
	}
	if (count < SENSOR_MAX) {
		sensors[count++] = key;
	}
}

static bool closest_point(const Vector2 &point, const std::vector<Vector2> &outline, Vector2 &closest) {
	const int count = outline.size();
	float best = FAR_AWAY;
	bool left = false;
	bool right = false;
	for (int i = 0; i < count; i++) {
		const Vector2 &start = outline[i];
		const Vector2 edge = outline[i + 1 == count ? 0 : i + 1] - start;
		const Vector2 offset = point - start;
		const float side = edge.x * offset.y - edge.y * offset.x;
		left |= side > 0.0f;
		right |= side < 0.0f;
		const float along = dot(offset, edge) / length_squared(edge);
		const float t = along < 0.0f ? 0.0f : (1.0f < along ? 1.0f : along);
		const Vector2 candidate = edge * t + start;
		const float distance = length_squared(candidate - point);
		if (distance < best) {
			best = distance;
			closest = candidate;
		}
	}
	return !(left && right);
}

JohnPhysics::Ball *JohnPhysics::find_ball(int id) {
	return id >= 0 && id < (int)balls.size() && balls[id].active ? &balls[id] : nullptr;
}

const JohnPhysics::Ball *JohnPhysics::find_ball(int id) const {
	return id >= 0 && id < (int)balls.size() && balls[id].active ? &balls[id] : nullptr;
}

void JohnPhysics::move_polygons(float delta) {
	for (Polygon &polygon : polygons) {
		polygon.velocity = (polygon.position - polygon.last_position) / delta;
		polygon.last_position = polygon.position;
		polygon.spin = (polygon.rotation - polygon.last_rotation) / delta;
		polygon.last_rotation = polygon.rotation;
		float sine, cosine;
		sin_cos(polygon.rotation, sine, cosine);
		for (size_t i = 0; i < polygon.points.size(); i++) {
			const Vector2 &point = polygon.points[i];
			polygon.outline[i].x = point.x * cosine - point.y * sine + polygon.position.x;
			polygon.outline[i].y = point.x * sine + point.y * cosine + polygon.position.y;
		}
	}
}

void JohnPhysics::drive(float delta, Ball &ball) {
	if (ball.wobble > 0.0f) {
		noise ^= noise << 13;
		noise ^= noise >> 17;
		noise ^= noise << 5;
		const float sway = (float)(noise >> 8) * (1.0f / 8388608.0f) - 1.0f;
		ball.velocity.x += sway * ball.wobble * delta * 60.0f;
	}
	if (!(ball.steer_force > 0.0f) || steer_rows <= 0 || !(steer_column_spacing > 0.0f)) {
		return;
	}
	const int row = MAX(to_int(std::ceil((ball.position.y - steer_top) / steer_row_spacing)), 0);
	if (row >= steer_rows) {
		return;
	}
	const int last = steer_columns - 1 - (row & 1);
	const float start = -(float)last * steer_column_spacing * 0.5f;
	const int nearest = to_int(std::round((ball.position.x - start) / steer_column_spacing));
	const float column = nearest < 0 ? 0.0f : (float)MIN(nearest, last);
	const float peg_x = column * steer_column_spacing + start;
	const float peg_y = (float)row * steer_row_spacing + steer_top;
	float target = 0.0f;
	float best = FAR_AWAY;
	bool found = false;
	for (const Circle &circle : circles) {
		if (!circle.active || !circle.steer_target || !(circle.sensor_radius > 0.0f)) {
			continue;
		}
		if (std::fabs(circle.position.y - peg_y) > 1.0f || std::fabs(circle.position.x - peg_x) > steer_column_spacing * 2.5f) {
			continue;
		}
		const float distance = std::fabs(circle.position.x - ball.position.x);
		if (distance < best) {
			best = distance;
			target = circle.position.x;
			found = true;
		}
	}
	if (!found) {
		return;
	}
	float gap = target - ball.position.x;
	if (gap > 0.0f) {
		gap -= ball.steer_offset;
	} else if (gap < 0.0f) {
		gap += ball.steer_offset;
	}
	if (ball.steer_deadzone < std::fabs(gap)) {
		ball.velocity.x += (gap > 0.0f ? ball.steer_force : -ball.steer_force) * delta;
	}
}

void JohnPhysics::integrate(float delta, Ball &ball) const {
	const float drag = MAX(1.0f - ball.damp * delta, 0.0f);
	const float gravity = GRAVITY * world_gravity_scale * ball.gravity_scale;
	ball.velocity.x = ball.velocity.x * drag + (0.0f + world_force.x + ball.force.x) * delta;
	ball.velocity.y = ball.velocity.y * drag + (gravity + world_force.y + ball.force.y) * delta;
	ball.spin *= MAX(1.0f - spin_damp * delta, 0.0f);
	ball.age += delta;
	ball.position += ball.velocity * delta;
}

void JohnPhysics::bounce(const Vector2 &normal, const Vector2 &surface, Ball &ball) const {
	const Vector2 relative = ball.velocity - surface;
	const float speed = dot(relative, normal);
	if (!(speed < 0.0f)) {
		return;
	}
	const Vector2 tangent(-normal.y, normal.x);
	const float impulse = -speed * rebound(ball.bounce);
	const float grip = impulse * MIN(ball.friction, 1.0f);
	const float slip = dot(relative, tangent) - ball.spin * ball.radius;
	const float drag = clamp(-slip / 3.0f, -grip, grip);
	ball.velocity += tangent * drag + normal * impulse;
	ball.spin -= (drag + drag) / ball.radius;
}

void JohnPhysics::advance(float delta, Ball &ball, int id, int *sensors, int &sensor_count) {
	integrate(delta, ball);
	ball.near_count = 0;
	const int circle_count = circles.size();
	for (int i = 0; i < circle_count; i++) {
		const Circle &circle = circles[i];
		if (!circle.active) {
			continue;
		}
		const Vector2 offset = ball.position - circle.position;
		const float solid_reach = ball.radius + circle.solid_radius;
		const float sensor_reach = ball.radius + circle.sensor_radius;
		const float near_reach = circle.solid_radius > 0.0f ? solid_reach + NEAR_MARGIN : 0.0f;
		const float reach = MAX(near_reach, sensor_reach);
		const float squared = length_squared(offset);
		if (!(squared < reach * reach)) {
			continue;
		}
		const float distance = std::sqrt(squared);
		if (circle.solid_radius > 0.0f && distance < near_reach && ball.near_count >= 0) {
			if (ball.near_count < NEAR_MAX) {
				ball.near[ball.near_count++] = i;
			} else {
				ball.near_count = -1;
			}
		}
		if (circle.sensor_radius > 0.0f && distance < sensor_reach) {
			add_sensor(CONTACT_CIRCLE, i, sensors, sensor_count);
		}
		if (circle.solid_radius > 0.0f && distance < solid_reach && distance > 0.0f) {
			const Vector2 normal = offset / distance;
			ball.position = normal * solid_reach + circle.position;
			bounce(normal, Vector2(), ball);
			report_contact(ball, id, CONTACT_CIRCLE, i);
		}
	}
	const int polygon_count = ball.polygons ? polygons.size() : 0;
	for (int i = 0; i < polygon_count; i++) {
		const Polygon &polygon = polygons[i];
		if (!polygon.active || !(polygon.solid || polygon.sensor)) {
			continue;
		}
		if (length(ball.position - polygon.position) > polygon.reach + ball.radius) {
			continue;
		}
		Vector2 closest;
		const bool inside = closest_point(ball.position, polygon.outline, closest);
		const Vector2 offset = ball.position - closest;
		const float distance = length(offset);
		if (!inside && !(distance < ball.radius)) {
			continue;
		}
		if (polygon.sensor) {
			add_sensor(CONTACT_POLYGON, i, sensors, sensor_count);
		}
		if (polygon.solid && distance > 0.0f) {
			const Vector2 normal = (inside ? -offset : offset) / distance;
			ball.position += normal * (inside ? ball.radius + distance : ball.radius - distance);
			const Vector2 arm = closest - polygon.position;
			bounce(normal, Vector2(-arm.y, arm.x) * polygon.spin + polygon.velocity, ball);
			report_contact(ball, id, CONTACT_POLYGON, i);
		}
	}
	collide_walls(ball, id);
}

void JohnPhysics::collide_walls(Ball &ball, int id) {
	if (ball.position.x - ball.radius < left_wall) {
		ball.position.x = left_wall + ball.radius;
		bounce(Vector2(1.0f, 0.0f), Vector2(), ball);
		report_contact(ball, id, CONTACT_WALL, WALL_LEFT);
	}
	if (ball.position.x + ball.radius > right_wall) {
		ball.position.x = right_wall - ball.radius;
		bounce(Vector2(-1.0f, 0.0f), Vector2(), ball);
		report_contact(ball, id, CONTACT_WALL, WALL_RIGHT);
	}
	if (ball.age >= ceiling_grace && ball.position.y - ball.radius < ceiling) {
		ball.position.y = ceiling + ball.radius;
		bounce(Vector2(0.0f, 1.0f), Vector2(), ball);
		report_contact(ball, id, CONTACT_WALL, WALL_CEILING);
	}
	if (!ball.exits && ball.position.y + ball.radius > floor_line) {
		ball.position.y = floor_line - ball.radius;
		bounce(Vector2(0.0f, -1.0f), Vector2(), ball);
		report_contact(ball, id, CONTACT_WALL, WALL_FLOOR);
	}
}

void JohnPhysics::collide_near(Ball &ball) const {
	const bool all = ball.near_count < 0;
	const int count = all ? (int)circles.size() : ball.near_count;
	for (int i = 0; i < count; i++) {
		const Circle &circle = circles[all ? i : ball.near[i]];
		if (!circle.active || !(circle.solid_radius > 0.0f)) {
			continue;
		}
		const Vector2 offset = ball.position - circle.position;
		const float reach = ball.radius + circle.solid_radius;
		const float squared = length_squared(offset);
		if (squared < reach * reach && squared > 0.0f) {
			const Vector2 normal = offset / std::sqrt(squared);
			ball.position = normal * reach + circle.position;
			bounce(normal, Vector2(), ball);
		}
	}
}

void JohnPhysics::collide_pair(int first, int second) {
	Ball &a = balls[first];
	Ball &b = balls[second];
	const Vector2 offset = a.position - b.position;
	const float reach = a.radius + b.radius;
	const float squared = length_squared(offset);
	if (!(squared < (reach + BALL_MARGIN) * (reach + BALL_MARGIN)) || !(squared > 0.0f)) {
		return;
	}
	const float share_a = b.solid && (!a.heavy || b.heavy) ? 1.0f : 0.0f;
	const float share_b = a.solid && (!b.heavy || a.heavy) ? 1.0f : 0.0f;
	const float total = share_a + share_b;
	if (!(total > 0.0f)) {
		return;
	}
	if (pass == 0) {
		report_contact(a, first, CONTACT_BALL, second);
		report_contact(b, second, CONTACT_BALL, first);
	}
	const float distance = std::sqrt(squared);
	if (!(distance < reach)) {
		return;
	}
	const float depth = reach - distance;
	const Vector2 normal = offset / distance;
	const Vector2 tangent(-normal.y, normal.x);
	if (depth > DEEP_OVERLAP) {
		deep_overlaps++;
	}
	if (share_a > 0.0f) {
		a.push_count++;
		a.push += normal * (depth * share_a / total);
	}
	if (share_b > 0.0f) {
		b.push_count++;
		b.push -= normal * (depth * share_b / total);
	}
	const Vector2 relative = a.velocity - b.velocity;
	const float speed = dot(relative, normal);
	if (!(speed < 0.0f)) {
		return;
	}
	const float strength = -speed * rebound(a.bounce + b.bounce) / total;
	const float grip = strength * MIN(a.friction, b.friction);
	const float slip = dot(relative, tangent) - a.spin * a.radius - b.spin * b.radius;
	const float drag = clamp(-slip / (total * 3.0f), -grip, grip);
	const Vector2 impulse = tangent * drag + normal * strength;
	a.velocity += impulse * share_a;
	b.velocity -= impulse * share_b;
	a.spin -= (drag + drag) * share_a / a.radius;
	b.spin -= (drag + drag) * share_b / b.radius;
}

void JohnPhysics::collide_balls() {
	grid_balls.clear();
	float reach = 0.0f;
	Vector2 low(FAR_AWAY, FAR_AWAY);
	Vector2 high(-FAR_AWAY, -FAR_AWAY);
	for (int i = 0; i < (int)balls.size(); i++) {
		const Ball &ball = balls[i];
		if (!ball.active) {
			continue;
		}
		grid_balls.push_back(i);
		reach = MAX(reach, ball.radius);
		low = Vector2(MIN(low.x, ball.position.x), MIN(low.y, ball.position.y));
		high = Vector2(MAX(high.x, ball.position.x), MAX(high.y, ball.position.y));
	}
	const int count = grid_balls.size();
	if (count < 2) {
		return;
	}
	const float cell = reach + reach + BALL_MARGIN;
	const int columns = CLAMP(to_int((high.x - low.x) / cell), 0, GRID_MAX - 1) + 1;
	const int rows = CLAMP(to_int((high.y - low.y) / cell), 0, GRID_MAX - 1) + 1;
	grid_cells.resize(count);
	cell_balls.resize(count);
	cell_starts.assign(columns * rows + 1, 0);
	for (int i = 0; i < count; i++) {
		const Vector2 &position = balls[grid_balls[i]].position;
		const int column = CLAMP(to_int((position.x - low.x) / cell), 0, columns - 1);
		const int row = CLAMP(to_int((position.y - low.y) / cell), 0, rows - 1);
		grid_cells[i] = row * columns + column;
		cell_starts[grid_cells[i] + 1]++;
	}
	for (int i = 0; i < columns * rows; i++) {
		cell_starts[i + 1] += cell_starts[i];
	}
	cell_cursors.assign(cell_starts.begin(), cell_starts.end() - 1);
	for (int i = 0; i < count; i++) {
		cell_balls[cell_cursors[grid_cells[i]]++] = grid_balls[i];
	}
	static constexpr int SIDE[4][2] = { { 1, 0 }, { -1, 1 }, { 0, 1 }, { 1, 1 } };
	for (int row = 0; row < rows; row++) {
		for (int column = 0; column < columns; column++) {
			const int home = row * columns + column;
			const int end = cell_starts[home + 1];
			for (int i = cell_starts[home]; i < end; i++) {
				const int ball = cell_balls[i];
				for (int j = i + 1; j < end; j++) {
					collide_pair(ball, cell_balls[j]);
				}
				for (const int *side : SIDE) {
					const int x = column + side[0];
					const int y = row + side[1];
					if (x < 0 || x >= columns || y >= rows) {
						continue;
					}
					const int other = y * columns + x;
					for (int j = cell_starts[other]; j < cell_starts[other + 1]; j++) {
						collide_pair(ball, cell_balls[j]);
					}
				}
			}
		}
	}
}

void JohnPhysics::report_sensors(Ball &ball, int id, const int *sensors, int sensor_count) {
	for (int i = 0; i < sensor_count; i++) {
		bool known = false;
		for (int j = 0; j < ball.sensor_count; j++) {
			known |= ball.sensors[j] == sensors[i];
		}
		if (!known) {
			hits.push_back(id);
			hits.push_back(sensors[i] >> 24);
			hits.push_back(sensors[i] & 0xffffff);
		}
	}
	for (int i = 0; i < sensor_count; i++) {
		ball.sensors[i] = sensors[i];
	}
	ball.sensor_count = sensor_count;
}

void JohnPhysics::report_contact(Ball &ball, int id, int kind, int other) {
	const int key = contact_key(kind, other);
	int free_slot = -1;
	int oldest = -1;
	for (int i = 0; i < CONTACT_SLOTS; i++) {
		if (frame - ball.contact_frames[i] >= CONTACT_FRAMES) {
			free_slot = i;
			continue;
		}
		if (ball.contact_keys[i] == key) {
			ball.contact_frames[i] = frame;
			return;
		}
		if ((uint32_t)ball.contact_keys[i] >> 24 == CONTACT_BALL && (oldest < 0 || ball.contact_frames[i] < ball.contact_frames[oldest])) {
			oldest = i;
		}
	}
	const int slot = free_slot >= 0 || kind == CONTACT_BALL ? free_slot : oldest;
	if (slot < 0) {
		return;
	}
	ball.contact_keys[slot] = key;
	ball.contact_frames[slot] = frame;
	ball.draw_hit = hit_flash;
	if (ball.contact_reports || (contact_relay && kind == CONTACT_BALL)) {
		contacts.push_back(id);
		contacts.push_back(kind);
		contacts.push_back(other);
	} else if (kind == CONTACT_BALL) {
		clattered = true;
	}
}

void JohnPhysics::step(double p_delta) {
	const auto started = std::chrono::steady_clock::now();
	const float delta = (float)p_delta;
	hits.clear();
	contacts.clear();
	exited.clear();
	clattered = false;
	frame++;
	move_polygons(delta);
	for (int i = 0; i < (int)balls.size(); i++) {
		Ball &ball = balls[i];
		if (!ball.active) {
			continue;
		}
		drive(delta, ball);
		int substeps = 1;
		if (ball.continuous) {
			const int wanted = to_int(length(ball.velocity) * delta / ball.radius);
			substeps = CLAMP(wanted, 0, SUBSTEP_MAX - 1) + 1;
		}
		const float slice = ball.continuous ? delta / (float)substeps : delta;
		int sensors[SENSOR_MAX];
		int sensor_count = 0;
		for (int j = 0; j < substeps; j++) {
			advance(slice, ball, i, sensors, sensor_count);
		}
		report_sensors(ball, i, sensors, sensor_count);
		ball.angle += ball.spin * delta;
		if (ball.exits && ball.position.y + ball.radius > exit_line) {
			exited.push_back(i);
			ball.active = false;
			free_balls.push_back(i);
			ball_count--;
		}
	}
	pass = 0;
	while (ball_collisions) {
		deep_overlaps = 0;
		collide_balls();
		pass++;
		for (int i = 0; i < (int)balls.size(); i++) {
			Ball &ball = balls[i];
			if (!ball.active) {
				continue;
			}
			if (ball.push_count > 0) {
				ball.position += ball.push * MIN(PUSH_BOOST / (float)ball.push_count, 1.0f);
				ball.push = Vector2();
				ball.push_count = 0;
			}
			collide_near(ball);
			collide_walls(ball, i);
		}
		if (deep_overlaps * 8 <= ball_count || pass >= PASS_MAX) {
			break;
		}
	}
	step_usec = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - started).count();
}

String JohnPhysics::get_version() const {
	return "0.6.0";
}

void JohnPhysics::configure(double radius, double damp, double new_spin_damp, double new_bounce, double friction) {
	ball_radius = radius;
	ball_damp = damp;
	spin_damp = new_spin_damp;
	ball_bounce = new_bounce;
	ball_friction = friction;
}

void JohnPhysics::set_walls(double left, double right) {
	left_wall = left;
	right_wall = right;
}

void JohnPhysics::set_ceiling(double y, double grace) {
	ceiling = y;
	ceiling_grace = grace;
}

void JohnPhysics::set_exit(double y) {
	exit_line = y;
}

void JohnPhysics::set_floor(double y) {
	floor_line = y;
}

void JohnPhysics::set_world_gravity_scale(double scale) {
	world_gravity_scale = scale;
}

void JohnPhysics::set_world_force(const Vector2 &force) {
	world_force = force;
}

void JohnPhysics::set_ball_collisions(bool enabled) {
	ball_collisions = enabled;
}

void JohnPhysics::set_steer_grid(int rows, int columns, double top, double row_spacing, double column_spacing) {
	steer_rows = rows;
	steer_columns = columns;
	steer_top = top;
	steer_row_spacing = row_spacing;
	steer_column_spacing = column_spacing;
}

template <typename T>
static int store(std::vector<T> &items, std::vector<int> &free_ids, const T &item) {
	if (free_ids.empty()) {
		items.push_back(item);
		return (int)items.size() - 1;
	}
	const int id = free_ids.back();
	free_ids.pop_back();
	items[id] = item;
	return id;
}

template <typename T>
static bool release(std::vector<T> &items, std::vector<int> &free_ids, int id) {
	if (id < 0 || id >= (int)items.size() || !items[id].active) {
		return false;
	}
	items[id].active = false;
	free_ids.push_back(id);
	return true;
}

int JohnPhysics::add_circle(const Vector2 &position, double solid_radius, double sensor_radius) {
	Circle circle;
	circle.position = position;
	circle.solid_radius = solid_radius;
	circle.sensor_radius = sensor_radius;
	return store(circles, free_circles, circle);
}

void JohnPhysics::remove_circle(int id) {
	release(circles, free_circles, id);
}

void JohnPhysics::clear_circles() {
	circles.clear();
	free_circles.clear();
}

void JohnPhysics::set_circle_position(int id, const Vector2 &position) {
	if (id >= 0 && id < (int)circles.size()) {
		circles[id].position = position;
	}
}

void JohnPhysics::set_circle_radii(int id, double solid_radius, double sensor_radius) {
	if (id >= 0 && id < (int)circles.size()) {
		circles[id].solid_radius = solid_radius;
		circles[id].sensor_radius = sensor_radius;
	}
}

void JohnPhysics::set_circle_steer_target(int id, bool enabled) {
	if (id >= 0 && id < (int)circles.size()) {
		circles[id].steer_target = enabled;
	}
}

int JohnPhysics::add_polygon(const PackedVector2Array &points, const Vector2 &position, double rotation, bool solid, bool sensor) {
	Polygon polygon;
	polygon.points.assign(points.ptr(), points.ptr() + points.size());
	polygon.outline.resize(points.size());
	for (const Vector2 &point : polygon.points) {
		polygon.reach = MAX(polygon.reach, length(point));
	}
	polygon.position = position;
	polygon.rotation = rotation;
	polygon.last_position = position;
	polygon.last_rotation = rotation;
	polygon.solid = solid;
	polygon.sensor = sensor;
	return store(polygons, free_polygons, polygon);
}

void JohnPhysics::remove_polygon(int id) {
	release(polygons, free_polygons, id);
}

void JohnPhysics::clear_polygons() {
	polygons.clear();
	free_polygons.clear();
}

void JohnPhysics::set_polygon_transform(int id, const Vector2 &position, double rotation) {
	if (id >= 0 && id < (int)polygons.size()) {
		polygons[id].position = position;
		polygons[id].rotation = rotation;
	}
}

void JohnPhysics::set_polygon_parts(int id, bool solid, bool sensor) {
	if (id >= 0 && id < (int)polygons.size()) {
		polygons[id].solid = solid;
		polygons[id].sensor = sensor;
	}
}

int JohnPhysics::add_ball(const Vector2 &position, const Vector2 &velocity) {
	Ball ball;
	ball.position = position;
	ball.velocity = velocity;
	ball.radius = ball_radius;
	ball.damp = ball_damp;
	ball.bounce = ball_bounce;
	ball.friction = ball_friction;
	for (int &seen : ball.contact_frames) {
		seen = frame - CONTACT_FRAMES;
	}
	ball_count++;
	return store(balls, free_balls, ball);
}

void JohnPhysics::remove_ball(int id) {
	if (release(balls, free_balls, id)) {
		ball_count--;
	}
}

void JohnPhysics::clear_balls() {
	balls.clear();
	free_balls.clear();
	ball_count = 0;
}

bool JohnPhysics::has_ball(int id) const {
	return find_ball(id) != nullptr;
}

int JohnPhysics::get_ball_count() const {
	return ball_count;
}

void JohnPhysics::pull_balls(const Vector2 &position, double p_radius, double p_dead_zone, double p_impulse) {
	const float radius = p_radius;
	const float dead_zone = p_dead_zone;
	const float impulse = p_impulse;
	for (Ball &ball : balls) {
		if (!ball.active) {
			continue;
		}
		const Vector2 offset = position - ball.position;
		const float distance = length(offset);
		if (distance >= dead_zone && distance < radius && distance > 0.0f) {
			ball.velocity += offset / distance * ((1.0f - distance / radius) * impulse * ball.inverse_mass);
		}
	}
}

Vector2 JohnPhysics::get_position(int id) const {
	const Ball *ball = find_ball(id);
	return ball ? ball->position : Vector2();
}

void JohnPhysics::set_position(int id, const Vector2 &position) {
	if (Ball *ball = find_ball(id)) {
		ball->position = position;
	}
}

Vector2 JohnPhysics::get_velocity(int id) const {
	const Ball *ball = find_ball(id);
	return ball ? ball->velocity : Vector2();
}

void JohnPhysics::set_velocity(int id, const Vector2 &velocity) {
	if (Ball *ball = find_ball(id)) {
		ball->velocity = velocity;
	}
}

void JohnPhysics::set_gravity_scale(int id, double scale) {
	if (Ball *ball = find_ball(id)) {
		ball->gravity_scale = scale;
	}
}

void JohnPhysics::set_force(int id, const Vector2 &force) {
	if (Ball *ball = find_ball(id)) {
		ball->force = force;
	}
}

double JohnPhysics::get_damp(int id) const {
	const Ball *ball = find_ball(id);
	return ball ? ball->damp : 0.0;
}

void JohnPhysics::set_damp(int id, double damp) {
	if (Ball *ball = find_ball(id)) {
		ball->damp = damp;
	}
}

void JohnPhysics::set_bounce(int id, double value) {
	if (Ball *ball = find_ball(id)) {
		ball->bounce = value;
	}
}

void JohnPhysics::set_friction(int id, double friction) {
	if (Ball *ball = find_ball(id)) {
		ball->friction = friction;
	}
}

void JohnPhysics::set_radius(int id, double radius) {
	if (Ball *ball = find_ball(id)) {
		ball->radius = radius;
	}
}

void JohnPhysics::set_solid(int id, bool solid) {
	if (Ball *ball = find_ball(id)) {
		ball->solid = solid;
	}
}

void JohnPhysics::set_heavy(int id, bool heavy) {
	if (Ball *ball = find_ball(id)) {
		ball->heavy = heavy;
	}
}

void JohnPhysics::set_exits(int id, bool exits) {
	if (Ball *ball = find_ball(id)) {
		ball->exits = exits;
	}
}

void JohnPhysics::set_polygon_collisions(int id, bool enabled) {
	if (Ball *ball = find_ball(id)) {
		ball->polygons = enabled;
	}
}

void JohnPhysics::set_continuous(int id, bool continuous) {
	if (Ball *ball = find_ball(id)) {
		ball->continuous = continuous;
	}
}

void JohnPhysics::set_mass(int id, double mass) {
	Ball *ball = find_ball(id);
	if (ball && mass > 0.0) {
		ball->inverse_mass = 1.0 / mass;
	}
}

void JohnPhysics::set_wobble(int id, double strength) {
	if (Ball *ball = find_ball(id)) {
		ball->wobble = strength;
	}
}

void JohnPhysics::set_steer(int id, double force, double deadzone, double offset) {
	if (Ball *ball = find_ball(id)) {
		ball->steer_force = force;
		ball->steer_deadzone = deadzone;
		ball->steer_offset = offset;
	}
}

void JohnPhysics::set_contact_reports(int id, bool enabled) {
	if (Ball *ball = find_ball(id)) {
		ball->contact_reports = enabled;
	}
}

PackedInt32Array JohnPhysics::get_touches(int id) const {
	PackedInt32Array touches;
	if (const Ball *ball = find_ball(id)) {
		for (int i = 0; i < CONTACT_SLOTS; i++) {
			if (frame - ball->contact_frames[i] < CONTACT_FRAMES) {
				touches.push_back(ball->contact_keys[i] >> 24);
				touches.push_back(ball->contact_keys[i] & 0xffffff);
			}
		}
	}
	return touches;
}

void JohnPhysics::set_draw(int id, double rotation, const Vector2 &scale, const Color &color, double shimmer, double shake, double cell) {
	if (Ball *ball = find_ball(id)) {
		ball->drawn = true;
		ball->draw_rotation = rotation;
		ball->draw_scale = scale;
		ball->draw_color = color;
		ball->draw_shimmer = shimmer;
		ball->draw_shake = shake;
		ball->draw_cell = cell;
	}
}

void JohnPhysics::set_draw_hit(int id, double until) {
	if (Ball *ball = find_ball(id)) {
		ball->draw_hit = until;
	}
}

void JohnPhysics::set_hit_flash(double until) {
	hit_flash = until;
}

int JohnPhysics::get_draw_count() const {
	int count = 0;
	for (const Ball &ball : balls) {
		count += ball.active && ball.drawn;
	}
	return count;
}

PackedFloat32Array JohnPhysics::get_draw_buffer(int instance_count) const {
	PackedFloat32Array buffer;
	buffer.resize(MAX(instance_count, 0) * 16);
	buffer.fill(0.0f);
	float *out = buffer.ptrw();
	int written = 0;
	for (const Ball &ball : balls) {
		if (written >= instance_count) {
			break;
		}
		if (!ball.active || !ball.drawn) {
			continue;
		}
		float sine, cosine;
		sin_cos(ball.angle + ball.draw_rotation, sine, cosine);
		out[0] = cosine * ball.draw_scale.x;
		out[1] = -sine * ball.draw_scale.y;
		out[3] = ball.position.x;
		out[4] = sine * ball.draw_scale.x;
		out[5] = cosine * ball.draw_scale.y;
		out[7] = ball.position.y;
		out[8] = ball.draw_color.r;
		out[9] = ball.draw_color.g;
		out[10] = ball.draw_color.b;
		out[11] = ball.draw_color.a;
		out[12] = ball.draw_shimmer;
		out[13] = ball.draw_shake;
		out[14] = ball.draw_hit;
		out[15] = ball.draw_cell;
		out += 16;
		written++;
	}
	return buffer;
}

int64_t JohnPhysics::get_step_usec() const {
	return step_usec;
}

PackedVector2Array JohnPhysics::get_positions() const {
	PackedVector2Array positions;
	positions.resize(balls.size());
	Vector2 *out = positions.ptrw();
	for (const Ball &ball : balls) {
		*out++ = ball.position;
	}
	return positions;
}

PackedVector2Array JohnPhysics::get_velocities() const {
	PackedVector2Array velocities;
	velocities.resize(balls.size());
	Vector2 *out = velocities.ptrw();
	for (const Ball &ball : balls) {
		*out++ = ball.velocity;
	}
	return velocities;
}

PackedFloat32Array JohnPhysics::get_angles() const {
	PackedFloat32Array angles;
	angles.resize(balls.size());
	float *out = angles.ptrw();
	for (const Ball &ball : balls) {
		*out++ = ball.angle;
	}
	return angles;
}

PackedFloat32Array JohnPhysics::get_spins() const {
	PackedFloat32Array spins;
	spins.resize(balls.size());
	float *out = spins.ptrw();
	for (const Ball &ball : balls) {
		*out++ = ball.spin;
	}
	return spins;
}

PackedInt32Array JohnPhysics::get_hits() const {
	return hits;
}

PackedInt32Array JohnPhysics::get_contacts() const {
	return contacts;
}

void JohnPhysics::set_contact_relay(bool enabled) {
	contact_relay = enabled;
}

bool JohnPhysics::get_clattered() const {
	return clattered;
}

PackedInt32Array JohnPhysics::get_exits() const {
	return exited;
}

void JohnPhysics::_bind_methods() {
	BIND_CONSTANT(CONTACT_BALL);
	BIND_CONSTANT(CONTACT_CIRCLE);
	BIND_CONSTANT(CONTACT_WALL);
	BIND_CONSTANT(CONTACT_POLYGON);
	BIND_CONSTANT(WALL_LEFT);
	BIND_CONSTANT(WALL_RIGHT);
	BIND_CONSTANT(WALL_CEILING);
	BIND_CONSTANT(WALL_FLOOR);

	ClassDB::bind_method(D_METHOD("get_version"), &JohnPhysics::get_version);
	ClassDB::bind_method(D_METHOD("configure", "ball_radius", "damp", "spin_damp", "bounce", "friction"), &JohnPhysics::configure);
	ClassDB::bind_method(D_METHOD("set_walls", "left", "right"), &JohnPhysics::set_walls);
	ClassDB::bind_method(D_METHOD("set_ceiling", "y", "grace"), &JohnPhysics::set_ceiling);
	ClassDB::bind_method(D_METHOD("set_exit", "y"), &JohnPhysics::set_exit);
	ClassDB::bind_method(D_METHOD("set_floor", "y"), &JohnPhysics::set_floor);
	ClassDB::bind_method(D_METHOD("set_world_gravity_scale", "scale"), &JohnPhysics::set_world_gravity_scale);
	ClassDB::bind_method(D_METHOD("set_world_force", "force"), &JohnPhysics::set_world_force);
	ClassDB::bind_method(D_METHOD("set_ball_collisions", "enabled"), &JohnPhysics::set_ball_collisions);
	ClassDB::bind_method(D_METHOD("set_steer_grid", "rows", "columns", "top", "row_spacing", "column_spacing"), &JohnPhysics::set_steer_grid);

	ClassDB::bind_method(D_METHOD("add_circle", "position", "solid_radius", "sensor_radius"), &JohnPhysics::add_circle);
	ClassDB::bind_method(D_METHOD("remove_circle", "id"), &JohnPhysics::remove_circle);
	ClassDB::bind_method(D_METHOD("clear_circles"), &JohnPhysics::clear_circles);
	ClassDB::bind_method(D_METHOD("set_circle_position", "id", "position"), &JohnPhysics::set_circle_position);
	ClassDB::bind_method(D_METHOD("set_circle_radii", "id", "solid_radius", "sensor_radius"), &JohnPhysics::set_circle_radii);
	ClassDB::bind_method(D_METHOD("set_circle_steer_target", "id", "enabled"), &JohnPhysics::set_circle_steer_target);

	ClassDB::bind_method(D_METHOD("add_polygon", "points", "position", "rotation", "solid", "sensor"), &JohnPhysics::add_polygon);
	ClassDB::bind_method(D_METHOD("remove_polygon", "id"), &JohnPhysics::remove_polygon);
	ClassDB::bind_method(D_METHOD("clear_polygons"), &JohnPhysics::clear_polygons);
	ClassDB::bind_method(D_METHOD("set_polygon_transform", "id", "position", "rotation"), &JohnPhysics::set_polygon_transform);
	ClassDB::bind_method(D_METHOD("set_polygon_parts", "id", "solid", "sensor"), &JohnPhysics::set_polygon_parts);

	ClassDB::bind_method(D_METHOD("add_ball", "position", "velocity"), &JohnPhysics::add_ball);
	ClassDB::bind_method(D_METHOD("remove_ball", "id"), &JohnPhysics::remove_ball);
	ClassDB::bind_method(D_METHOD("clear_balls"), &JohnPhysics::clear_balls);
	ClassDB::bind_method(D_METHOD("has_ball", "id"), &JohnPhysics::has_ball);
	ClassDB::bind_method(D_METHOD("get_ball_count"), &JohnPhysics::get_ball_count);
	ClassDB::bind_method(D_METHOD("pull_balls", "position", "radius", "dead_zone", "impulse"), &JohnPhysics::pull_balls);

	ClassDB::bind_method(D_METHOD("get_position", "id"), &JohnPhysics::get_position);
	ClassDB::bind_method(D_METHOD("set_position", "id", "position"), &JohnPhysics::set_position);
	ClassDB::bind_method(D_METHOD("get_velocity", "id"), &JohnPhysics::get_velocity);
	ClassDB::bind_method(D_METHOD("set_velocity", "id", "velocity"), &JohnPhysics::set_velocity);
	ClassDB::bind_method(D_METHOD("set_gravity_scale", "id", "scale"), &JohnPhysics::set_gravity_scale);
	ClassDB::bind_method(D_METHOD("set_force", "id", "force"), &JohnPhysics::set_force);
	ClassDB::bind_method(D_METHOD("get_damp", "id"), &JohnPhysics::get_damp);
	ClassDB::bind_method(D_METHOD("set_damp", "id", "damp"), &JohnPhysics::set_damp);
	ClassDB::bind_method(D_METHOD("set_bounce", "id", "bounce"), &JohnPhysics::set_bounce);
	ClassDB::bind_method(D_METHOD("set_friction", "id", "friction"), &JohnPhysics::set_friction);
	ClassDB::bind_method(D_METHOD("set_radius", "id", "radius"), &JohnPhysics::set_radius);
	ClassDB::bind_method(D_METHOD("set_solid", "id", "solid"), &JohnPhysics::set_solid);
	ClassDB::bind_method(D_METHOD("set_heavy", "id", "heavy"), &JohnPhysics::set_heavy);
	ClassDB::bind_method(D_METHOD("set_exits", "id", "exits"), &JohnPhysics::set_exits);
	ClassDB::bind_method(D_METHOD("set_polygon_collisions", "id", "enabled"), &JohnPhysics::set_polygon_collisions);
	ClassDB::bind_method(D_METHOD("set_continuous", "id", "continuous"), &JohnPhysics::set_continuous);
	ClassDB::bind_method(D_METHOD("set_mass", "id", "mass"), &JohnPhysics::set_mass);
	ClassDB::bind_method(D_METHOD("set_wobble", "id", "strength"), &JohnPhysics::set_wobble);
	ClassDB::bind_method(D_METHOD("set_steer", "id", "force", "deadzone", "offset"), &JohnPhysics::set_steer);
	ClassDB::bind_method(D_METHOD("set_contact_reports", "id", "enabled"), &JohnPhysics::set_contact_reports);
	ClassDB::bind_method(D_METHOD("get_touches", "id"), &JohnPhysics::get_touches);

	ClassDB::bind_method(D_METHOD("set_draw", "id", "rotation", "scale", "color", "shimmer", "shake", "cell"), &JohnPhysics::set_draw);
	ClassDB::bind_method(D_METHOD("set_draw_hit", "id", "until"), &JohnPhysics::set_draw_hit);
	ClassDB::bind_method(D_METHOD("set_hit_flash", "until"), &JohnPhysics::set_hit_flash);
	ClassDB::bind_method(D_METHOD("get_draw_count"), &JohnPhysics::get_draw_count);
	ClassDB::bind_method(D_METHOD("get_draw_buffer", "instance_count"), &JohnPhysics::get_draw_buffer);

	ClassDB::bind_method(D_METHOD("step", "delta"), &JohnPhysics::step);
	ClassDB::bind_method(D_METHOD("get_step_usec"), &JohnPhysics::get_step_usec);
	ClassDB::bind_method(D_METHOD("get_positions"), &JohnPhysics::get_positions);
	ClassDB::bind_method(D_METHOD("get_velocities"), &JohnPhysics::get_velocities);
	ClassDB::bind_method(D_METHOD("get_angles"), &JohnPhysics::get_angles);
	ClassDB::bind_method(D_METHOD("get_spins"), &JohnPhysics::get_spins);
	ClassDB::bind_method(D_METHOD("get_hits"), &JohnPhysics::get_hits);
	ClassDB::bind_method(D_METHOD("get_contacts"), &JohnPhysics::get_contacts);
	ClassDB::bind_method(D_METHOD("set_contact_relay", "enabled"), &JohnPhysics::set_contact_relay);
	ClassDB::bind_method(D_METHOD("get_clattered"), &JohnPhysics::get_clattered);
	ClassDB::bind_method(D_METHOD("get_exits"), &JohnPhysics::get_exits);
}
