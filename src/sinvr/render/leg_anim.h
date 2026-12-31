// Blade's legs in full-body mode, walked by the game's own human animations.
//
// Blade's model has no walk cycle (8 sequences, none of them locomotion), but
// the shared human animation set does, on the same ValveBiped skeleton:
// SE1/models/characters/Humans/male_shared.mdl and its .ani. Read here at
// startup from the player's own install -- nothing derived from the game's
// files is shipped (the same rule as blade_vr.mdl).
//
// What is used: eight-direction walk, run and crouch-walk loops (a_WalkN ..
// a_WalkNW, a_RunN .., a_Crouch_walkN ..), and two idles (@idle_subtle frame
// 0 standing, @Crouch_idleD frame 0 crouched). Only the leg bones' LOCAL
// rotations are taken: thighs, calves, feet, toes. Blade keeps his own bone
// lengths and his own pelvis, which hangs from the estimated neck as before --
// this is how Source itself drives many models from one shared animation file.
//
// ---- THE FORMAT (studio v44, the 2006 SDK's studio.h) -------------------------
//
//   studiohdr_t       numbones 0x9C boneindex 0xA0, numlocalanim 0xB4
//                     localanimindex 0xB8, numanimblocks 0x160 animblockindex
//                     0x164 (blocks: {datastart, dataend} into the .ani)
//   mstudiobone_t     216: name +0, parent +4, pos +32, quat +44, rot +60,
//                     posscale +72, rotscale +84
//   mstudioanimdesc_t 100: name +4, fps +8, flags +12, numframes +16,
//                     nummovements +20, movementindex +24, animblock +52,
//                     animindex +56. animblock 0 = in the .mdl after the desc.
//   mstudiomovement_t endframe, motionflags, v0, v1, angle, vector[3] +20,
//                     position[3] +32
//   mstudioanim_t     bone (byte), flags (byte), nextoffset (short), then by
//                     flags: RAWROT 0x02 Quaternion48 | RAWROT2 0x20 Quaternion64
//                     | ANIMROT 0x08 three short offsets to RLE euler tracks;
//                     RAWPOS 0x01 Vector48 | ANIMPOS 0x04 three offsets.
//                     DELTA 0x10: values are not added to the bone's own rot.
//   animvalue RLE     {valid, total} bytes then `valid` shorts; a frame past
//                     `valid` repeats the last one.
//
// Checked against a Python decode of the same files (2026-12-22): a_WalkN's
// knees bend 0..55 degrees, frame 30 equals frame 0, the pelvis bobs 2 units.
#pragma once

#include <windows.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <vector>
#include "../../common/log.h"

namespace sinvr {

enum LegBone
{
	kLegLThigh = 0, kLegLCalf, kLegLFoot, kLegLToe,
	kLegRThigh, kLegRCalf, kLegRFoot, kLegRToe,
	kLegBoneCount
};

inline const char* LegBoneName( int i )
{
	static const char* n[kLegBoneCount] = {
		"ValveBiped.Bip01_L_Thigh", "ValveBiped.Bip01_L_Calf", "ValveBiped.Bip01_L_Foot",
		"ValveBiped.Bip01_L_Toe0",  "ValveBiped.Bip01_R_Thigh", "ValveBiped.Bip01_R_Calf",
		"ValveBiped.Bip01_R_Foot",  "ValveBiped.Bip01_R_Toe0" };
	return ( i >= 0 && i < kLegBoneCount ) ? n[i] : "";
}

struct LegSettings
{
	bool enabled = true;          // body_legs_walk
	float moveSpeed = 20.0f;      // body_legs_move_speed: u/s where walking starts
	float runSpeed = 160.0f;      // body_legs_run_speed: u/s that is a full run
	float blendSeconds = 0.2f;    // how fast stand / walk / crouch change over
	float rateMax = 1.3f;         // body_legs_rate_max: fastest a clip may be played
};

class LegAnimator
{
public:
	struct Quat
	{
		float x = 0.0f, y = 0.0f, z = 0.0f, w = 1.0f;
	};

	void SetSettings( const LegSettings& s ) { m_settings = s; }
	LegSettings& Settings() { return m_settings; }
	const LegSettings& Settings() const { return m_settings; }

	bool Loaded() const { return m_loaded; }
	const char* FailReason() const { return m_fail; }

