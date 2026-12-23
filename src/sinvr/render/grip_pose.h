// Hand poses authored in the hand pose tool (tools/hand_pose), read from
// sinvr_grips.ini beside the game and reloaded within half a second of a save.
//
// ---- THE CONTRACT -- keep both the same ----------------------------------------
// tools/hand_pose/hand_pose.html carries the same rules. Change them together.
//
//   One [section] per held model, named by its file stem: [v_magnum],
//   [v_assault_rifle], [v_scattergun], [frag_grenade].
//
//   frame_bone = the gun bone the pose rides on (the gun's body bone)
//   frame      = 12 numbers, a row-major 3x4: the GUN FRAME in that bone's own
//                space. Columns are Source's: x forward (the barrel, as the game
//                holds it), y left, z up; the origin is on the gun's centre line
//                (the left-handed mirror plane passes through it).
//                GunFrame(world) = Bone(world) * frame
//   hand       = x y z pitch yaw roll: Blade's RIGHT hand bone in the gun frame,
//                units and degrees. Rotation is Source's AngleMatrix(pitch, yaw,
//                roll) -- BodyAngleMatrix. Hand(world) = GunFrame * [Angle | xyz]
//   thumb_1 .. pinky_3 = bend spread twist, degrees: each finger joint of the
//                right hand from the hand out (_1 base, _2 middle, _3 tip):
//                Local = BladeBindLocal * Rz(s * bend) * Ry(spread) * Rx(twist)
//                with s = +1 for the thumb and -1 for the fingers, so a positive
//                bend always closes the joint towards the palm (measured on
//                blade.mdl 2026-12-20: finger joints bend about their own z with
//                y to the back of the hand; the thumb sweeps the other way).
//                A joint with no key keeps Blade's rest pose.
//   support    = x y z pitch yaw roll, and support_thumb_1 .. support_pinky_3:
//                Blade's LEFT hand on the gun for two-handed holds, same rules.
//   trigger    = degrees each index joint closes further at a full trigger pull.
//   scale      = how big the gun is drawn (1 = the game's size, 0.5 .. 2). It
//                grows about the gun hand's position (`hand` x y z), so the grip
//                stays in the hand; the support hand's position grows with the
//                gun:  pivot + scale * (support - pivot). The hands keep their size.
//
//   Left-handed play mirrors at runtime: the posed right hand is reflected
//   through the plane at the gun frame's origin, normal to its y (left) axis,
//   onto Blade's left hand as  S * M * diag(1,1,-1)  -- saved data stays
//   right-handed.
//
// A section with no valid six-number `hand` line, or a missing frame, means
// "no grip": the mod copies the game's own animated hand instead.
#pragma once

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct GripJoint
{
	float bend = 0.0f, spread = 0.0f, twist = 0.0f;
	bool set = false;
};

struct GripHand
{
	bool valid = false;
	float pose[6] = {};                 // x y z pitch yaw roll
	GripJoint joints[5][3];             // [thumb..pinky][base, middle, tip]
};

struct GripSection
{
	char name[64] = "";
	char frameBone[64] = "";
	bool haveFrame = false;
	float frame[12] = {};               // row-major 3x4
	GripHand hand;                      // Blade's right hand
	GripHand support;                   // Blade's left hand, two-handed
	float trigger = 15.0f;
	float scale = 1.0f;
	bool Valid() const { return haveFrame && hand.valid && frameBone[0]; }
};

class GripPoses
{
public:
	static constexpr int kMax = 16;

	void SetPath( const char* path ) { strncpy_s( m_path, path, _TRUNCATE ); }
	const char* Path() const { return m_path; }

