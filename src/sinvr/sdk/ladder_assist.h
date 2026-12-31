// Ladders: getting on, climbing with the stick, and where the rungs are.
//
// The game takes the player onto a ladder by itself only while they push straight
// ahead, with no sideways part at all, AIMING within 15 degrees of it. In VR the
// aim is the gun and the stick follows the head, so that hardly ever happens. Once
// on, anything but aiming down and pushing goes up. So, inside the game's own ladder
// move (CHL2GameMovement::LadderMove, one call a tick):
//
//   * off it, walking INTO a ladder takes it, wherever the gun points;
//   * on it, the stick is up and down, and nothing else;
//   * at an end, the step off goes to one of the map's own places for it.
//
// The mount, the climb and the step off themselves stay the game's.
//
// LadderMap reads the map file for what the game does not tell: which side of the
// line the player climbs along the rungs are, and how far (they are a separate
// model, 17 to 28 units away), and the places to step off to.
#pragma once

#include <windows.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>

#include "source_interfaces.h"
#include "../hooks/vtable_hook.h"
#include "../../common/log.h"

namespace sinvr {

struct LadderInfo
{
	Vector bottom = { 0, 0, 0 }, top = { 0, 0, 0 };
	bool rungs = false;                // the two below are known
	float toX = 1.0f, toY = 0.0f;      // from the line toward the rungs
	float dist = 20.0f;
};

class LadderMap
{
public:
	// `path`: the map file. Reads two parts of it, once a map.
	bool Load( const char* path )
	{
		m_ladders.clear();
		m_steps.clear();
		FILE* f = nullptr;
		if ( fopen_s( &f, path, "rb" ) || !f )
			return false;
		std::vector<char> ents, sprp;
		int head[2] = {}, lumps[64][4] = {};
		bool ok = fread( head, 4, 2, f ) == 2 && head[0] == 0x50534256 && fread( lumps, 16, 64, f ) == 64 &&
				  Read( f, lumps[0][0], lumps[0][1], ents );
		int n = 0;
		if ( ok && !fseek( f, lumps[35][0], SEEK_SET ) && fread( &n, 4, 1, f ) == 1 && n > 0 && n < 64 )
			for ( int i = 0; i < n; ++i )
			{
				int g[4];
				if ( fread( g, 4, 4, f ) != 4 )
					break;
				if ( g[0] == 0x73707270 )      // 'sprp'
				{
					Read( f, g[2], g[3], sprp );
					break;
				}
			}
		fclose( f );
		if ( !ok )
			return false;
		ents.push_back( 0 );
		Entities( ents.data() );
		Props( sprp );
		return true;
	}

	// The ladder this position is on, or null.
	const LadderInfo* At( float x, float y, float z, float within = 12.0f ) const
	{
		const LadderInfo* best = nullptr;
		float bestD = within * within;
		for ( const LadderInfo& l : m_ladders )
		{
			if ( z < l.bottom.z - 48.0f || z > l.top.z + 48.0f )
				continue;
			const float dx = x - l.bottom.x, dy = y - l.bottom.y, d = dx * dx + dy * dy;
			if ( d < bestD )
			{
				bestD = d;
				best = &l;
			}
		}
		return best;
	}
	const std::vector<LadderInfo>& All() const { return m_ladders; }
	const std::vector<Vector>& Steps() const { return m_steps; }
	int WithRungs() const
	{
		int n = 0;
		for ( const LadderInfo& l : m_ladders )
			n += l.rungs;
		return n;
	}

private:
	static bool Read( FILE* f, int at, int size, std::vector<char>& out )
	{
		if ( at <= 0 || size <= 0 || size > 64 * 1024 * 1024 || fseek( f, at, SEEK_SET ) )
			return false;
		out.resize( (size_t)size );
		return fread( out.data(), 1, (size_t)size, f ) == (size_t)size;
	}
	static bool Value( const char* ent, const char* end, const char* key, char* out, size_t n )
	{
		char want[48];
		_snprintf_s( want, sizeof( want ), _TRUNCATE, "\"%s\" \"", key );
		const char* p = strstr( ent, want );
		if ( !p || p >= end )
			return false;
		p += strlen( want );
		size_t i = 0;
		while ( p < end && *p != '"' && i + 1 < n )
			out[i++] = *p++;
		out[i] = 0;
		return true;
	}
	void Entities( const char* p )
	{
		while ( ( p = strchr( p, '{' ) ) != nullptr )
		{
			const char* end = strchr( p, '}' );
			if ( !end )
				break;
			char cls[64], v[96];
			if ( Value( p, end, "classname", cls, sizeof( cls ) ) )
			{
				Vector a, b;
				if ( !strcmp( cls, "func_useableladder" ) )
				{
					if ( Value( p, end, "point0", v, sizeof( v ) ) && Vec( v, a ) &&
						 Value( p, end, "point1", v, sizeof( v ) ) && Vec( v, b ) )
					{
						LadderInfo l;
						l.bottom = a.z < b.z ? a : b;
						l.top = a.z < b.z ? b : a;
						m_ladders.push_back( l );
					}
				}
				else if ( !strcmp( cls, "info_ladder_dismount" ) && Value( p, end, "origin", v, sizeof( v ) ) && Vec( v, a ) )
					m_steps.push_back( a );
			}
			p = end;
		}
	}
	static bool Vec( const char* s, Vector& v ) { return sscanf_s( s, "%f %f %f", &v.x, &v.y, &v.z ) == 3; }

