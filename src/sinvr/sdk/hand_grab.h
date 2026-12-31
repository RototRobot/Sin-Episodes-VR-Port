// Picking things up with the off hand: point, grip, pull back, and it is in the hand.
//
// ---- WHY THE GAME'S OWN CARRY FELT WRONG -------------------------------------
//
// It is measured from the EYE. A carried object sits on the aim at
// max( player_grab_distance = 60, nearest it can get ) units from the eye, about
// two feet past an outstretched hand. Bring it nearer and it touches the player's
// own physics body: the first contact pushes it back out to 60, the second drops
// it. That is the "minimum distance".
//
// ---- WHAT THIS DOES INSTEAD ----------------------------------------------------
//
//   aim      every tick, the things near the hand's ray that the game itself says
//            can be carried. The best one is the target, and glows.
//   grip     on a target the hand is touching: taken. On one further off: held on
//            to, and pulling the hand or flicking the wrist back throws it to the
//            player, in an arch as if yanked on a line. It flies whether or not the
//            grip is held; a grip on it near the hand catches it.
//   carry    the game still does the carrying (its sounds, forces, collisions and
//            weapon lowering); each physics step it is given the hand's position
//            and turn in place of the eye's. The object is owned by the player
//            while held: the game never collides a thing with its owner.
//   let go   the game drops it, and it leaves with the hand's speed.
//
// Only what the game carries: an object whose Use reaches PickupObject, that
// passes CanPickupObject. Doors, buttons and health stations never do.
//
// Every address is read out of code that is checked first (Bind), from this
// game's server.dll, 2026-12-29. On a mismatch this stays off and the game
// carries as it always did.
#pragma once

#include <windows.h>
#include <math.h>
#include <string.h>
#include "source_interfaces.h"
#include "../../common/log.h"

namespace sinvr {

struct GrabSettings
{
	bool enabled = true;       // grab_in_hand
	bool pull = true;          // grab_pull: far things need the pull; 0 = the grip alone
	bool hold = true;          // grab_hold: letting go of the grip lets go of the thing
	float reach = 160.0f;      // grab_reach, units
	float aimHelp = 10.0f;     // grab_aim_help, degrees off the hand's ray
	float glow = 0.5f;         // grab_glow, 0..1
};

inline Vector GrabAdd( const Vector& a, const Vector& b, float s = 1.0f )
{
	return Vector{ a.x + b.x * s, a.y + b.y * s, a.z + b.z * s };
}
inline float GrabDot( const Vector& a, const Vector& b ) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline float GrabLen( const Vector& a ) { return sqrtf( GrabDot( a, a ) ); }
inline Vector GrabNorm( const Vector& a )
{
	const float l = GrabLen( a );
	return l > 1e-5f ? Vector{ a.x / l, a.y / l, a.z / l } : Vector{ 1.0f, 0.0f, 0.0f };
}
inline Vector GrabOrigin( const Matrix3x4& m ) { return Vector{ m.m[0][3], m.m[1][3], m.m[2][3] }; }
inline Vector GrabRotate( const Matrix3x4& m, const Vector& v )
{
	return Vector{ m.m[0][0] * v.x + m.m[0][1] * v.y + m.m[0][2] * v.z,
				   m.m[1][0] * v.x + m.m[1][1] * v.y + m.m[1][2] * v.z,
				   m.m[2][0] * v.x + m.m[2][1] * v.y + m.m[2][2] * v.z };
}
inline Vector GrabUnrotate( const Matrix3x4& m, const Vector& v )
{
	return Vector{ m.m[0][0] * v.x + m.m[1][0] * v.y + m.m[2][0] * v.z,
				   m.m[0][1] * v.x + m.m[1][1] * v.y + m.m[2][1] * v.z,
				   m.m[0][2] * v.x + m.m[1][2] * v.y + m.m[2][2] * v.z };
}
inline Matrix3x4 GrabMul( const Matrix3x4& a, const Matrix3x4& b )
{
	Matrix3x4 o;
	for ( int r = 0; r < 3; ++r )
		for ( int c = 0; c < 4; ++c )
			o.m[r][c] = a.m[r][0] * b.m[0][c] + a.m[r][1] * b.m[1][c] + a.m[r][2] * b.m[2][c] +
						( c == 3 ? a.m[r][3] : 0.0f );
	return o;
}
inline Matrix3x4 GrabInverse( const Matrix3x4& a )      // rigid only
{
	Matrix3x4 o;
	const Vector t = GrabUnrotate( a, GrabOrigin( a ) );
	for ( int r = 0; r < 3; ++r )
		for ( int c = 0; c < 3; ++c )
			o.m[r][c] = a.m[c][r];
	o.m[0][3] = -t.x;
	o.m[1][3] = -t.y;
	o.m[2][3] = -t.z;
	return o;
}
inline Matrix3x4 GrabMatrix( const QAngle& a, const Vector& o )      // AngleMatrix
{
	const float d = 0.01745329252f;
	const float sy = sinf( a.y * d ), cy = cosf( a.y * d ), sp = sinf( a.x * d ), cp = cosf( a.x * d ),
				sr = sinf( a.z * d ), cr = cosf( a.z * d );
	Matrix3x4 m = { { { cp * cy, sr * sp * cy - cr * sy, cr * sp * cy + sr * sy, o.x },
					  { cp * sy, sr * sp * sy + cr * cy, cr * sp * sy - sr * cy, o.y },
					  { -sp, sr * cp, cr * cp, o.z } } };
	return m;
}
inline QAngle GrabAngles( const Matrix3x4& m )      // MatrixAngles
{
	const float d = 57.2957795f, xy = sqrtf( m.m[0][0] * m.m[0][0] + m.m[1][0] * m.m[1][0] );
	QAngle a;
	a.x = atan2f( -m.m[2][0], xy ) * d;
	if ( xy > 0.001f )
	{
		a.y = atan2f( m.m[1][0], m.m[0][0] ) * d;
		a.z = atan2f( m.m[2][1], m.m[2][2] ) * d;
	}
	else
	{
		a.y = atan2f( -m.m[0][1], m.m[1][1] ) * d;
		a.z = 0.0f;
	}
	return a;
}

// This frame's off hand, in the world.
struct GrabHand
{
	Matrix3x4 frame = {};      // the palm: turns with the controller
	Vector dir = { 1, 0, 0 };  // where it points
	Vector palmOut = { 0, 0, 1 };      // out of the palm
	Vector head = { 0, 0, 0 };
	Vector velocity = { 0, 0, 0 };     // of the controller, without the player's walking
};

class HandGrab
{
public:
	static constexpr float kTouch = 7.0f;      // palm to surface: in reach of the hand itself