	// Reads male_shared.mdl and .ani. False (and a logged reason) when they are
	// missing or not what this expects -- the legs then keep the bind pose.
	// female_shared.mdl (Jessica, Elexis) has the same 26 clips by the same names.
	bool Load( const wchar_t* mdlPath )
	{
		const wchar_t* slash = wcsrchr( mdlPath, L'\\' );
		_snprintf_s( m_from, sizeof( m_from ), _TRUNCATE, "%ls", slash ? slash + 1 : mdlPath );
		for ( auto& set : m_clips )
			for ( Clip& c : set )
				c = Clip();
		m_loaded = false;
		m_fail[0] = 0;
		std::vector<unsigned char> mdl, ani;
		if ( !ReadFile( mdlPath, mdl ) )
			return Fail( "the walk animations were not found" );
		wchar_t aniPath[MAX_PATH];
		wcsncpy_s( aniPath, mdlPath, _TRUNCATE );
		const size_t len = wcslen( aniPath );
		if ( len > 4 )
			wcscpy_s( aniPath + len - 4, MAX_PATH - ( len - 4 ), L".ani" );
		const bool haveAni = ReadFile( aniPath, ani );
		if ( mdl.size() < 0x170 || memcmp( mdl.data(), "IDST", 4 ) != 0 || I32( mdl, 4 ) != 44 )
			return Fail( "the walk animations are not a studio v44 model" );

		// Bones: the leg bones by name, and every bone's base and scales.
		const int nb = I32( mdl, 0x9C ), bi = I32( mdl, 0xA0 );
		if ( nb <= 0 || nb > 256 || bi <= 0 || (size_t)( bi + nb * 216 ) > mdl.size() )
			return Fail( "bad bone table" );
		m_bones.assign( nb, BoneInfo() );
		for ( int i = 0; i < nb; ++i )
		{
			const int o = bi + i * 216;
			BoneInfo& b = m_bones[i];
			b.leg = -1;
			const char* name = Str( mdl, o + I32( mdl, o ) );
			for ( int k = 0; k < kLegBoneCount; ++k )
				if ( name && _stricmp( name, LegBoneName( k ) ) == 0 )
					b.leg = k;
			for ( int k = 0; k < 4; ++k )
				b.quat[k] = F32( mdl, o + 44 + 4 * k );
			for ( int k = 0; k < 3; ++k )
			{
				b.rot[k] = F32( mdl, o + 60 + 4 * k );
				b.rotscale[k] = F32( mdl, o + 84 + 4 * k );
			}
		}
		int found = 0;
		for ( const BoneInfo& b : m_bones )
			found += b.leg >= 0;
		if ( found != kLegBoneCount )
			return Fail( "leg bones missing from the walk animations" );

		// Animation blocks in the .ani.
		const int nblk = I32( mdl, 0x160 ), blki = I32( mdl, 0x164 );
		std::vector<int> blockStart;
		for ( int k = 0; k < nblk && k < 1024; ++k )
			blockStart.push_back( I32( mdl, blki + 8 * k ) );

		static const char* kDirs[8] = { "N", "NE", "E", "SE", "S", "SW", "W", "NW" };
		static const char* kSets[3] = { "a_Walk", "a_Run", "a_Crouch_walk" };
		int ok = 0;
		for ( int s = 0; s < 3; ++s )
			for ( int d = 0; d < 8; ++d )
			{
				char name[64];
				_snprintf_s( name, sizeof( name ), _TRUNCATE, "%s%s", kSets[s], kDirs[d] );
				ok += DecodeClip( mdl, ani, haveAni, blockStart, name, m_clips[s][d], -1 );
			}
		ok += DecodeClip( mdl, ani, haveAni, blockStart, "@idle_subtle", m_idle[0], 0 );
		ok += DecodeClip( mdl, ani, haveAni, blockStart, "@Crouch_idleD", m_idle[1], 0 );
		if ( ok != 26 )
		{
			char why[96];
			_snprintf_s( why, sizeof( why ), _TRUNCATE, "only %d of 26 clips decoded", ok );
			return Fail( why );
		}
		m_loaded = true;
		Log( "legs: walk animations loaded from %s -- walk N %.0f u/s, run N %.0f u/s, "
			 "crouch-walk N %.0f u/s, %d frames each on average", m_from,
			 m_clips[0][0].speed, m_clips[1][0].speed, m_clips[2][0].speed,
			 ( m_clips[0][0].frames + m_clips[1][0].frames + m_clips[2][0].frames ) / 3 );
		return true;
	}