	void Props( const std::vector<char>& d )
	{
		size_t at = 0;
		const auto Int = [&]( int& v ) {
			if ( at + 4 > d.size() )
				return false;
			memcpy( &v, &d[at], 4 );
			at += 4;
			return true;
		};
		int names = 0, leaves = 0, count = 0;
		if ( !Int( names ) || names <= 0 || names > 65536 )
			return;
		const size_t nameAt = at;
		at += (size_t)names * 128;
		if ( !Int( leaves ) || leaves < 0 || leaves > 1 << 24 )
			return;
		at += (size_t)leaves * 2;
		if ( !Int( count ) || count <= 0 || at >= d.size() )
			return;
		const size_t size = ( d.size() - at ) / (size_t)count;
		if ( size < 32 )
			return;
		std::vector<float> best( m_ladders.size(), 1e9f );
		for ( int i = 0; i < count; ++i )
		{
			const char* q = &d[at + size * (size_t)i];
			float v[6];
			unsigned short type;
			memcpy( v, q, sizeof( v ) );
			memcpy( &type, q + 24, 2 );
			if ( type >= names || !IsRungs( &d[nameAt + (size_t)type * 128] ) )
				continue;
			for ( size_t k = 0; k < m_ladders.size(); ++k )
			{
				LadderInfo& l = m_ladders[k];
				const float dx = v[0] - l.bottom.x, dy = v[1] - l.bottom.y, dist = sqrtf( dx * dx + dy * dy );
				if ( dist < 8.0f || dist > 35.0f || v[2] < l.bottom.z - 160.0f || v[2] > l.top.z + 160.0f || dist >= best[k] - 0.5f )
					continue;
				best[k] = dist;
				// Square to the model where that is plainly what was meant.
				float a = atan2f( dy, dx ) * 57.29578f;
				const float off = remainderf( a - v[4], 90.0f );
				float along = dist;
				if ( fabsf( off ) < 25.0f )
				{
					a -= off;
					along = dist * cosf( off * 0.01745329f );
				}
				l.rungs = true;
				l.toX = cosf( a * 0.01745329f );
				l.toY = sinf( a * 0.01745329f );
				l.dist = along;
			}
		}
	}
	static bool IsRungs( const char* path )
	{
		char n[128];
		strncpy_s( n, path, _TRUNCATE );
		_strlwr_s( n );
		const char* s = strrchr( n, '/' );
		s = s ? s + 1 : n;
		return strstr( s, "ladder" ) && !strstr( s, "support" ) && !strstr( s, "bracket" ) && !strstr( s, "handle" ) &&
			   !strstr( s, "top" );
	}

	std::vector<LadderInfo> m_ladders;
	std::vector<Vector> m_steps;
};

inline LadderMap& Ladders()
{
	static LadderMap m;
	return m;
}

// ---- the climbing --------------------------------------------------------------

using LadderMoveFn = bool( __fastcall* )( void*, void* );
inline LadderMoveFn g_originalLadderMove = nullptr;
inline bool __fastcall Detour_LadderMove( void* self, void* edx );

class LadderAssist
{
public:
	bool enabled = true;          // ladder_help

