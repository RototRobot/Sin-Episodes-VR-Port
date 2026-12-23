#pragma once

// ---- IMMERSIVE GRENADES: A BELT, A GRAB, A THROW ------------------------------
//
// The grenades you are carrying hang in a row on the belt, up to five, so the
// belt IS the ammo count. Reach one with the OFF hand and squeeze its grip: the
// grenade is in that hand (drawn by us -- the game has no off-hand grenade).
// Swing and let go: the game's own grenade throw is pressed for a moment, and
// the game throws.
//
// The game throws along the player's AIM, at its own fixed speed. So the throw
// is steered by setting the aim from the release until the game has thrown:
// mostly where the head looks, turned part of the way towards the hand's swing
// -- more of the hand's pitch (a lob goes up, a flat throw goes flat) than its
// yaw (a sideways flick should not throw sideways). Speed can not be changed.
//
// Positions are in the body frame (ToBodyFrame): forward, lateral (+ right)
// and up from the level eye, at the body's yaw.

#include <windows.h>
#include <math.h>
#include "zone_box.h"
#include "../vr/vr_backend.h"
#include "../../common/log.h"

namespace sinvr {

struct GrenadeBeltSettings
{
	bool enabled = true;          // manual_grenades: 1 immersive (belt), 0 button
	int maxShown = 5;             // grenades on the belt at most
	float forward = 4.0f;         // grenade_belt_forward: the row's middle
	float side = 8.0f;            // grenade_belt_side: towards the OFF-hand side
	float up = -22.0f;            // grenade_belt_up: below the eyes
	float rotation = 40.0f;       // grenade_belt_rotation: which way the row faces,
								  // degrees from straight ahead towards the off side
	float spacing = 3.6f;         // between grenades along the row
	float curve = 12.0f;          // grenade_belt_curve: degrees each grenade turns
								  // from the next, bending the row round the waist
								  // (0 = a straight row)
	float scale = 0.63f;          // model size (the hand pose's frag_grenade scale)
	float grabRadius = 7.0f;      // grenade_grab_radius
	float handYaw = 0.25f;        // grenade_hand_aim: hand's share of the left/right
	float handPitch = 0.5f;       // grenade_hand_pitch: hand's share of up/down
	float maxYawTurn = 40.0f;     // the hand turns the throw at most this far
	float minSpeed = 60.0f;       // hand speed (u/s) where the hand starts to count
	float fullSpeed = 220.0f;     // ... and counts fully
	float tossSpeed = 70.0f;      // grenade_toss_speed: a release slower than this
								  // (hand u/s) puts the grenade back on the belt
	float pressSeconds = 0.35f;   // grenade_press_seconds: +grenade held this long
	float aimHoldSeconds = 1.2f;  // the aim is held this long after that
};

class GrenadeBelt
{
public:
	static constexpr int kMax = 5;

	GrenadeBeltSettings& Settings() { return m_settings; }
	const GrenadeBeltSettings& Settings() const { return m_settings; }
	void SetSettings( const GrenadeBeltSettings& s ) { m_settings = s; }

	// Distance from the drawn OFF palm to the nearest drawn grenade (world
	// units), measured where they are drawn.
	void SetSeenDistance( float d )
	{
		m_seenDist = d;
		m_seenMs = NowMs();
	}