	// Once per frame. `velocity` is the body's world velocity (u/s),
	// `bodyYawDeg` the way the body faces, `crouched` the player's crouch, 0..1.
	void Update( float dt, const float velocity[3], float bodyYawDeg, float crouched )
	{
		if ( !m_loaded )
			return;
		if ( dt <= 0.0f || dt > 0.25f )
			dt = 0.0f;
		const float yr = bodyYawDeg * 0.01745329252f;
		const float fwd = velocity[0] * cosf( yr ) + velocity[1] * sinf( yr );
		const float left = -velocity[0] * sinf( yr ) + velocity[1] * cosf( yr );
		float speed = sqrtf( fwd * fwd + left * left );
		if ( speed > 600.0f )      // a teleport or respawn, not a step
			speed = 0.0f;
		// Smoothed: the position the speed comes from is noisy frame to frame.
		const float k = dt > 0.0f ? 1.0f - expf( -dt / 0.08f ) : 1.0f;
		m_speed += ( speed - m_speed ) * k;
		if ( speed > 1.0f )
		{
			m_dirFwd += ( fwd / speed - m_dirFwd ) * k;
			m_dirLeft += ( left / speed - m_dirLeft ) * k;
		}
		const float moving = m_speed > m_settings.moveSpeed ? 1.0f : 0.0f;
		const float bk = dt > 0.0f && m_settings.blendSeconds > 0.01f
							 ? 1.0f - expf( -dt / ( m_settings.blendSeconds * 0.5f ) )
							 : 1.0f;
		m_move += ( moving - m_move ) * bk;
		m_crouch += ( crouched - m_crouch ) * bk;
		const float runT = Clamp01( ( m_speed - m_clips[0][0].speed ) /
									( m_settings.runSpeed - m_clips[0][0].speed ) );
		// No running backwards: the backward run kicks the feet out in front
		// (19 units ahead against the forward run's 13), which read as the legs
		// swinging forward while backing up. Backwards walks; sideways half-runs.
		m_run = runT * Clamp01( ( m_dirFwd + 0.2f ) / 0.6f );

		// Direction: the two neighbouring clips of the eight.
		float ang = atan2f( m_dirLeft, m_dirFwd ) * 57.2957795f;   // 0 = forward, + = left
		PickDirs( ang, m_dirA, m_dirB, m_dirT );

		// One phase for every clip, advanced at the rate that matches the
		// player's speed to the blended clip's own.
		const float setW[3] = { ( 1.0f - m_run ) * ( 1.0f - m_crouch ), m_run * ( 1.0f - m_crouch ),
								m_crouch };
		float clipSpeed = 0.0f, clipLen = 0.0f;
		for ( int s = 0; s < 3; ++s )
		{
			const Clip& a = m_clips[s][m_dirA];
			const Clip& b = m_clips[s][m_dirB];
			clipSpeed += setW[s] * ( a.speed * ( 1.0f - m_dirT ) + b.speed * m_dirT );
			clipLen += setW[s] * ( a.Length() * ( 1.0f - m_dirT ) + b.Length() * m_dirT );
		}
		if ( clipSpeed > 1.0f && clipLen > 0.05f && m_move > 0.01f )
		{
			float rate = m_speed / clipSpeed;
			if ( rate > m_settings.rateMax )
				rate = m_settings.rateMax;
			m_phase += dt * rate / clipLen;
			m_phase -= floorf( m_phase );
		}

		// The pose: each set's direction blend, the sets together, then the
		// idle under it all as the movement fades.
		for ( int bone = 0; bone < kLegBoneCount; ++bone )
		{
			Quat loco = {};
			bool first = true;
			float acc = 0.0f;
			for ( int s = 0; s < 3; ++s )
			{
				if ( setW[s] < 0.001f )
					continue;
				const Quat q = Nlerp( m_clips[s][m_dirA].At( m_phase, bone ),
									  m_clips[s][m_dirB].At( m_phase, bone ), m_dirT );
				acc += setW[s];
				loco = first ? q : Nlerp( loco, q, setW[s] / acc );
				first = false;
			}
			const Quat idle = Nlerp( m_idle[0].At( 0.0f, bone ), m_idle[1].At( 0.0f, bone ),
									 m_crouch );
			m_pose[bone] = Nlerp( idle, loco, m_move );
		}
		++m_updates;
	}

	const Quat& Pose( int bone ) const { return m_pose[bone]; }
	float Speed() const { return m_speed; }
	float Moving() const { return m_move; }
	// A walker's rise and fall, -1..1: twice a stride, fading with the walk.
	float StepBob() const { return m_move * cosf( 12.5663706f * m_phase ); }