	// server.dll as shipped, or nothing is touched.
	bool Hook( void* gameMovement )
	{
		if ( m_tried || !gameMovement )
			return g_originalLadderMove != nullptr;
		m_tried = true;
		m_base = (unsigned char*)GetModuleHandleA( "server.dll" );
		static const unsigned char move[] = { 0x83, 0xEC, 0x50, 0x56, 0x8B, 0xF1, 0x8B, 0x56, 0x08, 0x83, 0xBA, 0x04, 0x02 };
		static const unsigned char find[] = { 0x81, 0xEC, 0xC8, 0x00, 0x00, 0x00, 0xD9, 0x84, 0x24, 0xCC };
		static const unsigned char mount[] = { 0x8B, 0x44, 0x24, 0x04, 0x85, 0xC0, 0x74, 0x1C, 0x8B, 0x51, 0x08, 0x50 };
		if ( !m_base || !Same( kMove, move, sizeof( move ) ) || !Same( kFind, find, sizeof( find ) ) ||
			 !Same( kMount, mount, sizeof( mount ) ) || ( *(unsigned char***)gameMovement )[kSlot] != m_base + kMove )
		{
			m_why = "this server.dll is not the one it was made for";
			Log( "ladders: left to the game -- %s", m_why );
			return false;
		}
		g_originalLadderMove = (LadderMoveFn)m_hook.Install( gameMovement, kSlot, (void*)&Detour_LadderMove );
		m_why = g_originalLadderMove ? "" : "could not be hooked";
		Log( "ladders: %s", g_originalLadderMove ? "walking into one takes it, the stick climbs it" : m_why );
		return g_originalLadderMove != nullptr;
	}

	// The move stick as the hand holds it, once a frame.
	void SetStick( float x, float y, float deadzone )
	{
		m_push = sqrtf( x * x + y * y );
		m_stick = m_push > deadzone;
		m_x = m_stick ? x / m_push : 0.0f;
		m_y = m_stick ? y / m_push : 0.0f;
	}
	void SetSpeed( float share ) { m_speed = share < 0.35f ? 0.35f : share > 1.0f ? 1.0f : share; }
	bool OnLadder() const { return m_on && (DWORD)( GetTickCount() - m_seen ) < 200; }

	bool Move( void* self, void* edx )
	{
		__try
		{
			if ( !enabled )
			{
				const unsigned char* pl = *(unsigned char**)( (unsigned char*)self + 8 );
				m_on = pl && *(const int*)( pl + 0x204 ) == 9;
				m_seen = GetTickCount();
				m_was = false;
				return g_originalLadderMove( self, edx );
			}
			return MoveInner( self, edx );
		}
		__except ( EXCEPTION_EXECUTE_HANDLER )
		{
			enabled = false;
			LogError( "ladders: something was not where it should be -- left to the game from here on" );
			return false;
		}
	}

	void LogState() const
	{
		Log( "ladders: %s%s%s | %u taken, %u left, %u let go at the bottom | this map has %u, rungs known for %d",
			 g_originalLadderMove ? ( enabled ? "helped" : "off" ) : "the game's own way", m_why[0] ? " -- " : "", m_why,
			 m_mounts, m_leaves, m_drops, (unsigned)Ladders().All().size(), Ladders().WithRungs() );
	}

private:
	enum { kSlot = 20, kMove = 0x2D22A0, kFind = 0x2D0770, kMount = 0x2D2270 };
	enum { kJump = 2, kForward = 8, kBack = 0x10, kLeft = 0x200, kRight = 0x400 };

	bool Same( int at, const unsigned char* bytes, size_t n ) const
	{
		__try
		{
			return memcmp( m_base + at, bytes, n ) == 0;
		}
		__except ( EXCEPTION_EXECUTE_HANDLER )
		{
			return false;
		}
	}

	void Wait( DWORD ms )
	{
		m_waitFrom = GetTickCount();
		m_waitMs = ms;
	}

	bool MoveInner( void* self, void* edx )
	{
		unsigned char* gm = (unsigned char*)self;
		unsigned char* mv = *(unsigned char**)( gm + 4 );
		unsigned char* pl = *(unsigned char**)( gm + 8 );
		if ( !mv || !pl )
			return g_originalLadderMove( self, edx );
		const int moveType = *(int*)( pl + 0x204 );
		const bool forced = *( pl + 0x13AC ) != 0;
		const Vector o = *(Vector*)( mv + 0x64 );
		const DWORD now = GetTickCount();
		const bool on = moveType == 9 && *(unsigned*)( pl + 0x13A8 ) != 0xFFFFFFFFu;
		m_seen = now;
		if ( !m_stick || m_x * m_heldX + m_y * m_heldY < 0.5f )      // let go, or turned aside
			m_held = 0;
		if ( forced || moveType == 8 )
		{
			m_on = forced;
			return g_originalLadderMove( self, edx );
		}
		if ( on )
		{
			const LadderInfo* l = Ladders().At( o.x, o.y, o.z );
			if ( !m_was )
			{
				m_was = true;
				// The push that got onto it goes on along it: down from the top, up
				// from anywhere else, whichever way the stick happens to be.
				m_held = !m_stick ? 0 : l && l->top.z - l->bottom.z > 80.0f && o.z > l->top.z - 44.0f ? -1 : 1;
				m_heldX = m_x;
				m_heldY = m_y;
				m_stuck = 0;
				m_z = o.z;
			}
			m_on = true;
			Climb( gm, mv, o, l );
			const bool r = g_originalLadderMove( self, edx );
			if ( m_letGo )
			{
				m_letGo = false;
				*(int*)( mv + 0x24 ) &= ~kJump;
			}
			if ( r && m_stick && m_speed < 0.999f )
				for ( int i = 0; i < 3; ++i )
					( (float*)( mv + 0x40 ) )[i] *= m_speed;
			return r;
		}
		if ( m_was )
		{
			m_was = false;
			++m_leaves;
			Wait( 700 );
		}
		m_on = false;
		if ( (DWORD)( now - m_waitFrom ) >= m_waitMs && Take( self, gm, mv, pl, o ) )
			return true;
		return g_originalLadderMove( self, edx );
	}

