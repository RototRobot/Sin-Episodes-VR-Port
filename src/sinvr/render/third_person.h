// Third person: over the shoulder, or the whole place as a board game.
//
// Two kinds of character. MIRROR: it stays where the player is, and head, hands,
// gun and shots are placed exactly as in first person, so everything done by hand
// still works and the character does it too; only the EYES move, to a seat behind
// and beside it. ANIMATED (body_anim.h): it stands where the game's player stands
// and moves by animation, turns by itself, and holds the gun for the player, whose
// head and hands only look and point.
//
// The BOARD is the animated one seen from further off by a giant: the head's and
// the hands' movement and the eyes' distance apart are all multiplied, so the
// character is as tall as a playing piece.
//
//   seat    a level offset from the eyes, along the way the PLAY SPACE faces
//           (stick turns and recentring move that; looking and aiming do not)
//   walls   the seat comes in at once when one is behind it, and goes back slowly
//   target  what the player points at from the seat. The gun is turned to it from
//           where the character holds it, so the two lines meet there
//
// No engine in here: rays come in as a callable (from, to, fraction, startSolid).
#pragma once

#include <math.h>
#include "../sdk/source_interfaces.h"

namespace sinvr {

struct ThirdPersonSettings
{
	int mode = 0;             // third_person: 0 first person, 1 third person, 2 board
	bool mirror = false;      // third_person_mirror: the character copies the player
	bool freeTurn = true;     // third_person_free_turn: it faces where it walks, until it aims
	float aimHelp = 0.5f;     // third_person_aim_help, 0..1
	float boardSize = 15.0f;  // board_size: the character's height, centimetres
	float boardBack = 0.5f;   // board_distance, metres in the room
	float boardUp = 0.35f;    // board_height
	bool boardWalls = true;   // board_walls: grow the board to stay under the ceiling
	float back = 1.6f;        // third_person_distance, metres
	float up = 0.15f;         // third_person_height, above the character's eyes
	float side = 0.45f;       // third_person_side, towards the gun hand
	bool walls = true;        // third_person_walls
};

struct Turn3
{
	float m[3][3] = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };

	Vector operator*( const Vector& v ) const
	{
		return Vector{ m[0][0] * v.x + m[0][1] * v.y + m[0][2] * v.z,
					   m[1][0] * v.x + m[1][1] * v.y + m[1][2] * v.z,
					   m[2][0] * v.x + m[2][1] * v.y + m[2][2] * v.z };
	}
	Turn3 operator*( const Turn3& o ) const
	{
		Turn3 r;
		for ( int i = 0; i < 3; ++i )
			for ( int j = 0; j < 3; ++j )
				r.m[i][j] = m[i][0] * o.m[0][j] + m[i][1] * o.m[1][j] + m[i][2] * o.m[2][j];
		return r;
	}
	// The smallest turn taking unit `a` onto unit `b`.
	static Turn3 Between( const Vector& a, const Vector& b )
	{
		Turn3 r;
		const float x = a.y * b.z - a.z * b.y, y = a.z * b.x - a.x * b.z, z = a.x * b.y - a.y * b.x;
		const float c = a.x * b.x + a.y * b.y + a.z * b.z;
		if ( c < -0.999f )
			return r;   // opposite: no one answer
		const float k = 1.0f / ( 1.0f + c );
		r.m[0][0] = c + x * x * k;  r.m[0][1] = x * y * k - z;  r.m[0][2] = x * z * k + y;
		r.m[1][0] = x * y * k + z;  r.m[1][1] = c + y * y * k;  r.m[1][2] = y * z * k - x;
		r.m[2][0] = x * z * k - y;  r.m[2][1] = y * z * k + x;  r.m[2][2] = c + z * z * k;
		return r;
	}
};

class ThirdPersonView
{
public:
	static constexpr float kUnits = 39.37f;       // a metre
	static constexpr float kWallGap = 12.0f;      // off a wall
	static constexpr float kNearest = 70.0f;      // the gun turns to nothing nearer
	static constexpr float kFar = 6000.0f;

	void SetSettings( const ThirdPersonSettings& s ) { m_settings = s; }
	const ThirdPersonSettings& Settings() const { return m_settings; }