	void LogState() const
	{
		if ( !m_settings.enabled )
			return;
		if ( !m_loaded )
		{
			Log( "legs: walking legs OFF -- %s", m_fail[0] ? m_fail : "not loaded" );
			return;
		}
		static const char* kDirs[8] = { "N", "NE", "E", "SE", "S", "SW", "W", "NW" };
		Log( "legs: speed %.0f u/s | moving %.2f run %.2f crouch %.2f | dir %s/%s %.2f | phase %.2f "
			 "| %u updates",
			 m_speed, m_move, m_run, m_crouch, kDirs[m_dirA], kDirs[m_dirB], m_dirT, m_phase,
			 m_updates );
	}

private:
	friend class StudioClips;     // body_anim.h: the same files, all of the body
	friend class ModClips;
	struct BoneInfo
	{
		int leg = -1;
		float quat[4] = { 0, 0, 0, 1 };
		float rot[3] = {};
		float rotscale[3] = {};
	};
	struct Clip
	{
		int frames = 0;
		float fps = 30.0f;
		float speed = 0.0f;           // u/s along its movement
		float dirDeg = 0.0f;          // its movement direction, 0 = forward, + = left
		std::vector<Quat> q;          // frames x kLegBoneCount
		float Length() const { return frames > 1 ? ( frames - 1 ) / fps : 1.0f; }
		Quat At( float phase, int bone ) const
		{
			if ( frames <= 0 )
				return Quat();
			if ( frames == 1 )
				return q[bone];
			// The last frame repeats the first: loop over frames-1 intervals.
			const float f = phase * ( frames - 1 );
			int i0 = (int)f;
			if ( i0 >= frames - 1 )
				i0 = frames - 2;
			const float t = f - i0;
			return Nlerp( q[i0 * kLegBoneCount + bone], q[( i0 + 1 ) * kLegBoneCount + bone], t );
		}
	};

	static float Clamp01( float v ) { return v < 0.0f ? 0.0f : ( v > 1.0f ? 1.0f : v ); }

	static Quat Nlerp( const Quat& a, const Quat& b, float t )
	{
		const float d = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
		const float s = d < 0.0f ? -1.0f : 1.0f;
		Quat r;
		r.x = a.x + ( s * b.x - a.x ) * t;
		r.y = a.y + ( s * b.y - a.y ) * t;
		r.z = a.z + ( s * b.z - a.z ) * t;
		r.w = a.w + ( s * b.w - a.w ) * t;
		const float l = sqrtf( r.x * r.x + r.y * r.y + r.z * r.z + r.w * r.w );
		if ( l > 1e-6f )
		{
			r.x /= l; r.y /= l; r.z /= l; r.w /= l;
		}
		return r;
	}

	void PickDirs( float ang, int& a, int& b, float& t ) const
	{
		// Clips sorted by angle round the circle; find the pair around `ang`.
		int best = 0;
		float bestGap = 1e9f;
		for ( int i = 0; i < 8; ++i )
		{
			float g = ang - m_clips[0][i].dirDeg;
			while ( g < 0.0f ) g += 360.0f;
			while ( g >= 360.0f ) g -= 360.0f;
			if ( g < bestGap )
			{
				bestGap = g;
				best = i;
			}
		}
		// The next clip anticlockwise from `best`.
		int next = best;
		float nextGap = 1e9f;
		for ( int i = 0; i < 8; ++i )
		{
			if ( i == best )
				continue;
			float g = m_clips[0][i].dirDeg - m_clips[0][best].dirDeg;
			while ( g <= 0.0f ) g += 360.0f;
			while ( g > 360.0f ) g -= 360.0f;
			if ( g < nextGap )
			{
				nextGap = g;
				next = i;
			}
		}
		a = best;
		b = next;
		t = nextGap > 0.01f ? Clamp01( bestGap / nextGap ) : 0.0f;
	}

