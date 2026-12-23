// sinvr_skeleton.ini -- joint moves for Blade's hands, from the skeleton tool
// (tools/hand_pose/skeleton.html). Keep both the same.
//
//   [blade]
//   ValveBiped.Bip01_R_Finger1 = dx dy dz
//
// Each line moves one RIGHT-hand joint (the hand, a finger joint) by dx dy dz
// game units, measured in the right HAND bone's own bind axes (x along the
// hand towards the fingers, y to the back of the hand, z across it). Only the
// joint moves -- its children stay where they are, and so does every vertex:
// the mesh now bends about the new point.
//
// The left hand gets the mirror of every line: the same move in the left hand
// bone's axes with z negated (the rigs mirror as S * M * diag(1,1,-1)).
//
// The engine skins Blade with the bind pose in blade.mdl, which the mod cannot
// change, so the mod poses with the moved joints and hands the engine
//   posed * inverse(movedBind) * originalBind
// per moved bone -- the same skin as if the .mdl had the moved joint.
#pragma once

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct SkeletonMove
{
	char bone[64] = "";
	float d[3] = {};
};

class SkeletonFix
{
public:
	static constexpr int kMax = 64;

	void SetPath( const char* path ) { strncpy_s( m_path, path, _TRUNCATE ); }
	const char* Path() const { return m_path; }

	// Re-reads the file when its write time changes, at most every 500 ms.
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

	int Count() const { return m_count; }
	const SkeletonMove& Move( int i ) const { return m_moves[i]; }
	unsigned int Generation() const { return m_generation; }

private:
	void Load()
	{
		m_count = 0;
		static char buf[32768];
		const DWORD n = GetPrivateProfileSectionA( "blade", buf, sizeof( buf ), m_path );
		for ( const char* s = buf; n && *s && m_count < kMax; s += strlen( s ) + 1 )
		{
			const char* eq = strchr( s, '=' );
			if ( !eq || *s == ';' || *s == '#' )
				continue;
			SkeletonMove& m = m_moves[m_count];
			int len = (int)( eq - s );
			while ( len > 0 && ( s[len - 1] == ' ' || s[len - 1] == '\t' ) )
				--len;
			if ( len <= 0 || len >= (int)sizeof( m.bone ) )
				continue;
			memcpy( m.bone, s, len );
			m.bone[len] = 0;
			if ( sscanf_s( eq + 1, "%f %f %f", &m.d[0], &m.d[1], &m.d[2] ) != 3 )
				continue;
			bool sane = true;
			for ( int k = 0; k < 3; ++k )
				sane = sane && m.d[k] > -10.0f && m.d[k] < 10.0f;
			if ( sane )
				++m_count;
		}
	}

	char m_path[MAX_PATH] = "";
	SkeletonMove m_moves[kMax];
	int m_count = 0;
	bool m_loadedOnce = false;
	DWORD m_lastCheck = 0;
	FILETIME m_stamp = {};
	unsigned int m_generation = 0;
};

inline SkeletonFix& Skeleton()
{
	static SkeletonFix s;
	return s;
}