	void SetSettings( const GrabSettings& s ) { m_settings = s; }
	const GrabSettings& Settings() const { return m_settings; }
	bool On() const { return m_bound && m_settings.enabled; }
	bool Live() const { return On() && m_haveHand && (DWORD)( GetTickCount() - m_handMs ) < 250; }

	// ---- once a frame -----------------------------------------------------------
	void SetHand( const GrabHand& h )
	{
		m_hand = h;
		m_handMs = GetTickCount();
		m_haveHand = true;
		m_vel[m_velHead] = h.velocity;
		m_velMs[m_velHead] = m_handMs;
		m_dirs[m_velHead] = h.dir;
		m_backs[m_velHead] = h.palmOut;
		m_velHead = ( m_velHead + 1 ) % kVel;
	}
	void ClearHand() { m_haveHand = false; }

	// How far the wrist has just turned back (up, or towards the back of the hand):
	// the sine of the angle, over the last fifth of a second of this squeeze.
	float Flick( DWORD now ) const
	{
		float most = 0.0f;
		for ( int i = 0; i < kVel; ++i )
		{
			if ( !m_velMs[i] || (DWORD)( now - m_velMs[i] ) > 200 || (int)( m_velMs[i] - m_pressMs ) < 0 )
				continue;
			const Vector turn = GrabAdd( m_hand.dir, m_dirs[i], -1.0f );
			const float back = -GrabDot( turn, m_backs[i] );
			most = turn.z > most ? turn.z : most;
			most = back > most ? back : most;
		}
		return most;
	}

	// Which candidate can really be seen. `clear` is true when nothing solid lies
	// between the two points, or only within `slack` of the second.
	void ChooseTarget( bool ( *clear )( const Vector& from, const Vector& to, float slack ) )
	{
		const DWORD now = GetTickCount();
		int best = -1;
		if ( Live() && !m_carry && !m_fly && (DWORD)( now - m_scanMs ) < 250 )
			for ( int i = 0; i < m_count && best < 0; ++i )
			{
				const Candidate& c = m_cand[i];
				// Pointing at something to be used: that is what the grip is for.
				if ( !c.touch && ActivationLive( now ) && m_useOff < c.off + 3.0f )
					continue;
				if ( c.touch || !clear || clear( GrabOrigin( m_hand.frame ), c.point, 3.0f ) ||
					 clear( m_hand.head, c.point, 3.0f ) )
					best = i;
			}
		m_target = best >= 0 ? m_cand[best].handle : 0;
		m_targetIndex = best >= 0 ? m_cand[best].index : -1;
		m_targetTouch = best >= 0 && m_cand[best].touch;
		m_targetPoint = best >= 0 ? m_cand[best].point : Vector{ 0, 0, 0 };
	}

	// The grip, before the game sees it. True while this squeeze is the grab's.
	// `free`: no magazine, foregrip or grenade wants it.
	bool Frame( bool held, bool free, float dt )
	{
		const DWORD now = GetTickCount();
		const bool pressed = held && !m_was, released = !held && m_was;
		m_was = held;
		m_click = false;
		if ( !On() )
		{
			m_own = false;
			m_latch = 0;
			return false;
		}
		if ( pressed )
		{
			m_pressMs = now;
			if ( m_carry )
			{
				m_own = true;
				m_wantDrop = true;
			}
			else if ( m_fly && free && Live() )
			{
				m_own = true;      // to catch it with
				m_regrip = now;
				m_regripped = true;
			}
			else if ( free && m_target && Live() )
			{
				m_own = true;
				m_latch = m_target;
				m_latchIndex = m_targetIndex;
				m_latchRel = GrabAdd( GrabOrigin( m_hand.frame ), m_hand.head, -1.0f );
				m_latchAway = GrabNorm( GrabAdd( GrabOrigin( m_hand.frame ), m_targetPoint, -1.0f ) );
				if ( m_targetTouch || !m_settings.pull )
					m_wantGrab = m_latch;
				if ( !m_targetTouch && !m_settings.pull )
					m_latch = 0;
				m_pulse = 1;
			}
		}
		else if ( held && m_own && m_latch && !m_wantGrab && !m_carry && !m_fly && Live() )
		{
			// The hand back towards the player, or a flick of the wrist.
			const Vector rel = GrabAdd( GrabOrigin( m_hand.frame ), m_hand.head, -1.0f );
			const float back = GrabDot( GrabAdd( rel, m_latchRel, -1.0f ), m_latchAway );
			const float speed = GrabDot( m_hand.velocity, m_latchAway );
			if ( back > 5.0f || ( back > 1.5f && speed > 45.0f ) || ( Flick( now ) > 0.3f && back > -3.0f ) )
			{
				m_wantGrab = m_latch;
				m_latch = 0;      // one pull, one flight
			}
		}
		if ( released )
		{
			if ( m_carry || m_wantGrab )
			{
				if ( m_settings.hold && m_own && !m_sticky )
					m_wantDrop = true;
			}
			else if ( m_own && m_latch && (DWORD)( now - m_pressMs ) < 350 && ActivationLive( now ) )
				m_click = true;      // a click, with something to use: hand it on
			m_latch = 0;
			m_own = false;
		}

		// Drawn in the hand once it has arrived, and where it really is when
		// something holds it back.
		const float want = ( m_carry && m_flight >= m_flightTime && m_following && Live() ) ? 1.0f : 0.0f;
		const float step = dt > 0.0f && dt < 0.2f ? dt / 0.12f : 0.1f;
		m_weight += Clamp( want - m_weight, -step, step );
		return m_own;
	}
	bool TakeClick() { const bool c = m_click; m_click = false; return c; }
	int TakePulse() { const int p = m_pulse; m_pulse = 0; return p; }   // 1 held on to, 2 in the hand
	bool Carrying() const { return m_carry != 0; }