	// Body-frame position of belt slot i (lateral + right). The slots are fixed
	// along the row, so the grenades left do not shuffle as one is taken.
	void SlotLocal( int i, bool leftHanded, float& fwd, float& lat, float& up ) const
	{
		const float off = leftHanded ? 1.0f : -1.0f;  // + right; the off hand's side
		const float r = m_settings.rotation * 0.01745329252f;
		// Along the row: perpendicular to the way it faces.
		const float tf = -sinf( r ), tl = cosf( r );
		const float idx = i - ( kMax - 1 ) * 0.5f;
		float along = idx * m_settings.spacing, back = 0.0f;
		// Curved: the slots sit on an arc whose centre is behind the row (on
		// the body side), so the ends bend back round the waist.
		const float a = idx * m_settings.curve * 0.01745329252f;
		if ( m_settings.curve > 0.01f )
		{
			const float R = m_settings.spacing / ( m_settings.curve * 0.01745329252f );
			along = R * sinf( a );
			back = R * ( 1.0f - cosf( a ) );
		}
		fwd = m_settings.forward + tf * along - cosf( r ) * back;
		lat = ( m_settings.side + tl * along - sinf( r ) * back ) * off;
		up = m_settings.up;
	}
	// Which way the grenades face, as a yaw offset (degrees, Source: + left)
	// from the body's forward.
	float SlotYaw( bool leftHanded, int i = ( kMax - 1 ) / 2 ) const
	{
		// Each grenade faces out from the arc: turned by its place along it.
		const float y = m_settings.rotation +
						( i - ( kMax - 1 ) * 0.5f ) * m_settings.curve;
		return leftHanded ? -y : y;
	}

	// How many to draw: the carried count, less the one in the hand until the
	// game's count drops.
	int Shown() const
	{
		int n = m_count < 0 ? 0 : m_count;
		if ( m_state != kIdle && m_count == m_countAtGrab )
			--n;
		if ( n > m_settings.maxShown )
			n = m_settings.maxShown;
		if ( n > kMax )
			n = kMax;
		return n < 0 ? 0 : n;
	}

	// `count` is the game's grenade ammo (-1 unknown). `allowed` is false in a
	// menu, a cutscene, mid-reload, or with the foregrip held.
	void Update( IVRBackend& vr, int count, bool allowed )
	{
		m_count = count;
		const LONGLONG now = NowMs();
		const ControllerPose& hand = vr.OffHand();
		const HmdPose& head = vr.Hmd();
		const bool lh = vr.IsLeftHanded();
		m_lhSeen = lh;
		const int offHand = lh ? kHandRight : kHandLeft;

		// The hand's recent velocities, for the release: a throw is released
		// just after the hand's fastest moment, not at it.
		if ( hand.valid )
		{
			m_vel[m_velHead] = hand.velocity;
			m_velMs[m_velHead] = now;
			m_velHead = ( m_velHead + 1 ) % kVel;
		}

		m_atBelt = false;
		float nearest = 1e9f;
		if ( m_settings.enabled && hand.valid && head.valid && m_state == kIdle )
		{
			float f, l, u;
			ToBodyFrame( hand.position, head.position, head.angles.y, f, l, u );
			m_handLocal[0] = f;
			m_handLocal[1] = l;
			m_handLocal[2] = u;
			const int shown = Shown();
			for ( int i = 0; i < shown; ++i )
			{
				float sf, sl, su;
				SlotLocal( i, lh, sf, sl, su );
				const float d2 = ( f - sf ) * ( f - sf ) + ( l - sl ) * ( l - sl ) +
								 ( u - su ) * ( u - su );
				if ( d2 < nearest )
					nearest = d2;
			}
			nearest = sqrtf( nearest );
			// The drawn hand to the drawn grenades, when the body is shown and
			// it was measured just now: that is what the player reaches with.
			if ( shown > 0 && now - m_seenMs < 200 && m_seenDist < nearest )
				nearest = m_seenDist;
			m_atBelt = shown > 0 && nearest < m_settings.grabRadius;
			if ( nearest < m_closest )
				m_closest = nearest;
			if ( m_atBelt && !m_wasAtBelt )
				vr.Vibrate( offHand, 0.01f, 160.0f, 0.15f );
		}
		m_wasAtBelt = m_atBelt;

		const VRInputState& in = vr.Input();
		// Our own edge on the held state: the backend's one-frame "pressed" flag
		// can be cleared by a poll that runs before this does.
		const bool gripPressed = in.offHandGrip && !m_gripWas;
		m_gripWas = in.offHandGrip;
		if ( gripPressed && m_settings.enabled )
		{
			++m_gripPresses;
			m_lastPressDist = nearest;
			m_lastPressHand[0] = m_handLocal[0];
			m_lastPressHand[1] = m_handLocal[1];
			m_lastPressHand[2] = m_handLocal[2];
			m_lastPressAllowed = allowed;
		}

		switch ( m_state )
		{
			case kIdle:
				if ( m_atBelt && allowed && gripPressed )
				{
					m_state = kInHand;
					m_countAtGrab = m_count;
					++m_grabs;
					vr.Vibrate( offHand, 0.04f, 120.0f, 0.5f );
				}
				break;
			case kInHand:
				if ( !m_settings.enabled )
					m_state = kIdle;
				else if ( !in.offHandGrip )
				{
					// A toss throws; letting go without one puts it back.
					if ( Release( vr, now ) )
						m_state = kThrowing;
					else
					{
						m_state = kIdle;
						++m_putBack;
						vr.Vibrate( offHand, 0.02f, 200.0f, 0.2f );
					}
				}
				break;
			case kThrowing:
			{
				const LONGLONG t = now - m_releaseMs;
				if ( t > (LONGLONG)( ( m_settings.pressSeconds + m_settings.aimHoldSeconds ) *
									 1000.0f ) )
				{
					if ( m_count == m_countAtGrab )
					{
						++m_refused;
						Log( "grenades: the game did not throw (count still %d)", m_count );
					}
					m_state = kIdle;
				}
				break;
			}
		}
	}