	// Where the player is walking to, in the world, level. False: they are not.
	static bool Wish( const unsigned char* gm, const unsigned char* mv, float& wx, float& wy )
	{
		const Vector& f = *(const Vector*)( gm + 0x14 );
		const Vector& r = *(const Vector*)( gm + 0x20 );
		const float fl = sqrtf( f.x * f.x + f.y * f.y ), rl = sqrtf( r.x * r.x + r.y * r.y );
		const float a = *(const float*)( mv + 0x2C ), b = *(const float*)( mv + 0x30 );
		if ( rl < 0.01f )
			return false;
		// Straight up or down has no level part of its own: a quarter turn from right.
		const float fx = fl > 0.05f ? f.x / fl : -r.y / rl, fy = fl > 0.05f ? f.y / fl : r.x / rl;
		wx = fx * a + r.x / rl * b;
		wy = fy * a + r.y / rl * b;
		const float l = sqrtf( wx * wx + wy * wy );
		if ( l < 1.0f )
			return false;
		wx /= l;
		wy /= l;
		return true;
	}

	bool Take( void* self, unsigned char* gm, unsigned char* mv, unsigned char* pl, const Vector& o )
	{
		float wx, wy;
		if ( ( *(int*)( mv + 0x24 ) & kJump ) || !Wish( gm, mv, wx, wy ) )
			return false;
		void* ladder = nullptr;
		Vector at = { 0, 0, 0 };
		( (void( __fastcall* )( void*, void*, float, void**, Vector*, void* ))( m_base + kFind ) )( self, nullptr, 64.0f, &ladder,
																									&at, nullptr );
		if ( !ladder )
			return false;
		const float dx = at.x - o.x, dy = at.y - o.y, dist = sqrtf( dx * dx + dy * dy );
		if ( dist > 40.0f || fabsf( at.z - o.z ) > 40.0f )
			return false;
		const LadderInfo* l = Ladders().At( at.x, at.y, at.z, 4.0f );
		const bool head = l && at.z > l->top.z - 44.0f && l->top.z - l->bottom.z > 80.0f;
		bool into = dist > 3.0f && wx * dx + wy * dy > 0.64f * dist;       // 50 degrees: the game moves in eighths
		if ( l && l->rungs && !head )
		{
			// Into the rungs, in front of them. Along the wall past them is a walk.
			const float side = fabsf( dx * -l->toY + dy * l->toX );
			into = wx * l->toX + wy * l->toY > 0.64f && side < 20.0f;
		}
		else if ( head )
			into = into && dist < 32.0f;
		if ( !into )
			return false;
		( (bool( __fastcall* )( void*, void*, void*, Vector* ))( m_base + kMount ) )( self, nullptr, ladder, &at );
		if ( !*( pl + 0x13AC ) )
		{
			Wait( 500 );      // no room for them there
			return false;
		}
		if ( m_mounts++ < 12 )
			Log( "ladders: taken from %.0f units away%s", dist, head ? ", at the top" : "" );
		return true;
	}