	// ---- drawing ------------------------------------------------------------------
	float GlowFor( int entIndex ) const
	{
		if ( entIndex <= 0 || m_carry || m_fly || m_settings.glow <= 0.0f || !Live() )
			return 0.0f;
		const bool latched = m_latch && entIndex == m_latchIndex;
		if ( !latched && ( m_latch || entIndex != m_targetIndex ) )
			return 0.0f;
		return m_settings.glow * ( latched ? 0.95f : 0.7f );      // of the sweep (render/grab_glow.h)
	}
	bool Latched( int entIndex ) const { return m_latch && entIndex == m_latchIndex; }
	bool Moves( int entIndex ) const
	{
		return entIndex > 0 && entIndex == m_seenIndex &&
			   ( ( m_carry && m_weight > 0.001f ) || (DWORD)( GetTickCount() - m_endMs ) < kFadeMs );
	}
	// Where the carried thing is drawn. The game's copy of it follows about a tenth
	// of a second behind, which is nothing two feet away and a lot in the hand.
	Matrix3x4 DrawnAt( const Vector& origin, const QAngle& angles )
	{
		Matrix3x4 c = GrabMatrix( angles, origin );
		if ( !m_carry )
		{
			const float f = m_endWeight * ( 1.0f - (float)( GetTickCount() - m_endMs ) / kFadeMs );
			for ( int r = 0; r < 3; ++r )
				c.m[r][3] += ( &m_offset.x )[r] * ( f > 0.0f ? f : 0.0f );
			return c;
		}
		const Matrix3x4 d = GrabMul( m_hand.frame, m_rel );
		Matrix3x4 o = d;
		if ( m_weight < 0.999f )
		{
			Vector f, l;
			float* fp = &f.x;
			float* lp = &l.x;
			for ( int r = 0; r < 3; ++r )
			{
				fp[r] = c.m[r][0] + ( d.m[r][0] - c.m[r][0] ) * m_weight;
				lp[r] = c.m[r][1] + ( d.m[r][1] - c.m[r][1] ) * m_weight;
				o.m[r][3] = c.m[r][3] + ( d.m[r][3] - c.m[r][3] ) * m_weight;
			}
			f = GrabNorm( f );
			l = GrabNorm( GrabAdd( l, f, -GrabDot( l, f ) ) );
			const Vector u = { f.y * l.z - f.z * l.y, f.z * l.x - f.x * l.z, f.x * l.y - f.y * l.x };
			for ( int r = 0; r < 3; ++r )
			{
				o.m[r][0] = fp[r];
				o.m[r][1] = lp[r];
				o.m[r][2] = ( &u.x )[r];
			}
		}
		m_offset = Vector{ d.m[0][3] - c.m[0][3], d.m[1][3] - c.m[1][3], d.m[2][3] - c.m[2][3] };
		return o;
	}

	// ---- the server's side ----------------------------------------------------------
	// `vt`: the player's vtable, before anything of ours is in it.
	bool Bind( void** vt )
	{
		const unsigned char* pick = (const unsigned char*)vt[0x508 / 4];
		const unsigned char* use = (const unsigned char*)vt[0x4F4 / 4];
		const unsigned char* find = (const unsigned char*)vt[0x4FC / 4];
		const unsigned char* drop = (const unsigned char*)vt[0x50C / 4];
		const char* const kLazy = "\x56\x8B\xF1\x8B\x86\xB8\x00\x00\x00\xC1\xE8\x0B\xA8\x01";
		const unsigned char* attach = nullptr;
		if ( !Same( pick, "\x83\xEC\x08\xA1", 4 ) || !Same( pick + 8, "\x8B\x15", 2 ) ||
			 !Same( use, "\x83\xEC\x10\x53\x56\x8B\xF1\x8B\x86\x08\x15\x00\x00", 13 ) ||
			 !Same( use + 0x24, "\x8B\x15", 2 ) ||
			 !Same( drop, "\x56\x8B\xB1\x08\x15\x00\x00\x8B\x86\xB0\x03\x00\x00", 13 ) ||
			 !Call( pick + 0x29, "\x81\xEC\x84\x00\x00\x00\x55\x8B\xAC\x24", 10, m_canPickup ) ||
			 !Call( pick + 0x37, "\xF6\x81\x90\x03\x00\x00\x01", 7, m_isHeld ) ||
			 !Call( pick + 0x94, "\x83\xEC\x74\x56\x57\x8B\xBC\x24\x80\x00\x00\x00", 12, attach ) ||
			 !Call( use + 0x17A, "\x83\xEC\x14\x53\x56\x57\x8B\xF9\x8B\x87\x9C\x09\x00\x00", 14, m_usePress ) ||
			 !Call( find + 0x2D1, "\x83\xEC\x14\x56\x8B\xF1\x8B\x4C\x24\x24", 10, m_sphere ) ||
			 !Call( attach + 0x231, kLazy, 14, m_toWorld ) )
		{
			LogWarn( "hand grab: this server.dll's carry code is not the one this was written for -- OFF, "
					 "the game carries things its own way" );
			return false;
		}
		m_sizeLimit = *(void***)( pick + 4 );
		m_massLimit = *(void***)( pick + 10 );
		m_entities = *(unsigned char***)( use + 0x26 );
		m_drop = (DropFn)drop;
		m_bound = true;
		Log( "hand grab: ready" );
		return true;
	}

	// Every server tick, with the player and the game's carrying hand.
	void ServerTick( void* player, unsigned char* hand )
	{
		if ( !m_bound )
			return;
		const DWORD now = GetTickCount();
		const unsigned held = *At<unsigned>( hand, kHeld );
		void* thing = m_carry ? Entity( m_carry ) : nullptr;
		if ( m_carry && ( held != m_carry || !thing ) )
			EndCarry();
		GiveBack( player );

		if ( m_wantGrab )
		{
			void* e = !m_carry && m_settings.enabled ? Entity( m_wantGrab ) : nullptr;
			m_wantGrab = 0;
			if ( e && Grabbable( player, e ) )
			{
				if ( GapTo( e ) <= kTouch + 3.0f )
					Grab( player, hand, e );
				else
					Launch( player, e );
			}
			return;      // a release that came with it waits for the next tick
		}
		if ( m_fly )
			Fly( player, hand );
		if ( m_carry )
		{
			// The hand is gone (a car, a pad, third person), or the thing is stuck
			// behind something the hand went through.
			if ( !Live() || !m_settings.enabled || m_stuck > 0.6f )
				m_wantDrop = true;
			if ( m_wantDrop )
				Drop( player );
		}
		m_wantDrop = false;
		if ( !m_carry && !m_fly && Live() && (DWORD)( now - m_scanMs ) >= 45 )
			Scan( player, now );
	}