	static bool ReadFile( const wchar_t* path, std::vector<unsigned char>& out )
	{
		FILE* f = nullptr;
		if ( _wfopen_s( &f, path, L"rb" ) != 0 || !f )
			return false;
		fseek( f, 0, SEEK_END );
		const long n = ftell( f );
		fseek( f, 0, SEEK_SET );
		if ( n <= 0 || n > 64 * 1024 * 1024 )
		{
			fclose( f );
			return false;
		}
		out.resize( (size_t)n );
		const size_t got = fread( out.data(), 1, (size_t)n, f );
		fclose( f );
		return got == (size_t)n;
	}
	static int I32( const std::vector<unsigned char>& d, long long at )
	{
		if ( at < 0 || (size_t)at + 4 > d.size() )
			return 0;
		int v;
		memcpy( &v, &d[(size_t)at], 4 );
		return v;
	}
	static int I16( const std::vector<unsigned char>& d, long long at )
	{
		if ( at < 0 || (size_t)at + 2 > d.size() )
			return 0;
		short v;
		memcpy( &v, &d[(size_t)at], 2 );
		return v;
	}
	static unsigned int U16( const std::vector<unsigned char>& d, long long at )
	{
		return (unsigned int)( I16( d, at ) & 0xFFFF );
	}
	static float F32( const std::vector<unsigned char>& d, long long at )
	{
		if ( at < 0 || (size_t)at + 4 > d.size() )
			return 0.0f;
		float v;
		memcpy( &v, &d[(size_t)at], 4 );
		return v;
	}
	static const char* Str( const std::vector<unsigned char>& d, long long at )
	{
		if ( at <= 0 || (size_t)at >= d.size() )
			return nullptr;
		for ( size_t i = (size_t)at; i < d.size(); ++i )
			if ( d[i] == 0 )
				return reinterpret_cast<const char*>( &d[(size_t)at] );
		return nullptr;
	}

	// mstudioanimvalue_t RLE, as the SDK's ExtractAnimValue.
	static float AnimValue( const std::vector<unsigned char>& d, long long at, int frame, float scale )
	{
		int k = frame;
		for ( int guard = 0; guard < 4096; ++guard )
		{
			if ( at < 0 || (size_t)at + 2 > d.size() )
				return 0.0f;
			const int valid = d[(size_t)at], total = d[(size_t)at + 1];
			if ( total == 0 )
				return 0.0f;
			if ( total <= k )
			{
				k -= total;
				at += ( valid + 1 ) * 2;
				continue;
			}
			const int idx = valid > k ? k + 1 : valid;
			return I16( d, at + idx * 2 ) * scale;
		}
		return 0.0f;
	}

	static Quat EulerToQuat( const float e[3] )
	{
		// Source's AngleQuaternion( RadianEuler ): x roll, y pitch, z yaw.
		const float sr = sinf( e[0] * 0.5f ), cr = cosf( e[0] * 0.5f );
		const float sp = sinf( e[1] * 0.5f ), cp = cosf( e[1] * 0.5f );
		const float sy = sinf( e[2] * 0.5f ), cy = cosf( e[2] * 0.5f );
		Quat q;
		q.x = sr * cp * cy - cr * sp * sy;
		q.y = cr * sp * cy + sr * cp * sy;
		q.z = cr * cp * sy - sr * sp * cy;
		q.w = cr * cp * cy + sr * sp * sy;
		return q;
	}

	int DecodeClip( const std::vector<unsigned char>& mdl, const std::vector<unsigned char>& ani,
					bool haveAni, const std::vector<int>& blockStart, const char* name, Clip& clip,
					int onlyFrame )
	{
		const int na = I32( mdl, 0xB4 ), ai = I32( mdl, 0xB8 );
		for ( int i = 0; i < na && i < 4096; ++i )
		{
			const long long o = ai + (long long)i * 100;
			const char* n = Str( mdl, o + I32( mdl, o + 4 ) );
			if ( !n || _stricmp( n, name ) != 0 )
				continue;
			clip.fps = F32( mdl, o + 8 );
			const int frames = I32( mdl, o + 16 );
			const int nmov = I32( mdl, o + 20 ), movi = I32( mdl, o + 24 );
			const int blk = I32( mdl, o + 52 ), aidx = I32( mdl, o + 56 );
			if ( frames <= 0 || frames > 2000 || clip.fps <= 0.0f )
				return 0;
			const std::vector<unsigned char>* buf = &mdl;
			long long at = o + aidx;
			if ( blk != 0 )
			{
				if ( !haveAni || blk < 0 || blk >= (int)blockStart.size() )
					return 0;
				buf = &ani;
				at = (long long)blockStart[blk] + aidx;
			}
			if ( nmov > 0 )
			{
				const float px = F32( mdl, o + movi + 32 ), py = F32( mdl, o + movi + 36 );
				clip.speed = F32( mdl, o + movi + 8 );
				clip.dirDeg = atan2f( py, px ) * 57.2957795f;
			}
			const int f0 = onlyFrame >= 0 ? onlyFrame : 0;
			const int f1 = onlyFrame >= 0 ? onlyFrame + 1 : frames;
			clip.frames = f1 - f0;
			clip.q.assign( (size_t)clip.frames * kLegBoneCount, Quat() );
			// Bones the clip does not animate keep their base rotation.
			for ( int f = 0; f < clip.frames; ++f )
				for ( const BoneInfo& b : m_bones )
					if ( b.leg >= 0 )
						clip.q[f * kLegBoneCount + b.leg] = Quat{ b.quat[0], b.quat[1], b.quat[2],
																  b.quat[3] };
			for ( int f = f0; f < f1; ++f )
				if ( !DecodeFrame( *buf, at, f, &clip.q[( f - f0 ) * kLegBoneCount] ) )
					return 0;
			return 1;
		}
		return 0;
	}