	// The stick as up or down, whatever the gun and the head point at.
	void Climb( unsigned char* gm, unsigned char* mv, const Vector& o, const LadderInfo* l )
	{
		int& buttons = *(int*)( mv + 0x24 );
		float& fwd = *(float*)( mv + 0x2C );
		float& side = *(float*)( mv + 0x30 );
		Vector& f = *(Vector*)( gm + 0x14 );
		float hx = f.x, hy = f.y;
		const float hl = sqrtf( hx * hx + hy * hy );
		hx = hl > 0.05f ? hx / hl : 1.0f;
		hy = hl > 0.05f ? hy / hl : 0.0f;
		if ( buttons & kJump )
		{
			// Off it, not into it.
			float wx = hx, wy = hy;
			Wish( gm, mv, wx, wy );
			if ( l && l->rungs && wx * l->toX + wy * l->toY > 0.3f )
			{
				wx = -l->toX;
				wy = -l->toY;
			}
			f = Vector{ wx * 0.97f, wy * 0.97f, 0.24f };
			fwd = side = 0.0f;
			Wait( 700 );
			return;
		}
		if ( !m_stick )
			return;                       // keys: as the game has it
		const int way = m_held ? m_held : m_y > 0.38f ? 1 : m_y < -0.38f ? -1 : 0;
		buttons &= ~( kForward | kBack | kLeft | kRight );
		side = fwd = 0.0f;
		if ( !way )
		{
			m_stuck = 0;
			return;
		}
		if ( l && l->rungs )
		{
			hx = l->toX;
			hy = l->toY;
		}
		const float moved = fabsf( o.z - m_z );
		m_z = o.z;
		m_stuck = moved < 0.05f ? m_stuck + 1 : 0;
		// The game steps off at either end, as soon as it is looked away from: only at
		// the one being climbed to, or getting on would be getting off again.
		const Vector& end = l && way < 0 ? l->bottom : l ? l->top : o;
		// With no place at the bottom it would take one at the top of a short ladder:
		// there the floor is what stops them (below).
		if ( fabsf( o.z - end.z ) < 16.0f &&
			 ( !l || StepOff( end, fminf( 60.0f, 0.5f * ( l->top.z - l->bottom.z ) ), o, hx, hy ) || way > 0 ) )
			f = Vector{ hx * 0.8f, hy * 0.8f, 0.6f };
		else
			f = Vector{ hx * 0.2f, hy * 0.2f, 0.98f };
		buttons |= way > 0 ? kForward : kBack;
		fwd = way > 0 ? 200.0f : -200.0f;
		// Down against the floor, and the game has nowhere to put them: let go.
		if ( way < 0 && m_stuck > 12 && ( !l || o.z < l->bottom.z + 48.0f ) )
		{
			m_stuck = 0;
			++m_drops;
			// Its jump is the only way off without such a place: straight down, and only
			// as far as the ladder's own move.
			buttons |= kJump;
			m_letGo = true;
			fwd = 0.0f;
			f = Vector{ hx * -0.4f, hy * -0.4f, -0.82f };
			if ( l && l->rungs )
				f = Vector{ l->toX * -0.4f, l->toY * -0.4f, -0.82f };
		}
	}

	// Toward the nearest of the map's places to step off to; the next one along each
	// time the game finds no room at it.
	bool StepOff( const Vector& end, float reach, const Vector& o, float& hx, float& hy ) const
	{
		struct Place { float score, x, y; } p[8];
		int n = 0;
		for ( const Vector& s : Ladders().Steps() )
		{
			const float dx = s.x - o.x, dy = s.y - o.y, d = sqrtf( dx * dx + dy * dy );
			const float ex = s.x - end.x, ey = s.y - end.y;
			if ( n == 8 || d < 1.0f || fabsf( s.z - end.z ) > reach || ex * ex + ey * ey > 100.0f * 100.0f )
				continue;
			int i = n++;
			const Place q = { d - 20.0f * ( dx * hx + dy * hy ) / d, dx / d, dy / d };
			for ( ; i > 0 && p[i - 1].score > q.score; --i )
				p[i] = p[i - 1];
			p[i] = q;
		}
		if ( !n )
			return false;
		const Place& q = p[( m_stuck / 3 ) % n];
		hx = q.x;
		hy = q.y;
		return true;
	}

	VTableHook m_hook;
	unsigned char* m_base = nullptr;
	const char* m_why = "no map loaded yet";
	bool m_tried = false;
	bool m_stick = false, m_on = false, m_was = false, m_letGo = false;
	float m_push = 0.0f, m_x = 0.0f, m_y = 0.0f, m_heldX = 0.0f, m_heldY = 0.0f, m_speed = 1.0f, m_z = 0.0f;
	int m_held = 0, m_stuck = 0;
	DWORD m_waitFrom = 0, m_waitMs = 0, m_seen = 0;
	unsigned m_mounts = 0, m_leaves = 0, m_drops = 0;
};

inline LadderAssist& Climbing()
{
	static LadderAssist a;
	return a;
}

inline bool __fastcall Detour_LadderMove( void* self, void* edx )
{
	return Climbing().Move( self, edx );
}

} // namespace sinvr