	// What the game's Use found along the hand's ray.
	void NoteUse( void* player, void* ent, const Vector& pos )
	{
		if ( !Live() || !ent || Grabbable( player, ent ) )
			return;
		const Vector to = GrabAdd( pos, GrabOrigin( m_hand.frame ), -1.0f );
		const float d = GrabLen( to );
		m_useOff = d < 8.0f ? 0.0f
							: acosf( Clamp( GrabDot( to, m_hand.dir ) / d, -1.0f, 1.0f ) ) * 57.2957795f;
		m_useMs = GetTickCount() | 1;
	}

	// The game has just taken something. True if it is carried in the hand.
	bool PickedUp( void* player, unsigned char* hand, void* ent )
	{
		if ( !Live() || *At<unsigned>( hand, kHeld ) != Handle( ent ) || !Handle( ent ) )
			return false;
		const Matrix3x4 e = *m_toWorld( ent );
		const unsigned char* box = (const unsigned char*)ent + kCollision;
		const Vector mins = *(const Vector*)( box + 8 ), maxs = *(const Vector*)( box + 0x14 );
		const Vector palm = GrabOrigin( m_hand.frame );
		const Vector near_ = Nearest( e, mins, maxs, palm );
		const float gap = GrabLen( GrabAdd( near_, palm, -1.0f ) );

		// The point of it that ends up in the palm: where it was touched, or for a
		// thing pulled from afar the side that meets the palm. Something large goes
		// in front of the hand rather than beside it.
		Vector local;
		if ( gap <= kTouch + 2.0f )
			local = GrabUnrotate( e, GrabAdd( near_, GrabOrigin( e ), -1.0f ) );
		else
		{
			Vector out = m_hand.palmOut;
			const float r = Exit( e, mins, maxs, out, local );
			const float ahead = Clamp( ( r - 5.0f ) / 8.0f, 0.0f, 1.0f );
			if ( ahead > 0.0f )
			{
				out = GrabNorm( GrabAdd( GrabAdd( Vector{ 0, 0, 0 }, out, 1.0f - ahead ), m_hand.dir, ahead ) );
				Exit( e, mins, maxs, out, local );
			}
		}
		m_rel = GrabMul( GrabInverse( m_hand.frame ), e );
		const Vector t = GrabRotate( m_rel, local );
		m_rel.m[0][3] = -t.x;
		m_rel.m[1][3] = -t.y;
		m_rel.m[2][3] = -t.z;

		m_carry = Handle( ent );
		m_carryIndex = m_seenIndex = (int)( m_carry & 0xFFF );
		m_sticky = !m_ours;
		m_from = GrabOrigin( e );
		m_flight = 0.0f;
		m_flightTime = Clamp( gap / 500.0f, 0.06f, 0.35f );
		m_caught = false;
		m_following = true;
		m_stuck = 0.0f;
		m_weight = 0.0f;
		m_haveLast = false;
		// The hand is aimed at the object's origin, not at a point of it.
		*At<Vector>( hand, kGrabPoint ) = Vector{ 0, 0, 0 };
		Own( player, ent );
		++m_grabs;
		return true;
	}

	bool Holds( unsigned char* hand ) const
	{
		return m_carry && Live() && *At<unsigned>( hand, kHeld ) == m_carry;
	}

	// One physics step: `sim` runs the game's own, with the hand where we want it.
	template <class F> int Step( void* player, unsigned char* hand, float dt, F sim )
	{
		void* ent = Entity( m_carry );
		if ( !ent )
			return sim();
		m_flight += dt;
		Matrix3x4 d = GrabMul( m_hand.frame, m_rel );
		if ( m_flight < m_flightTime )
		{
			float s = m_flight / m_flightTime;
			s = s * s * ( 3.0f - 2.0f * s );
			const Vector to = GrabOrigin( d );
			for ( int r = 0; r < 3; ++r )
				d.m[r][3] = ( &m_from.x )[r] + ( ( &to.x )[r] - ( &m_from.x )[r] ) * s;
		}
		else if ( !m_caught )
		{
			m_caught = true;
			m_pulse = 2;
		}

		// How far behind it is, allowing for the game's 0.05 s of following.
		const Vector to = GrabOrigin( d );
		const float off = GrabLen( GrabAdd( GrabOrigin( *m_toWorld( ent ) ), to, -1.0f ) );
		const float speed = m_haveLast && dt > 0.0f ? GrabLen( GrabAdd( to, m_last, -1.0f ) ) / dt : 0.0f;
		m_last = to;
		m_haveLast = true;
		const float slack = ( speed < 1000.0f ? speed : 1000.0f ) * 0.08f;
		m_following = off < ( m_following ? 14.0f : 8.0f ) + slack;
		m_stuck = m_caught && off > 40.0f + slack ? m_stuck + dt : 0.0f;

		// The game puts it at eye + aim * distance, with the aim's pitch limited:
		// so the eye is lent, 64 units behind the place on a level line.
		constexpr float kBehind = 64.0f;
		Vector& eye = *At<Vector>( player, kEye );
		QAngle& aim = *At<QAngle>( player, kAim );
		const Vector eyeWas = eye;
		const QAngle aimWas = aim;
		eye = Vector{ to.x - kBehind, to.y, to.z };
		aim = QAngle{ 0, 0, 0 };
		*At<float>( hand, kDistance ) = *At<float>( hand, kDistanceTo ) = kBehind;
		*At<unsigned char>( hand, kTooClose ) = 0;
		*At<QAngle>( hand, kTurn ) = GrabAngles( GrabMul( GrabInverse( *m_toWorld( player ) ), d ) );
		const unsigned char lostWas = *At<unsigned char>( hand, kLost );
		const int r = sim();
		eye = eyeWas;
		aim = aimWas;
		*At<unsigned char>( hand, kTooClose ) = 0;
		// Knocked out of the hand only when it is really held back: pulled off a
		// shelf or brushed along a wall it stays.
		if ( r && !lostWas && *At<unsigned char>( hand, kLost ) && off < 40.0f + slack )
		{
			*At<unsigned char>( hand, kLost ) = 0;
			++m_kept;
		}
		++m_steps;
		return r;
	}