	bool Active() const { return m_active; }
	bool Animated() const { return m_active && m_animated; }
	bool Board() const { return Animated() && m_board; }
	// How many times bigger than life the player is.
	float Scale() const { return Animated() ? m_scale : 1.0f; }
	const Vector& Offset() const { return m_offset; }     // zero when not active
	float Share() const { return m_share; }
	// The seat is far enough away for the character's head to be drawn.
	bool ShowHead() const
	{
		return m_active && m_offset.x * m_offset.x + m_offset.y * m_offset.y + m_offset.z * m_offset.z > 18.0f * 18.0f;
	}

	void Leave()
	{
		m_active = m_animated = m_board = false;
		m_scale = 1.0f;
		m_offset = Vector{ 0, 0, 0 };
		m_haveTarget = false;
	}

	// `eye`: the character's. `yaw`: the play space's heading, degrees.
	template <class Ray>
	void UpdateSeat( const Vector& eye, float yaw, bool leftHanded, float dt, Ray ray )
	{
		const float a = yaw * 0.01745329252f;
		const Vector f = { cosf( a ), sinf( a ), 0.0f }, r = { sinf( a ), -cosf( a ), 0.0f };
		const float side = m_settings.side * kUnits * ( leftHanded ? -1.0f : 1.0f );
		const float back = m_settings.back * kUnits, up = m_settings.up * kUnits;

		// Sideways first, then back: one slanted line would end up behind the
		// character's head as soon as there was a wall behind.
		Vector beside = { r.x * side, r.y * side, up };
		float sideShare = 1.0f, backShare = 1.0f;
		if ( m_settings.walls )
		{
			const float len = sqrtf( side * side + up * up );
			if ( len > 0.1f )
			{
				const float k = ( len + kWallGap ) / len;
				float fr = 1.0f;
				bool solid = false;
				if ( ray( eye, Add( eye, beside, k ), fr, solid ) && !solid )
					sideShare = Clamp01( ( fr * ( len + kWallGap ) - kWallGap ) / len );
			}
		}
		Toward( m_side, sideShare, dt );
		beside = Vector{ beside.x * m_side, beside.y * m_side, beside.z * m_side };
		if ( m_settings.walls && back > 0.1f )
		{
			// Five rays: a pole or a railing stops one or two, a wall most of them.
			const Vector from = Add( eye, beside, 1.0f );
			const float reach = back + kWallGap;
			int hits = 0;
			bool middle = false;
			float nearest = 1.0f;
			static const float off[5][2] = { { 0, 0 }, { 12, 0 }, { -12, 0 }, { 0, 10 }, { 0, -10 } };
			for ( int i = 0; i < 5; ++i )
			{
				const Vector to = { from.x - f.x * reach + r.x * off[i][0],
									from.y - f.y * reach + r.y * off[i][0], from.z + off[i][1] };
				float fr = 1.0f;
				bool solid = false;
				if ( !ray( from, to, fr, solid ) || solid )
					continue;
				++hits;
				middle = middle || i == 0;
				nearest = fr < nearest ? fr : nearest;
			}
			if ( middle && hits >= 4 )
				backShare = Clamp01( ( nearest * reach - kWallGap ) / back );
		}
		Toward( m_share, backShare, dt );
		if ( !m_active )
		{
			m_dist = 0.0f;
			m_active = true;
		}
		const float b = back * m_share;
		m_offset = Vector{ beside.x - f.x * b, beside.y - f.y * b, beside.z };
	}