	// The off hand is on a belt grenade: its grip press is a grab, not +use.
	bool AtBelt() const { return m_atBelt; }
	// A grenade is in the off hand (drawn there).
	bool InHand() const { return m_state == kInHand; }
	// Anything in progress: the off grip belongs to the grenade.
	bool Busy() const { return m_state != kIdle; }
	// +grenade held: the moment after the release.
	bool Pressing() const
	{
		return m_state == kThrowing &&
			   NowMs() - m_releaseMs < (LONGLONG)( m_settings.pressSeconds * 1000.0f );
	}
	// The throw's aim, room space, from the release until the game has thrown.
	bool ThrowAim( QAngle& roomAngles ) const
	{
		if ( m_state != kThrowing )
			return false;
		roomAngles = m_throwAngles;
		return true;
	}

	void Reset()
	{
		m_state = kIdle;
		m_atBelt = m_wasAtBelt = false;
	}

	void LogState() const
	{
		Log( "grenades: %u put back (released slower than %.0f u/s)", m_putBack,
			 m_settings.tossSpeed );
		Log( "grenades: %s | carried %d, on the belt %d | %u grab(s), %u throw(s), %u not thrown "
			 "by the game, last hand speed %.0f u/s, hand share %.2f, turned the throw %.1f deg "
			 "yaw / %.1f deg pitch",
			 m_settings.enabled ? "immersive (belt, off hand)" : "button (gun grip hold)", m_count,
			 Shown(), m_grabs, m_throws, m_refused, m_lastSpeed, m_lastShare, m_lastYawTurn,
			 m_lastPitchTurn );
		float f0, l0, u0;
		SlotLocal( 0, m_lhSeen, f0, l0, u0 );
		Log( "grenades: %u off-grip press(es) seen; last one %.1f u from the nearest grenade "
			 "(grab within %.1f)%s, hand at fwd %.1f right %.1f up %.1f; first grenade at fwd %.1f "
			 "right %.1f up %.1f; closest the hand came %.1f u",
			 m_gripPresses, m_lastPressDist > 1e8f ? -1.0f : m_lastPressDist, m_settings.grabRadius,
			 m_lastPressAllowed ? "" : " [not allowed then]", m_lastPressHand[0], m_lastPressHand[1],
			 m_lastPressHand[2], f0, l0, u0, m_closest > 1e8f ? -1.0f : m_closest );
	}

private:
	enum State { kIdle, kInHand, kThrowing };
	static constexpr int kVel = 16;

	static LONGLONG NowMs()
	{
		static LARGE_INTEGER f = {};
		if ( !f.QuadPart )
			QueryPerformanceFrequency( &f );
		LARGE_INTEGER c;
		QueryPerformanceCounter( &c );
		return c.QuadPart * 1000 / f.QuadPart;
	}