	void LogState() const
	{
		Log( "hand grab: %s | %u pulled, %u caught (%u by a new grip), %u knocked off course | %u grab(s), %u refused, %u thrown, %u step(s) in the hand, %u knock(s) "
			 "ignored | last look: %d thing(s) in reach, target %d",
			 !m_settings.enabled ? "off (grab_in_hand = 0)" : m_bound ? "on" : "not bound",
			 m_launches, m_catches, m_recatches, m_deflected, m_grabs, m_refusals, m_throws, m_steps, m_kept, m_count, m_targetIndex );
	}

	// For the tests.
	static Vector Nearest( const Matrix3x4& e, const Vector& mins, const Vector& maxs, const Vector& p )
	{
		Vector l = GrabUnrotate( e, GrabAdd( p, GrabOrigin( e ), -1.0f ) );
		l.x = Clamp( l.x, mins.x, maxs.x );
		l.y = Clamp( l.y, mins.y, maxs.y );
		l.z = Clamp( l.z, mins.z, maxs.z );
		return GrabAdd( GrabOrigin( e ), GrabRotate( e, l ) );
	}
	const Matrix3x4& Relative() const { return m_rel; }

private:
	enum
	{
		kEye = 0x1354,
		kAim = 0x1360,
		kUsing = 0x99C,          // the player's m_hUseEntity
		kUsePressed = 0x1374,
		kGround = 0x238,         // m_hGroundEntity
		kPhysics = 0x218,        // an entity's IPhysicsObject
		kOwner = 0x20C,          // m_hOwnerEntity
		kClassname = 0x0C,
		kCollision = 0xFC,
		kLastDropped = 0x398,    // from here on, the carrying hand's
		kDistance = 0x3A0,
		kDistanceTo = 0x3A4,
		kTooClose = 0x3A8,
		kHeld = 0x3B0,
		kGrabPoint = 0x3B8,
		kTurn = 0x3C4,
		kLost = 0x3D0,
		kVel = 16,
		kMaxCand = 8,
		kMaxOwned = 6,
		kMaxUse = 64,
	};
	static constexpr DWORD kFadeMs = 180;

	using CanPickupFn = bool( __cdecl* )( void*, float, float );
	using IsHeldFn = bool( __fastcall* )( void*, void* );
	using UsePressFn = void( __fastcall* )( void*, void*, void*, Vector* );
	using SphereFn = void*( __fastcall* )( void*, void*, const Vector*, float, int );
	using ToWorldFn = const Matrix3x4*( __fastcall* )( void*, void* );
	using DropFn = void( __fastcall* )( void*, void*, void* );

	struct Candidate
	{
		unsigned handle;
		int index;
		bool touch;
		float score, off;
		Vector point;
	};
	struct Owned
	{
		unsigned handle, before;
	};

	template <class T> static T* At( void* p, int off )
	{
		return reinterpret_cast<T*>( reinterpret_cast<unsigned char*>( p ) + off );
	}
	template <class T> static const T* At( const void* p, int off )
	{
		return reinterpret_cast<const T*>( reinterpret_cast<const unsigned char*>( p ) + off );
	}
	static float Clamp( float v, float lo, float hi ) { return v < lo ? lo : v > hi ? hi : v; }
	static bool Same( const void* p, const char* bytes, int n )
	{
		return p && !IsBadReadPtr( p, n ) && memcmp( p, bytes, n ) == 0;
	}
	// The target of the call at `at`, if it starts with `bytes`.
	template <class T> static bool Call( const unsigned char* at, const char* bytes, int n, T& out )
	{
		if ( IsBadReadPtr( at, 5 ) || *at != 0xE8 )
			return false;
		const unsigned char* to = at + 5 + *(const int*)( at + 1 );
		if ( !Same( to, bytes, n ) )
			return false;
		out = (T)to;
		return true;
	}
	template <class T, class... A> static T Virtual( void* obj, int byteSlot, A... a )
	{
		return ( ( T( __fastcall* )( void*, void*, A... ) )( *(void***)obj )[byteSlot / 4] )( obj, nullptr, a... );
	}

	// The matrix function takes only `this`.
	struct ToWorld
	{
		ToWorldFn fn = nullptr;
		const Matrix3x4* operator()( void* e ) const { return fn( e, nullptr ); }
		ToWorld& operator=( ToWorldFn f ) { fn = f; return *this; }
	};
	static bool Call( const unsigned char* at, const char* bytes, int n, ToWorld& out )
	{
		return Call( at, bytes, n, out.fn );
	}

	static unsigned Handle( void* ent ) { return *Virtual<const unsigned*>( ent, 0x08 ); }
	void* Entity( unsigned handle ) const
	{
		if ( !handle || handle == 0xFFFFFFFFu || !m_entities || !*m_entities )
			return nullptr;
		unsigned char* e = *m_entities + ( ( handle & 0xFFF ) << 4 ) + 4;
		return *At<unsigned>( e, 4 ) == handle >> 12 ? *At<void*>( e, 0 ) : nullptr;
	}
	bool ActivationLive( DWORD now ) const { return m_useMs && (int)( now - m_useMs ) < 120; }

	// Does this Use end in PickupObject (call [reg+508h])? Remembered per function.
	bool UsePicksUp( void* fn )
	{
		for ( int i = 0; i < m_useCount; ++i )
			if ( m_useFn[i] == fn )
				return m_usePicks[i];
		bool yes = false;
		const unsigned char* p = (const unsigned char*)fn;
		if ( !IsBadReadPtr( p, 0x100 ) )
			for ( int i = 0; i < 0xF8 && !yes && !( p[i] == 0xCC && p[i + 1] == 0xCC ); ++i )
				yes = p[i] == 0xFF && p[i + 1] >= 0x90 && p[i + 1] <= 0x97 &&
					  *(const unsigned*)( p + i + 2 ) == 0x508;
		if ( m_useCount < kMaxUse )
		{
			m_useFn[m_useCount] = fn;
			m_usePicks[m_useCount++] = yes;
		}
		return yes;
	}

	bool Grabbable( void* player, void* ent )
	{
		if ( !ent || ent == player || !*At<void*>( ent, kPhysics ) )
			return false;
		void** vt = *(void***)ent;
		if ( !UsePicksUp( vt[0x15C / 4] ) || !Same( vt[3], "\x8D\x81\xFC\x00\x00\x00\xC3", 7 ) ||
			 *At<unsigned>( player, kGround ) == Handle( ent ) ||
			 !Virtual<bool>( player, 0x500, ent, 0 ) )
			return false;
		// One solid body: a corpse is many.
		void* list[32];
		if ( Virtual<int>( ent, 0x244, (void**)list, 32 ) != 1 || m_isHeld( ent, nullptr ) )
			return false;
		return m_canPickup( ent, *At<float>( *m_massLimit, 0x28 ), *At<float>( *m_sizeLimit, 0x28 ) );
	}

