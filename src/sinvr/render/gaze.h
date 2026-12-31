#pragma once
// Where an animated character looks (third person and board): the eyes first, the head
// only for what the eyes cannot reach, and neither in a hurry. It follows the crosshair;
// when that has been behind its back for a while it looks round at the player, the way
// one watches somebody casually: it lags, lets small movements go, and glances away.
//
// Angles in degrees, + left and + down, from the way the body faces.

#include <math.h>

namespace sinvr
{

class Gaze
{
public:
	static constexpr float kWait = 2.0f;         // seconds the crosshair is behind before it looks at you
	static constexpr float kEyeYaw = 27.0f, kEyePitch = 16.0f;   // the eyes' own reach
	static constexpr float kHeadYaw = 70.0f, kHeadPitch = 38.0f; // and the neck's

	void Reset() { *this = Gaze(); }
	bool AtPlayer() const { return m_atPlayer; }
	float HeadYaw() const { return m_head[0]; }
	float HeadPitch() const { return m_head[1]; }
	float EyeYaw() const { return m_head[0] + m_eye[0]; }
	float EyePitch() const { return m_head[1] + m_eye[1]; }

	// `face`: the body's way, world. The two targets are world yaw and pitch from the
	// eyes. `aiming` 0..1: the gun is up, and the head stays behind the sights.
	void Update( float face, float aimYaw, float aimPitch, float playerYaw, float playerPitch, float aiming, float dt )
	{
		dt = dt < 0.0f ? 0.0f : dt > 0.1f ? 0.1f : dt;
		const float off = fabsf( Wrap( aimYaw - face ) );
		const bool behind = off > ( m_behind ? 95.0f : 115.0f );
		m_for = behind == m_behind ? m_for + dt : 0.0f;
		m_behind = behind;
		if ( behind && !m_atPlayer && m_for >= kWait )
		{
			m_atPlayer = true;
			m_seen[0] = playerYaw;
			m_seen[1] = playerPitch;
			m_follow = false;
			m_noticed = 0.0f;
			m_glanceIn = 3.5f + 4.0f * Random();
			m_glanceFor = 0.0f;
		}
		else if ( !behind && m_atPlayer && ( m_for >= 0.35f || aiming > 0.5f ) )
			m_atPlayer = false;

		m_away[0] = m_away[1] = 0.0f;
		float want[2] = { 0.0f, 0.0f };          // the crosshair behind, not yet at you: ahead
		if ( m_atPlayer )
			Watch( face, playerYaw, playerPitch, dt, want );
		else if ( !behind )
		{
			want[0] = Wrap( aimYaw - face );
			want[1] = aimPitch;
		}
		// Right round behind is out of reach: ahead again, not hard over a shoulder.
		const float round = fabsf( want[0] );
		const float near1 = round > 130.0f ? ( round < 160.0f ? ( 160.0f - round ) / 30.0f : 0.0f ) : 1.0f;
		want[0] *= near1;
		want[1] *= near1;

		// The head goes only as far as leaves the eyes an easy angle, and stays there
		// until they would have to strain again.
		const float reach[2] = { kEyeYaw, kEyePitch }, neck[2] = { kHeadYaw, kHeadPitch };
		const bool calm = m_atPlayer || behind;
		const float slow = calm ? 0.6f : 0.20f - 0.12f * aiming;
		for ( int i = 0; i < 2; ++i )
		{
			const float slack = reach[i] * ( 0.75f - 0.6f * aiming ), rest = slack * 0.6f;
			const float d = want[i] - m_goal[i];
			// ...or have been held well to one side for a while.
			m_strain[i] = fabsf( d ) > slack * 0.7f ? m_strain[i] + dt : 0.0f;
			if ( fabsf( d ) > slack || m_strain[i] > 1.6f )
				m_turning[i] = true;
			if ( m_turning[i] )
			{
				m_goal[i] = Limit( want[i] - ( d > 0.0f ? rest : -rest ), neck[i] );
				if ( fabsf( m_goal[i] - m_head[i] ) < 1.0f )
					m_turning[i] = false;
			}
			// Nothing to look at: the neck comes back to straight.
			if ( behind && !m_atPlayer )
				m_goal[i] = 0.0f;
			// Critically damped, so it starts and stops softly.
			const float w = 2.0f / slow, x = w * dt, e = 1.0f / ( 1.0f + x + 0.48f * x * x + 0.235f * x * x * x );
			const float change = m_head[i] - m_goal[i], t = ( m_speed[i] + w * change ) * dt;
			m_speed[i] = ( m_speed[i] - w * t ) * e;
			m_head[i] = m_goal[i] + ( change + t ) * e;
			const float to = Limit( want[i] + m_away[i] - m_head[i], reach[i] );
			m_eye[i] += ( to - m_eye[i] ) * ( 1.0f - expf( -dt / ( calm ? 0.12f : 0.05f ) ) );
		}
	}

private:
	static float Wrap( float a ) { return a - 360.0f * floorf( ( a + 180.0f ) / 360.0f ); }
	static float Limit( float v, float most ) { return v > most ? most : v < -most ? -most : v; }
	float Random()
	{
		m_random = m_random * 1664525u + 1013904223u;
		return (float)( m_random >> 8 ) / 16777216.0f;
	}
	// You, as somebody at ease sees you: where you were noticed last, until you have
	// been somewhere else for a moment.
	void Watch( float face, float yaw, float pitch, float dt, float want[2] )
	{
		const float dy = Wrap( yaw - m_seen[0] ), dp = pitch - m_seen[1], far1 = sqrtf( dy * dy + dp * dp );
		m_noticed = far1 > 6.0f ? m_noticed + dt : 0.0f;
		if ( m_noticed > 0.45f )
			m_follow = true;
		else if ( far1 < 1.5f )
			m_follow = false;
		if ( m_follow )
		{
			const float k = 1.0f - expf( -dt / 0.45f );
			m_seen[0] = Wrap( m_seen[0] + dy * k );
			m_seen[1] += dp * k;
		}
		if ( m_glanceFor > 0.0f )
			m_glanceFor -= dt;
		else if ( ( m_glanceIn -= dt ) <= 0.0f )
		{
			m_glanceIn = 4.0f + 5.0f * Random();
			m_glanceFor = 0.7f + 0.9f * Random();
			m_glance[0] = ( Random() < 0.5f ? -1.0f : 1.0f ) * ( 9.0f + 8.0f * Random() );
			m_glance[1] = -2.0f + 9.0f * Random();
		}
		// A glance is the eyes' alone.
		for ( int i = 0; i < 2 && m_glanceFor > 0.0f; ++i )
			m_away[i] = m_glance[i];
		want[0] = Wrap( m_seen[0] - face );
		want[1] = m_seen[1];
	}

	bool m_behind = false, m_atPlayer = false, m_follow = false, m_turning[2] = { false, false };
	float m_for = 0.0f, m_noticed = 0.0f, m_glanceIn = 0.0f, m_glanceFor = 0.0f;
	float m_seen[2] = { 0, 0 }, m_glance[2] = { 0, 0 }, m_away[2] = { 0, 0 };
	float m_goal[2] = { 0, 0 }, m_head[2] = { 0, 0 }, m_speed[2] = { 0, 0 }, m_eye[2] = { 0, 0 }, m_strain[2] = { 0, 0 };
	unsigned m_random = 7919u;
};

} // namespace sinvr