	static float Norm180( float a )
	{
		while ( a > 180.0f )
			a -= 360.0f;
		while ( a < -180.0f )
			a += 360.0f;
		return a;
	}

	bool Release( IVRBackend& vr, LONGLONG now )
	{
		const HmdPose& head = vr.Hmd();
		const float headPitch = head.angles.x;
		const float headYaw = head.angles.y;

		// The fastest velocity of the last 150 ms.
		Vector v = { 0.0f, 0.0f, 0.0f };
		float best = 0.0f;
		for ( int i = 0; i < kVel; ++i )
		{
			if ( now - m_velMs[i] > 150 )
				continue;
			const Vector& s = m_vel[i];
			const float sp = s.x * s.x + s.y * s.y + s.z * s.z;
			if ( sp > best )
			{
				best = sp;
				v = s;
			}
		}
		const float speed = sqrtf( best );
		m_lastSpeed = speed;
		if ( speed < m_settings.tossSpeed )
			return false;
		m_releaseMs = now;
		++m_throws;
		float share = ( speed - m_settings.minSpeed ) /
					  ( m_settings.fullSpeed - m_settings.minSpeed );
		share = share < 0.0f ? 0.0f : ( share > 1.0f ? 1.0f : share );

		float pitch = headPitch, yaw = headYaw;
		m_lastYawTurn = m_lastPitchTurn = 0.0f;
		if ( share > 0.0f && speed > 1.0f )
		{
			const float flat = sqrtf( v.x * v.x + v.y * v.y );
			const float handPitch = -atan2f( v.z, flat ) * 57.29578f;  // Source: + is down
			const float handYaw = atan2f( v.y, v.x ) * 57.29578f;
			float dy = Norm180( handYaw - headYaw );
			// A hand moving backwards (a wind-up released late) says nothing
			// about where the throw should go.
			if ( fabsf( dy ) < 100.0f )
			{
				dy *= m_settings.handYaw * share;
				if ( dy > m_settings.maxYawTurn )
					dy = m_settings.maxYawTurn;
				if ( dy < -m_settings.maxYawTurn )
					dy = -m_settings.maxYawTurn;
				yaw = headYaw + dy;
				m_lastYawTurn = dy;
				const float dp = ( handPitch - headPitch ) * m_settings.handPitch * share;
				pitch = headPitch + dp;
				m_lastPitchTurn = dp;
			}
		}
		if ( pitch > 85.0f )
			pitch = 85.0f;
		if ( pitch < -85.0f )
			pitch = -85.0f;
		m_throwAngles = { pitch, Norm180( yaw ), 0.0f };
		m_lastSpeed = speed;
		m_lastShare = share;
		vr.Vibrate( vr.IsLeftHanded() ? kHandRight : kHandLeft, 0.05f, 90.0f, 0.6f );
		return true;
	}

	GrenadeBeltSettings m_settings;
	State m_state = kIdle;
	int m_count = -1, m_countAtGrab = -1;
	bool m_atBelt = false, m_wasAtBelt = false;
	LONGLONG m_releaseMs = 0;
	QAngle m_throwAngles = { 0.0f, 0.0f, 0.0f };
	Vector m_vel[kVel] = {};
	LONGLONG m_velMs[kVel] = {};
	int m_velHead = 0;
	unsigned int m_grabs = 0, m_throws = 0, m_refused = 0, m_gripPresses = 0, m_putBack = 0;
	float m_lastSpeed = 0.0f, m_lastShare = 0.0f, m_lastYawTurn = 0.0f, m_lastPitchTurn = 0.0f;
	float m_handLocal[3] = {}, m_lastPressHand[3] = {};
	float m_lastPressDist = 1e9f, m_closest = 1e9f;
	bool m_lastPressAllowed = true;
	bool m_lhSeen = false;
	bool m_gripWas = false;
	float m_seenDist = 1e9f;
	LONGLONG m_seenMs = 0;
};

} // namespace sinvr