	void Scan( void* player, DWORD now )
	{
		m_scanMs = now;
		m_count = 0;
		const Vector palm = GrabOrigin( m_hand.frame );
		const float reach = Clamp( m_settings.reach, 20.0f, 400.0f );
		const Vector mid = GrabAdd( palm, m_hand.dir, reach * 0.5f );
		int found[2 + 512 + 8];      // CEntitySphereQuery: at, count, up to 512 entities
		found[0] = found[1] = 0;
		m_sphere( found, nullptr, &mid, reach * 0.5f + 24.0f, 0 );
		const int n = found[1] < 512 ? found[1] : 512;
		for ( int i = 0; i < n; ++i )
		{
			void* e = (void*)found[2 + i];
			if ( !e || !*At<void*>( e, kPhysics ) || !UsePicksUp( ( *(void***)e )[0x15C / 4] ) )
				continue;
			Candidate c;
			if ( !Rate( e, palm, reach, c ) || !Grabbable( player, e ) )
				continue;
			c.handle = Handle( e );
			c.index = (int)( c.handle & 0xFFF );
			if ( c.handle == m_target )
				c.score -= 0.3f;      // two side by side: the glow does not flicker between them
			int at = m_count < kMaxCand ? m_count : kMaxCand;
			while ( at > 0 && m_cand[at - 1].score > c.score )
				--at;
			if ( at >= kMaxCand )
				continue;
			if ( m_count < kMaxCand )
				++m_count;
			for ( int k = m_count - 1; k > at; --k )
				m_cand[k] = m_cand[k - 1];
			m_cand[at] = c;
		}
	}

	// How well the hand points at it: false if it does not.
	bool Rate( void* e, const Vector& palm, float reach, Candidate& c ) const
	{
		const Matrix3x4 m = *m_toWorld( e );
		const unsigned char* box = (const unsigned char*)e + kCollision;
		const Vector mins = *(const Vector*)( box + 8 ), maxs = *(const Vector*)( box + 0x14 );
		c.point = Nearest( m, mins, maxs, palm );
		const float gap = GrabLen( GrabAdd( c.point, palm, -1.0f ) );
		c.touch = gap <= kTouch;
		c.off = 0.0f;
		c.score = -1.0f + gap / kTouch * 0.5f;
		if ( c.touch )
			return true;
		// The closest the ray comes to the box: two rounds of projecting settle it.
		const Vector mid = { ( mins.x + maxs.x ) * 0.5f, ( mins.y + maxs.y ) * 0.5f, ( mins.z + maxs.z ) * 0.5f };
		Vector p = GrabAdd( GrabOrigin( m ), GrabRotate( m, mid ) );
		float t = 0.0f, side = 0.0f;
		for ( int i = 0; i < 4; ++i )
		{
			t = GrabDot( GrabAdd( p, palm, -1.0f ), m_hand.dir );
			if ( t <= 0.0f )
				return false;
			const Vector q = GrabAdd( palm, m_hand.dir, t );
			p = Nearest( m, mins, maxs, q );
			side = GrabLen( GrabAdd( p, q, -1.0f ) );
		}
		c.off = atan2f( side, t ) * 57.2957795f;
		c.point = p;
		const float cone = Clamp( m_settings.aimHelp, 1.0f, 30.0f );
		// Near the hand an angle is very little: a hand's width always counts.
		if ( gap > reach || ( c.off > cone && side > 4.0f ) )
			return false;
		c.score = c.off / cone + 0.35f * gap / reach;
		return true;
	}

	// The surface point of the box that faces against `out`, slightly inside; how
	// far it is from the middle.
	static float Exit( const Matrix3x4& e, const Vector& mins, const Vector& maxs, const Vector& out,
					   Vector& local )
	{
		const Vector d = GrabUnrotate( e, out );
		float t = 1e9f;
		for ( int k = 0; k < 3; ++k )
		{
			const float half = ( ( &maxs.x )[k] - ( &mins.x )[k] ) * 0.5f, s = fabsf( ( &d.x )[k] );
			if ( s > 1e-3f && half / s < t )
				t = half / s;
		}
		for ( int k = 0; k < 3; ++k )
			( &local.x )[k] = ( ( &maxs.x )[k] + ( &mins.x )[k] ) * 0.5f - ( &d.x )[k] * t * 0.9f;
		return t;
	}

	float GapTo( void* ent ) const
	{
		const unsigned char* box = (const unsigned char*)ent + kCollision;
		const Vector palm = GrabOrigin( m_hand.frame );
		return GrabLen( GrabAdd( Nearest( *m_toWorld( ent ), *(const Vector*)( box + 8 ),
										  *(const Vector*)( box + 0x14 ), palm ), palm, -1.0f ) );
	}
	static Vector Middle( const Matrix3x4& m, void* ent )
	{
		const unsigned char* box = (const unsigned char*)ent + kCollision;
		const Vector a = *(const Vector*)( box + 8 ), b = *(const Vector*)( box + 0x14 );
		return GrabAdd( GrabOrigin( m ), GrabRotate( m, Vector{ ( a.x + b.x ) * 0.5f, ( a.y + b.y ) * 0.5f,
																 ( a.z + b.z ) * 0.5f } ) );
	}
	static double Seconds()
	{
		static LARGE_INTEGER f = {};
		LARGE_INTEGER c;
		if ( !f.QuadPart )
			QueryPerformanceFrequency( &f );
		QueryPerformanceCounter( &c );
		return (double)c.QuadPart / (double)f.QuadPart;
	}