	// The seat for an ANIMATED character. `origin` is the game's own eye, `floorZ`
	// under it, `jump` true when the seat should be there at once (a recentre, a
	// change of view). Offset() is from `origin`.
	template <class Ray>
	void UpdateAnimatedSeat( const Vector& origin, float floorZ, float yaw, bool leftHanded, bool jump, float dt, Ray ray )
	{
		const bool board = m_settings.mode == 2;
		const float a = yaw * 0.01745329252f;
		const Vector f = { cosf( a ), sinf( a ), 0.0f }, r = { sinf( a ), -cosf( a ), 0.0f };
		const float size = m_settings.boardSize < 5.0f ? 5.0f : m_settings.boardSize;
		const float whole = board ? 180.0f / size : 1.0f;
		const float eyeZ = origin.z > floorZ + 20.0f ? origin.z : floorZ + 20.0f;

		// What the seat hangs from: the character's place and a slowly followed eye
		// height, neither of which a step or a crouch shakes. The board has some play
		// sideways, so a small step does not move all of it.
		const float dx = origin.x - m_pivot.x, dy = origin.y - m_pivot.y;
		const float gap = sqrtf( dx * dx + dy * dy );
		const float slack = board ? 0.10f * kUnits * whole : 0.0f;
		if ( !m_active || !m_animated || m_board != board || jump || gap > 3.0f * kUnits + slack ||
			 fabsf( eyeZ - m_pivot.z ) > 3.0f * kUnits )
		{
			m_pivot = Vector{ origin.x, origin.y, eyeZ };
			m_room = -1.0f;
			m_dist = 0.0f;
		}
		else
		{
			if ( gap > slack )
			{
				const float k = ( gap - slack ) / gap;
				m_pivot.x += dx * k;
				m_pivot.y += dy * k;
			}
			m_pivot.z += ( eyeZ - m_pivot.z ) * Follow( dt, board ? 0.35f : 0.12f );
		}
		if ( m_room < 0.0f )
			m_side = m_share = 1.0f;
		m_active = m_animated = true;
		m_board = board;

		if ( !board )
		{
			m_scale = 1.0f;
			const Vector keep = m_pivot;
			UpdateSeat( keep, yaw, leftHanded, m_room < 0.0f ? -1.0f : dt, ray );
			m_room = 1.0f;
		}
		else
		{
			const float back = m_settings.boardBack * kUnits * whole, up = m_settings.boardUp * kUnits * whole;
			const float len = sqrtf( back * back + up * up );
			float room = 1.0f;
			if ( m_settings.boardWalls && len > 1.0f )
			{
				// The board grows where it stands: nearer AND bigger, so it stays
				// at arm's length and only shows less of the place.
				const Vector out = { -f.x * back / len, -f.y * back / len, up / len };
				const Vector over = { r.y * out.z - r.z * out.y, r.z * out.x - r.x * out.z, r.x * out.y - r.y * out.x };
				static const float off[5][2] = { { 0, 0 }, { 14, 0 }, { -14, 0 }, { 0, 12 }, { 0, -12 } };
				int hits = 0;
				bool middle = false;
				float nearest = 1.0f;
				const float reach = len + kWallGap;
				for ( int i = 0; i < 5; ++i )
				{
					const Vector from = Add( Add( m_pivot, r, off[i][0] ), over, off[i][1] );
					float fr = 1.0f;
					bool solid = false;
					if ( !ray( from, Add( from, out, reach ), fr, solid ) || solid )
						continue;
					++hits;
					middle = middle || i == 0;
					nearest = fr < nearest ? fr : nearest;
				}
				if ( middle && hits >= 4 )
					room = Clamp01( ( nearest * reach - kWallGap ) / len );
			}
			const float least = 1.0f / whole > 0.05f ? 1.0f / whole : 0.05f;
			room = room < least ? least : room;
			if ( m_room < 0.0f )
				m_room = room;
			else
				m_room += ( room - m_room ) * Follow( dt, room < m_room ? 0.15f : 0.9f );
			m_scale = whole * m_room;
			m_scale = m_scale < 1.0f ? 1.0f : m_scale;
			m_offset = Vector{ -f.x * back * m_room, -f.y * back * m_room, up * m_room };
		}
		m_offset = Vector{ m_offset.x + m_pivot.x - origin.x, m_offset.y + m_pivot.y - origin.y,
						   m_offset.z + m_pivot.z - origin.z };
	}