	// Re-reads the file when its write time changes, at most every 500 ms.
	// True when it was (re)loaded this call.
	bool Poll()
	{
		const DWORD now = GetTickCount();
		if ( m_loadedOnce && now - m_lastCheck < 500 )
			return false;
		m_lastCheck = now;
		WIN32_FILE_ATTRIBUTE_DATA fa = {};
		if ( !GetFileAttributesExA( m_path, GetFileExInfoStandard, &fa ) )
		{
			if ( m_count != 0 || !m_loadedOnce )
			{
				m_count = 0;
				m_loadedOnce = true;
				++m_generation;
				return true;
			}
			return false;
		}
		if ( m_loadedOnce && CompareFileTime( &fa.ftLastWriteTime, &m_stamp ) == 0 )
			return false;
		m_stamp = fa.ftLastWriteTime;
		m_loadedOnce = true;
		Load();
		++m_generation;
		return true;
	}

	const GripSection* Find( const char* stem ) const
	{
		for ( int i = 0; i < m_count; ++i )
			if ( _stricmp( m_sections[i].name, stem ) == 0 )
				return &m_sections[i];
		return nullptr;
	}
	int Count() const { return m_count; }
	unsigned int Generation() const { return m_generation; }

private:
	void Load()
	{
		m_count = 0;
		static char names[16384];
		const DWORD n = GetPrivateProfileSectionNamesA( names, sizeof( names ), m_path );
		for ( const char* s = names; n && *s && m_count < kMax; s += strlen( s ) + 1 )
		{
			GripSection& g = m_sections[m_count];
			g = GripSection();
			strncpy_s( g.name, s, _TRUNCATE );
			char buf[512];
			GetPrivateProfileStringA( s, "frame_bone", "", g.frameBone, sizeof( g.frameBone ),
									  m_path );
			GetPrivateProfileStringA( s, "frame", "", buf, sizeof( buf ), m_path );
			g.haveFrame = ReadFloats( buf, g.frame, 12 );
			ReadHand( s, "", g.hand );
			ReadHand( s, "support_", g.support );
			GetPrivateProfileStringA( s, "support", "", buf, sizeof( buf ), m_path );
			g.support.valid = ReadFloats( buf, g.support.pose, 6 );
			GetPrivateProfileStringA( s, "trigger", "", buf, sizeof( buf ), m_path );
			float t;
			if ( ReadFloats( buf, &t, 1 ) )
				g.trigger = t;
			GetPrivateProfileStringA( s, "scale", "", buf, sizeof( buf ), m_path );
			if ( ReadFloats( buf, &t, 1 ) && t >= 0.5f && t <= 2.0f )
				g.scale = t;
			++m_count;
		}
	}

	void ReadHand( const char* section, const char* prefix, GripHand& h )
	{
		static const char* const fingers[5] = { "thumb", "index", "middle", "ring", "pinky" };
		char key[64], buf[256];
		if ( !prefix[0] )
		{
			GetPrivateProfileStringA( section, "hand", "", buf, sizeof( buf ), m_path );
			h.valid = ReadFloats( buf, h.pose, 6 );
		}
		for ( int f = 0; f < 5; ++f )
			for ( int j = 0; j < 3; ++j )
			{
				_snprintf_s( key, sizeof( key ), _TRUNCATE, "%s%s_%d", prefix, fingers[f], j + 1 );
				GetPrivateProfileStringA( section, key, "", buf, sizeof( buf ), m_path );
				float v[3];
				GripJoint& jt = h.joints[f][j];
				jt.set = ReadFloats( buf, v, 3 );
				if ( jt.set )
				{
					jt.bend = v[0];
					jt.spread = v[1];
					jt.twist = v[2];
				}
			}
	}

	// Exactly `count` numbers, or false.
	static bool ReadFloats( const char* s, float* out, int count )
	{
		const char* p = s;
		for ( int i = 0; i < count; ++i )
		{
			char* end = nullptr;
			const double v = strtod( p, &end );
			if ( end == p )
				return false;
			out[i] = (float)v;
			p = end;
		}
		return true;
	}

	char m_path[MAX_PATH] = "";
	GripSection m_sections[kMax];
	int m_count = 0;
	FILETIME m_stamp = {};
	DWORD m_lastCheck = 0;
	bool m_loadedOnce = false;
	unsigned int m_generation = 0;
};

inline GripPoses& Grips()
{
	static GripPoses g;
	return g;
}