	// ---- thrown to the hand ------------------------------------------------------
	// Real flight, under the game's gravity: that is what makes the arch.
	void Launch( void* player, void* ent )
	{
		const float d = GrabLen( GrabAdd( Middle( *m_toWorld( ent ), ent ), GrabOrigin( m_hand.frame ), -1.0f ) );
		m_fly = Handle( ent );
		m_flyFor = Clamp( 0.55f + d / 450.0f, 0.6f, 0.9f );
		m_flyFrom = m_flyLast = Seconds();
		m_nearAt = -1.0;
		m_regripped = false;
		m_hold = 1.0f;
		m_pulse = 1;
		Own( player, ent );      // it may pass through the player
		void* phys = *At<void*>( ent, kPhysics );
		Virtual<void>( phys, 0x08 );      // Wake
		Steer( ent, phys, m_flyFor, 1e9f );
		++m_launches;
	}
	// Towards the speed that arrives at the hand in `left` seconds.
	void Steer( void* ent, void* phys, float left, float most )
	{
		constexpr float kGravity = 600.0f;
		const Vector to = GrabAdd( GrabOrigin( m_hand.frame ), Middle( *m_toWorld( ent ), ent ), -1.0f );
		const Vector want = { to.x / left, to.y / left, to.z / left + 0.5f * kGravity * left };
		Vector lin, ang;
		Virtual<void>( phys, 0xAC, &lin, &ang );
		const Vector by = GrabAdd( want, lin, -1.0f );
		const float l = GrabLen( by );
		lin = GrabAdd( lin, by, l > most ? most / l : 1.0f );
		if ( most > 1e8f )
			ang = Vector{ 0.0f, 0.0f, 0.0f };
		Virtual<void>( phys, 0xA8, (const Vector*)&lin, (const Vector*)&ang );
		m_flySpeed = lin;
	}
	// Whatever changed its speed since the last look, other than its own fall, was
	// something in the way. Each knock loosens the pull by how hard it was; brushing past
	// a thing costs a little, meeting one squarely all of it.
	void Knocked( void* ent, void* phys, float gone )
	{
		Vector lin, ang;
		Virtual<void>( phys, 0xAC, &lin, &ang );
		Vector by = GrabAdd( lin, m_flySpeed, -1.0f );
		m_flySpeed = lin;
		by.z = by.z < -25.0f ? by.z + 25.0f : by.z < 0.0f ? 0.0f : by.z;      // the fall
		const float hard = GrabLen( by ) - 30.0f;
		// The first moment is it coming loose from what it lay on.
		if ( hard <= 0.0f || gone < 0.1f || m_hold <= 0.0f )
			return;
		m_hold -= hard / 240.0f;
		const Vector to = GrabAdd( GrabOrigin( m_hand.frame ), Middle( *m_toWorld( ent ), ent ), -1.0f );
		const float d = GrabLen( to ), v = GrabLen( lin );
		if ( m_hold < 0.3f || ( d > 20.0f && GrabDot( to, lin ) < 0.2f * d * v ) )
		{
			m_hold = 0.0f;      // on its own from here, wherever that takes it
			++m_deflected;
			return;
		}
		// Still coming, by a new way: no hurrying to make up for it.
		m_flyFor = gone + Clamp( d / Clamp( v, 220.0f, 450.0f ), 0.15f, 0.8f );
	}
	void Fly( void* player, unsigned char* hand )
	{
		void* ent = Entity( m_fly );
		void* phys = ent ? *At<void*>( ent, kPhysics ) : nullptr;
		const double now = Seconds();
		const float gone = (float)( now - m_flyFrom );
		if ( !phys || !Live() || !m_settings.enabled || gone > m_flyFor + 0.6f )
		{
			m_fly = 0;
			m_scanMs = 0;
			return;
		}
		Knocked( ent, phys, gone );
		// Caught: the grip is held as it arrives, or taken just as it is there. The
		// player sees it about a tenth of a second late, so that counts back a little.
		const bool grip = m_was && m_own;
		const float gap = GapTo( ent );
		if ( gap < 16.0f )
			m_nearAt = now;
		const bool late = m_regripped && (DWORD)( GetTickCount() - m_regrip ) < 100 && m_nearAt >= 0.0 &&
						  now - m_nearAt < 0.22 && gap < 60.0f;
		if ( grip && ( gap < ( m_regripped ? 16.0f : 11.0f ) || late ) )
		{
			if ( Grabbable( player, ent ) )
			{
				const bool again = m_regripped;
				Grab( player, hand, ent );
				if ( m_carry )
				{
					++m_catches;
					m_recatches += again;
				}
			}
			m_fly = 0;
			return;
		}
		// Kept on course to a hand that is held out for it; let go, it carries on the
		// way it was going, helped only a little.
		const float dt = Clamp( (float)( now - m_flyLast ), 0.0f, 0.05f );
		m_flyLast = now;
		// Knocked aside, the pull is only a lean, and in the end none at all.
		const float pull = m_hold >= 1.0f ? ( grip ? 4000.0f : 1000.0f ) : ( grip ? 1500.0f : 500.0f ) * m_hold;
		const float rest = m_flyFor - gone;
		if ( rest < -0.2f && m_hold > 0.0f )
		{
			m_hold = 0.0f;      // long due and not here: it is held up by something
			++m_deflected;
		}
		if ( m_hold > 0.0f && ( rest > 0.05f || grip ) )
			Steer( ent, phys, rest > 0.06f ? rest : 0.06f, pull * dt );
	}

	void Grab( void* player, unsigned char* hand, void* ent )
	{
		*At<unsigned>( player, kUsing ) = 0xFFFFFFFFu;      // else the press only ends that use
		*At<void*>( hand, kLastDropped ) = nullptr;         // and no half second before taking it again
		const unsigned char* box = (const unsigned char*)ent + kCollision;
		Vector at = Nearest( *m_toWorld( ent ), *(const Vector*)( box + 8 ), *(const Vector*)( box + 0x14 ),
							 GrabOrigin( m_hand.frame ) );
		m_ours = true;
		m_usePress( player, nullptr, ent, &at );
		m_ours = false;
		*At<unsigned>( player, kUsing ) = 0xFFFFFFFFu;
		*At<unsigned>( player, kUsePressed ) = 0xFFFFFFFFu;
		if ( !m_carry )
			++m_refusals;
	}

	void Drop( void* player )
	{
		void* ent = Entity( m_carry );
		m_drop( player, nullptr, nullptr );
		*At<unsigned>( player, kUsing ) = 0xFFFFFFFFu;
		void* phys = ent ? *At<void*>( ent, kPhysics ) : nullptr;
		if ( phys && Live() )
		{
			// The game leaves it with the player's own speed; add the hand's: the
			// fastest of the last moment, as fingers open late.
			const DWORD now = GetTickCount();
			Vector v = m_hand.velocity;
			float best = GrabLen( v );
			for ( int i = 0; i < kVel; ++i )
				if ( m_velMs[i] && (DWORD)( now - m_velMs[i] ) < 120 && GrabLen( m_vel[i] ) > best )
				{
					v = m_vel[i];
					best = GrabLen( v );
				}
			const float gain = best > 60.0f ? 1.3f : 1.0f;
			Vector lin, ang;
			Virtual<void>( phys, 0xAC, &lin, &ang );
			lin = GrabAdd( lin, v, best * gain > 900.0f ? 900.0f / best : gain );
			Virtual<void>( phys, 0xA8, (const Vector*)&lin, (const Vector*)&ang );
			if ( best > 60.0f )
				++m_throws;
		}
		EndCarry();
	}