	bool DecodeFrame( const std::vector<unsigned char>& d, long long at, int frame, Quat* out ) const
	{
		for ( int guard = 0; guard < 512; ++guard )
		{
			if ( at < 0 || (size_t)at + 4 > d.size() )
				return false;
			const int bone = d[(size_t)at], fl = d[(size_t)at + 1];
			const int next = I16( d, at + 2 );
			if ( bone < (int)m_bones.size() && m_bones[bone].leg >= 0 )
			{
				const BoneInfo& b = m_bones[bone];
				const long long p = at + 4;
				Quat q = { b.quat[0], b.quat[1], b.quat[2], b.quat[3] };
				if ( fl & 0x02 )         // Quaternion48
				{
					const unsigned int x = U16( d, p ), y = U16( d, p + 2 ), zw = U16( d, p + 4 );
					q.x = ( (int)x - 32768 ) * ( 1.0f / 32768.0f );
					q.y = ( (int)y - 32768 ) * ( 1.0f / 32768.0f );
					q.z = ( (int)( zw & 0x7FFF ) - 16384 ) * ( 1.0f / 16384.0f );
					const float ww = 1.0f - q.x * q.x - q.y * q.y - q.z * q.z;
					q.w = ww > 0.0f ? sqrtf( ww ) : 0.0f;
					if ( zw & 0x8000 )
						q.w = -q.w;
				}
				else if ( fl & 0x20 )    // Quaternion64
				{
					unsigned long long v = 0;
					if ( (size_t)p + 8 > d.size() )
						return false;
					memcpy( &v, &d[(size_t)p], 8 );
					q.x = ( (long long)( v & 0x1FFFFF ) - 1048576 ) * ( 1.0f / 1048576.5f );
					q.y = ( (long long)( ( v >> 21 ) & 0x1FFFFF ) - 1048576 ) * ( 1.0f / 1048576.5f );
					q.z = ( (long long)( ( v >> 42 ) & 0x1FFFFF ) - 1048576 ) * ( 1.0f / 1048576.5f );
					const float ww = 1.0f - q.x * q.x - q.y * q.y - q.z * q.z;
					q.w = ww > 0.0f ? sqrtf( ww ) : 0.0f;
					if ( v >> 63 )
						q.w = -q.w;
				}
				else if ( fl & 0x08 )    // euler tracks
				{
					float e[3];
					for ( int k = 0; k < 3; ++k )
					{
						const int off = I16( d, p + 2 * k );
						const float v = off ? AnimValue( d, p + off, frame, b.rotscale[k] ) : 0.0f;
						e[k] = ( fl & 0x10 ) ? v : v + b.rot[k];
					}
					q = EulerToQuat( e );
				}
				out[b.leg] = q;
			}
			if ( next == 0 )
				return true;
			at += next;
		}
		return false;
	}

	bool Fail( const char* why )
	{
		strncpy_s( m_fail, why, _TRUNCATE );
		LogError( "legs: walking legs unavailable -- %s (%s)", why, m_from );
		return false;
	}

	LegSettings m_settings;
	bool m_loaded = false;
	char m_fail[96] = "";
	char m_from[64] = "";
	std::vector<BoneInfo> m_bones;
	Clip m_clips[3][8];               // walk, run, crouch-walk x N NE E SE S SW W NW
	Clip m_idle[2];                   // standing, crouched (one frame each)

	float m_speed = 0.0f, m_dirFwd = 1.0f, m_dirLeft = 0.0f;
	float m_move = 0.0f, m_run = 0.0f, m_crouch = 0.0f;
	int m_dirA = 0, m_dirB = 1;
	float m_dirT = 0.0f;
	float m_phase = 0.0f;
	unsigned int m_updates = 0;
	Quat m_pose[kLegBoneCount];
};

} // namespace sinvr