	// What an animated character is to aim at: `hand` along `dir`, the first thing
	// there. `cast( from, to, radius, fraction, solid, person, up )` says what was
	// hit; `person` is set to where to shoot it. A ray that comes near a person means
	// the person; on the board, a point on the floor means someone standing there.
	template <class Cast>
	void PointAt( const Vector& eye, const Vector& hand, const Vector& dir, float dt, Cast cast )
	{
		// From the board's height a hand may be in the ceiling, and over the shoulder
		// what is between it and the character is not meant.
		const float along = ( eye.x - hand.x ) * dir.x + ( eye.y - hand.y ) * dir.y + ( eye.z - hand.z ) * dir.z;
		Vector from = hand;
		if ( !m_board )
			from = Add( hand, dir, along > 0.0f ? along : 0.0f );
		float fr = 1.0f;
		bool solid = false, person = false, up = false;
		Vector who = { 0, 0, 0 };
		bool hit = cast( from, Add( from, dir, kFar ), 0.0f, fr, solid, person, who, up );
		if ( ( solid || !m_settings.boardWalls ) && m_board && dir.z < -0.05f && hand.z > eye.z + 24.0f )
		{
			// Through the ceiling: from a little over the character's head.
			from = Add( hand, dir, ( hand.z - ( eye.z + 24.0f ) ) / -dir.z );
			hit = cast( from, Add( from, dir, kFar ), 0.0f, fr, solid, person, who, up );
		}
		float dist = hit && !solid ? fr * kFar : kFar;
		m_target = Add( from, dir, dist );
		m_onPerson = person;
		if ( person && m_board )
			m_target = who;      // not the foot the finger happens to be on
		if ( !person && m_settings.aimHelp > 0.0f )
		{
			const float wide = m_settings.aimHelp * ( m_board ? 44.0f : 20.0f ) * ( m_onPersonHelp ? 1.5f : 1.0f );
			// Towards someone STANDING where the ray meets the floor, and a little past:
			// a wide sweep to the floor itself would stop at the floor.
			Vector to = Add( from, dir, dist < 2400.0f ? dist : 2400.0f );
			if ( up )
				to.z += wide + 6.0f > 40.0f ? wide + 6.0f : 40.0f;
			const Vector tv = { to.x - from.x, to.y - from.y, to.z - from.z };
			const float reach = sqrtf( tv.x * tv.x + tv.y * tv.y + tv.z * tv.z ) + 0.001f;
			const Vector td = { tv.x / reach, tv.y / reach, tv.z / reach };
			const float start = m_board ? reach * 0.2f : 40.0f;     // not the character itself
			float f2 = 1.0f;
			bool s2 = false, p2 = false, u2 = false;
			if ( reach > start + 1.0f &&
				 cast( Add( from, td, start ), Add( to, td, up ? wide * 0.5f : 0.0f ), wide, f2, s2, p2, who, u2 ) && p2 )
			{
				person = true;
				m_target = who;
			}
		}
		m_onPersonHelp = person && !m_onPerson;
		m_people += m_onPerson;
		m_helped += m_onPersonHelp;
		Vector want = m_target;
		if ( !person && m_board && hit && up )
			want.z += 44.0f;
		// Softly from one thing to the next, by the angle it makes at the character.
		const float ax = want.x - eye.x, ay = want.y - eye.y, az = want.z - eye.z;
		const float d = sqrtf( ax * ax + ay * ay + az * az );
		if ( d < 30.0f )      // at the character's own feet: keep the last direction
			return;
		const Vector to = { ax / d, ay / d, az / d };
		if ( m_dist <= 0.0f )
		{
			m_dist = d;
			m_toward = to;
		}
		else
		{
			const float k = Follow( dt, 0.035f );
			m_dist = 1.0f / ( 1.0f / m_dist + ( 1.0f / d - 1.0f / m_dist ) * k );
			m_toward = Unit( Vector{ m_toward.x + ( to.x - m_toward.x ) * k, m_toward.y + ( to.y - m_toward.y ) * k,
									 m_toward.z + ( to.z - m_toward.z ) * k } );
		}
		m_aimAt = Add( eye, m_toward, m_dist );
		m_haveTarget = true;
		m_weight = 1.0f;
	}
	const Vector& Toward() const { return m_toward; }     // unit, from the character's eyes
	bool HaveTarget() const { return m_haveTarget; }
	unsigned int People() const { return m_people; }
	unsigned int Helped() const { return m_helped; }