	void EndCarry()
	{
		m_endMs = GetTickCount();
		m_endWeight = m_weight;
		m_carry = 0;
		m_carryIndex = -1;
		m_sticky = false;
		m_weight = 0.0f;
		m_wantDrop = false;
		m_scanMs = 0;
		m_count = 0;
	}

	// ---- owned by the player while held ------------------------------------------
	static bool SetOwner( void* ent, void* owner )
	{
		void* fn = ( *(void***)ent )[0x50 / 4];
		if ( !Same( fn, "\x56\x8B\xF1\x8B\x86\x0C\x02\x00\x00\x83\xF8\xFF", 12 ) )
			return false;
		Virtual<void>( ent, 0x50, owner );
		return true;
	}
	void Own( void* player, void* ent )
	{
		// An item or a gun is taken by touching the player: leave that alone.
		const char* name = *At<const char*>( ent, kClassname );
		if ( name && ( ( !strncmp( name, "item_", 5 ) && strcmp( name, "item_item_crate" ) ) ||
					   !strncmp( name, "weapon_", 7 ) ) )
			return;
		const unsigned h = Handle( ent );
		for ( int i = 0; i < m_ownedCount; ++i )
			if ( m_owned[i].handle == h )
				return;      // dropped a moment ago and still ours
		if ( m_ownedCount >= kMaxOwned )
			return;
		const unsigned before = *At<unsigned>( ent, kOwner );
		if ( SetOwner( ent, player ) )
			m_owned[m_ownedCount++] = Owned{ h, before == Handle( player ) ? 0xFFFFFFFFu : before };
	}
	// Solid to the player again, once it is no longer inside them.
	void GiveBack( void* player )
	{
		for ( int i = m_ownedCount - 1; i >= 0; --i )
		{
			if ( m_owned[i].handle == m_carry || m_owned[i].handle == m_fly )
				continue;
			void* e = Entity( m_owned[i].handle );
			if ( e )
			{
				const Vector feet = GrabOrigin( *m_toWorld( player ) );
				const unsigned char* box = (const unsigned char*)e + kCollision;
				const Vector mins = *(const Vector*)( box + 8 ), maxs = *(const Vector*)( box + 0x14 );
				bool inside = false;
				for ( int k = 0; k <= 6 && !inside; ++k )
				{
					const Vector at = { feet.x, feet.y, feet.z + 12.0f * k };
					const Vector p = Nearest( *m_toWorld( e ), mins, maxs, at );
					inside = fabsf( p.x - at.x ) < 18.0f && fabsf( p.y - at.y ) < 18.0f && fabsf( p.z - at.z ) < 8.0f;
				}
				if ( inside )
					continue;
				SetOwner( e, Entity( m_owned[i].before ) );
			}
			m_owned[i] = m_owned[--m_ownedCount];
		}
	}

	GrabSettings m_settings;
	bool m_bound = false;
	CanPickupFn m_canPickup = nullptr;
	IsHeldFn m_isHeld = nullptr;
	UsePressFn m_usePress = nullptr;
	SphereFn m_sphere = nullptr;
	ToWorld m_toWorld;
	DropFn m_drop = nullptr;
	void** m_massLimit = nullptr;
	void** m_sizeLimit = nullptr;
	unsigned char** m_entities = nullptr;
	void* m_useFn[kMaxUse] = {};
	bool m_usePicks[kMaxUse] = {};
	int m_useCount = 0;

	GrabHand m_hand;
	bool m_haveHand = false;
	DWORD m_handMs = 0;
	Vector m_vel[kVel] = {};
	DWORD m_velMs[kVel] = {};
	int m_velHead = 0;
	Vector m_dirs[kVel] = {}, m_backs[kVel] = {};

	Candidate m_cand[kMaxCand] = {};
	int m_count = 0;
	DWORD m_scanMs = 0;
	unsigned m_target = 0;
	int m_targetIndex = -1;
	bool m_targetTouch = false;
	Vector m_targetPoint = { 0, 0, 0 };
	float m_useOff = 0.0f;
	DWORD m_useMs = 0;

	bool m_was = false, m_own = false, m_click = false;
	DWORD m_pressMs = 0;
	unsigned m_latch = 0;
	int m_latchIndex = -1;
	Vector m_latchRel = { 0, 0, 0 }, m_latchAway = { 0, 0, 0 };
	unsigned m_wantGrab = 0;
	bool m_wantDrop = false, m_ours = false;
	int m_pulse = 0;

	unsigned m_fly = 0;      // on its way to the hand
	float m_flyFor = 0.0f;
	float m_hold = 1.0f;     // what is left of the pull on it: 0, it goes its own way
	Vector m_flySpeed = { 0, 0, 0 };
	unsigned m_deflected = 0;
	double m_flyFrom = 0.0, m_flyLast = 0.0, m_nearAt = -1.0;
	DWORD m_regrip = 0;
	bool m_regripped = false;
	unsigned m_launches = 0, m_catches = 0, m_recatches = 0;

	unsigned m_carry = 0;
	int m_carryIndex = -1, m_seenIndex = -1;
	bool m_sticky = false, m_caught = false, m_following = false, m_haveLast = false;
	Matrix3x4 m_rel = {};
	Vector m_from = { 0, 0, 0 }, m_last = { 0, 0, 0 }, m_offset = { 0, 0, 0 };
	float m_flight = 0.0f, m_flightTime = 0.1f, m_stuck = 0.0f, m_weight = 0.0f, m_endWeight = 0.0f;
	DWORD m_endMs = 0;
	Owned m_owned[kMaxOwned] = {};
	int m_ownedCount = 0;
	unsigned m_grabs = 0, m_refusals = 0, m_throws = 0, m_steps = 0, m_kept = 0;
};

inline HandGrab& Grab()
{
	static HandGrab g;
	return g;
}

} // namespace sinvr