	// What the player points at: from `hand` (at the seat) along `dir`, starting
	// level with the character -- what is between the two is not meant.
	template <class Ray>
	void UpdateTarget( const Vector& eye, const Vector& hand, const Vector& dir, float dt, Ray ray )
	{
		const float along = ( eye.x - hand.x ) * dir.x + ( eye.y - hand.y ) * dir.y + ( eye.z - hand.z ) * dir.z;
		const Vector from = Add( hand, dir, along > 0.0f ? along : 0.0f );
		float fr = 1.0f, dist = kFar;
		bool solid = false;
		if ( ray( from, Add( from, dir, kFar ), fr, solid ) && !solid )
			dist = fr * kFar;
		m_target = Add( from, dir, dist );
		// The gun follows an edge or a passer-by softly, by 1/distance: that is
		// what the angle goes by.
		const float d = dist < kNearest ? kNearest : dist;
		if ( m_dist <= 0.0f )
			m_dist = d;
		else
			m_dist = 1.0f / ( 1.0f / m_dist + ( 1.0f / d - 1.0f / m_dist ) * Follow( dt, 0.04f ) );
		m_aimAt = Add( from, dir, m_dist );
		m_haveTarget = true;
	}
	void ClearTarget() { m_haveTarget = false; }

	// The turn that puts the gun on the target. `shot( turn )` and `muzzle( turn )`
	// say where the shot would go and start with a turn applied. Large turns fade
	// out: a gun hanging at the side points at the floor beside the SEAT, and the
	// character must not swing round to it.
	template <class Shot, class Muzzle>
	Turn3 Solve( Shot shot, Muzzle muzzle )
	{
		Turn3 t;
		m_weight = 0.0f;
		if ( !m_haveTarget )
			return t;
		const Vector natural = shot( t );
		const Vector first = Unit( Add( m_aimAt, muzzle( t ), -1.0f ) );
		float c = natural.x * first.x + natural.y * first.y + natural.z * first.z;
		c = c < -1.0f ? -1.0f : c > 1.0f ? 1.0f : c;
		m_angle = acosf( c ) * 57.29578f;
		const float x = Clamp01( ( m_angle - 28.0f ) / 27.0f );
		m_weight = 1.0f - x * x * ( 3.0f - 2.0f * x );
		if ( m_weight <= 0.0f )
			return t;
		for ( int i = 0; i < 4; ++i )
		{
			const Vector to = Unit( Add( m_aimAt, muzzle( t ), -1.0f ) );
			const Vector want = Unit( Vector{ natural.x + ( to.x - natural.x ) * m_weight,
											  natural.y + ( to.y - natural.y ) * m_weight,
											  natural.z + ( to.z - natural.z ) * m_weight } );
			t = Turn3::Between( shot( t ), want ) * t;
		}
		return t;
	}

	// The crosshair goes here, whatever the character's own line meets first.
	bool Crosshair( Vector& at ) const
	{
		at = m_target;
		return m_active && m_haveTarget && m_weight > 0.98f;
	}
	const Vector& AimAt() const { return m_aimAt; }
	float TurnDegrees() const { return m_angle; }

private:
	static Vector Add( const Vector& a, const Vector& b, float k )
	{
		return Vector{ a.x + b.x * k, a.y + b.y * k, a.z + b.z * k };
	}
	static Vector Unit( const Vector& v )
	{
		const float l = sqrtf( v.x * v.x + v.y * v.y + v.z * v.z );
		return l > 0.0001f ? Vector{ v.x / l, v.y / l, v.z / l } : Vector{ 1, 0, 0 };
	}
	static float Clamp01( float v ) { return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v; }
	static float Follow( float dt, float time ) { return 1.0f - expf( -( dt > 0.0f ? dt : 0.0f ) / time ); }
	void Toward( float& v, float to, float dt )
	{
		v = ( !m_active || dt < 0.0f || to < v ) ? to : v + ( to - v ) * Follow( dt, 0.5f );
	}

	ThirdPersonSettings m_settings;
	bool m_active = false, m_animated = false, m_board = false;
	float m_scale = 1.0f, m_room = -1.0f;
	Vector m_pivot = { 0, 0, 0 }, m_toward = { 1, 0, 0 };
	bool m_onPerson = false, m_onPersonHelp = false;
	unsigned int m_people = 0, m_helped = 0;
	Vector m_offset = { 0, 0, 0 };
	float m_side = 1.0f, m_share = 1.0f;
	bool m_haveTarget = false;
	Vector m_target = { 0, 0, 0 }, m_aimAt = { 0, 0, 0 };
	float m_dist = 0.0f, m_weight = 0.0f, m_angle = 0.0f;
};

} // namespace sinvr
