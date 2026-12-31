// The whole character, moved by animation: third person and the board view.
//
// First person and the mirror view hang the body from the player's head and only
// take leg rotations from the game's clips (leg_anim.h). Seen from outside, a
// character should stand, walk, crouch and jump by itself, so here every bone from
// the hips up is the clip's. The arms holding a gun are still solved to the gun
// (body_model.h), on top of this.
//
// Two sources, one form -- how each bone is turned in the CHARACTER's space (x left,
// -y forward, z up), and where the hips are:
//   the game's own shared animations, read from the player's install at startup
//   sinvr_anims.bin, made from an animated model by tools/animations/export_clips.py
// Turned that way, not by local rotations, a clip fits any character with the same
// named bones, whatever its proportions, and clips from both sources blend.
#pragma once

#include "leg_anim.h"

namespace sinvr {

enum AnimBone
{
	kAbPelvis = 0, kAbSpine, kAbSpine1, kAbSpine2, kAbSpine4, kAbNeck, kAbHead,
	kAbLClavicle, kAbLUpperArm, kAbLForearm, kAbLHand, kAbLThigh, kAbLCalf, kAbLFoot, kAbLToe,
	kAbRClavicle, kAbRUpperArm, kAbRForearm, kAbRHand, kAbRThigh, kAbRCalf, kAbRFoot, kAbRToe,
	kAnimBones
};

inline const char* AnimBoneName( int i )
{
	static const char* const n[kAnimBones] = {
		"ValveBiped.Bip01_Pelvis", "ValveBiped.Bip01_Spine", "ValveBiped.Bip01_Spine1",
		"ValveBiped.Bip01_Spine2", "ValveBiped.Bip01_Spine4", "ValveBiped.Bip01_Neck1",
		"ValveBiped.Bip01_Head1",
		"ValveBiped.Bip01_L_Clavicle", "ValveBiped.Bip01_L_UpperArm", "ValveBiped.Bip01_L_Forearm",
		"ValveBiped.Bip01_L_Hand", "ValveBiped.Bip01_L_Thigh", "ValveBiped.Bip01_L_Calf",
		"ValveBiped.Bip01_L_Foot", "ValveBiped.Bip01_L_Toe0",
		"ValveBiped.Bip01_R_Clavicle", "ValveBiped.Bip01_R_UpperArm", "ValveBiped.Bip01_R_Forearm",
		"ValveBiped.Bip01_R_Hand", "ValveBiped.Bip01_R_Thigh", "ValveBiped.Bip01_R_Calf",
		"ValveBiped.Bip01_R_Foot", "ValveBiped.Bip01_R_Toe0" };
	return i >= 0 && i < kAnimBones ? n[i] : "";
}
inline int AnimBoneParent( int i )
{
	static const int p[kAnimBones] = { -1, 0, 1, 2, 3, 4, 5, 4, 7, 8, 9, 0, 11, 12, 13,
									   4, 15, 16, 17, 0, 19, 20, 21 };
	return p[i];
}
inline int AnimBoneMirror( int i )
{
	return i < kAbLClavicle ? i : i < kAbRClavicle ? i + 8 : i - 8;
}

using AnimQuat = LegAnimator::Quat;

inline AnimQuat QMul( const AnimQuat& a, const AnimQuat& b )
{
	AnimQuat r;
	r.x = a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y;
	r.y = a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x;
	r.z = a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w;
	r.w = a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z;
	return r;
}
inline AnimQuat QInv( const AnimQuat& a )
{
	AnimQuat r;
	r.x = -a.x; r.y = -a.y; r.z = -a.z; r.w = a.w;
	return r;
}
inline AnimQuat QAxis( float x, float y, float z, float radians )
{
	const float s = sinf( radians * 0.5f );
	AnimQuat r;
	r.x = x * s; r.y = y * s; r.z = z * s; r.w = cosf( radians * 0.5f );
	return r;
}
inline void QTurn( const AnimQuat& q, const float v[3], float out[3] )
{
	const float tx = 2.0f * ( q.y * v[2] - q.z * v[1] ), ty = 2.0f * ( q.z * v[0] - q.x * v[2] ),
				tz = 2.0f * ( q.x * v[1] - q.y * v[0] );
	const float x = v[0] + q.w * tx + q.y * tz - q.z * ty;
	const float y = v[1] + q.w * ty + q.z * tx - q.x * tz;
	const float z = v[2] + q.w * tz + q.x * ty - q.y * tx;
	out[0] = x; out[1] = y; out[2] = z;
}
// The smallest turn taking direction `a` onto `b`.
inline AnimQuat QBetween( const float a[3], const float b[3] )
{
	const float la = sqrtf( a[0] * a[0] + a[1] * a[1] + a[2] * a[2] );
	const float lb = sqrtf( b[0] * b[0] + b[1] * b[1] + b[2] * b[2] );
	AnimQuat r;
	if ( la < 1e-5f || lb < 1e-5f )
		return r;
	const float k = 1.0f / ( la * lb );
	r.x = ( a[1] * b[2] - a[2] * b[1] ) * k;
	r.y = ( a[2] * b[0] - a[0] * b[2] ) * k;
	r.z = ( a[0] * b[1] - a[1] * b[0] ) * k;
	r.w = 1.0f + ( a[0] * b[0] + a[1] * b[1] + a[2] * b[2] ) * k;
	const float l = sqrtf( r.x * r.x + r.y * r.y + r.z * r.z + r.w * r.w );
	if ( l < 1e-4f )
		return AnimQuat();
	r.x /= l; r.y /= l; r.z /= l; r.w /= l;
	return r;
}
inline AnimQuat QBlend( const AnimQuat& a, const AnimQuat& b, float t )
{
	const float s = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w < 0.0f ? -1.0f : 1.0f;
	AnimQuat r;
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

// The character's own bones at rest (body_model.h fills it in).
struct AnimSkeleton
{
	bool have[kAnimBones] = {};
	AnimQuat bind[kAnimBones];
	float at[kAnimBones][3] = {};
	bool valid = false;

	float LegLength() const
	{
		return Gap( kAbLThigh, kAbLCalf ) + Gap( kAbLCalf, kAbLFoot );
	}
	float Gap( int a, int b ) const
	{
		const float x = at[a][0] - at[b][0], y = at[a][1] - at[b][1], z = at[a][2] - at[b][2];
		return sqrtf( x * x + y * y + z * z );
	}
};

struct BodyPose
{
	AnimQuat q[kAnimBones];
	float hip[3] = { 0.0f, 0.0f, 0.0f };

	void Blend( const BodyPose& b, float t )
	{
		if ( t <= 0.0f )
			return;
		for ( int i = 0; i < kAnimBones; ++i )
			q[i] = QBlend( q[i], b.q[i], t );
		for ( int k = 0; k < 3; ++k )
			hip[k] += ( b.hip[k] - hip[k] ) * t;
	}
	// Turns the body above the hips about a character-space axis, more the higher:
	// how a person looks and aims up, down and round.
	void Bend( float x, float y, float z, float radians )
	{
		static const float part[7] = { 0.0f, 0.2f, 0.45f, 0.7f, 0.7f, 0.85f, 1.0f };
		for ( int i = kAbSpine; i < kAnimBones; ++i )
		{
			const bool arm = ( i >= kAbLClavicle && i <= kAbLHand ) || ( i >= kAbRClavicle && i <= kAbRHand );
			if ( i > kAbHead && !arm )
				continue;
			q[i] = QMul( QAxis( x, y, z, radians * ( arm ? part[kAbSpine4] : part[i] ) ), q[i] );
		}
	}
	// Turns the face to `yaw` (+ left) and `pitch` (+ down), degrees from the way the
	// body faces, the neck going part of the way. Its tilt stays the animation's.
	void Face( const AnimQuat& headBind, float yaw, float pitch, float w )
	{
		const float ahead[3] = { 0.0f, -1.0f, 0.0f };     // models face -y
		float f[3];
		QTurn( QMul( q[kAbHead], QInv( headBind ) ), ahead, f );
		const float level = sqrtf( f[0] * f[0] + f[1] * f[1] );
		const float y0 = level > 0.05f ? atan2f( f[0], -f[1] ) : 0.0f, p0 = -atan2f( f[2], level );
		const float dy = ( yaw * 0.01745329252f - y0 ) * w, dp = ( pitch * 0.01745329252f - p0 ) * w;
		const float part[2] = { 0.4f, 1.0f };
		for ( int i = 0; i < 2; ++i )
		{
			AnimQuat& b = q[i ? kAbHead : kAbNeck];
			const float y = y0 + dy * part[i];
			// Down about the head's own left, at the turn it ends up with.
			b = QMul( QAxis( cosf( y ), sinf( y ), 0.0f, dp * part[i] ), QMul( QAxis( 0.0f, 0.0f, 1.0f, dy * part[i] ), b ) );
		}
	}
};

// A blow with the gun in hand, for an animated character: the game's own swing is made
// for a gun floating before a camera, and takes it out of any arm's reach. Where the gun
// goes from its aimed place (forward, out to the gun hand's side, up; units), how it
// turns (out to that side, nose down; degrees), and how the body turns behind it.
struct MeleeSwing
{
	float fwd = 0, out = 0, up = 0, yaw = 0, pitch = 0, twist = 0, weight = 0;
	static constexpr float kSeconds = 0.62f;

	static MeleeSwing At( float t, bool pistol )
	{
		static const float when[5] = { 0.0f, 0.12f, 0.27f, 0.36f, kSeconds };
		static const float gun[5][7] = { { 0, 0, 0, 0, 0, 0, 0 }, { -3, 2, 2, 42, -14, 20, 1 }, { 1, -4, -3, -48, 10, -28, 1 },
										 { 0, -4, -4, -56, 12, -32, 1 }, { 0, 0, 0, 0, 0, 0, 0 } };
		static const float hand[5][7] = { { 0, 0, 0, 0, 0, 0, 0 }, { -7, 3, 6, 18, -58, 22, 1 }, { -1, -5, -4, -30, 32, -26, 1 },
										  { -2, -6, -6, -36, 40, -30, 1 }, { 0, 0, 0, 0, 0, 0, 0 } };
		const float ( *k )[7] = pistol ? hand : gun;
		MeleeSwing s;
		if ( !( t > 0.0f ) || t >= kSeconds )
			return s;
		int i = 0;
		while ( i < 3 && t >= when[i + 1] )
			++i;
		float u = ( t - when[i] ) / ( when[i + 1] - when[i] );
		// Up to speed through the blow, and eased everywhere else.
		u = i == 1 ? u * u * ( 2.0f - u ) : i == 2 ? 1.0f - ( 1.0f - u ) * ( 1.0f - u ) : u * u * ( 3.0f - 2.0f * u );
		float* const out[7] = { &s.fwd, &s.out, &s.up, &s.yaw, &s.pitch, &s.twist, &s.weight };
		for ( int c = 0; c < 7; ++c )
			*out[c] = k[i][c] + ( k[i + 1][c] - k[i][c] ) * u;
		return s;
	}
};

struct BodyClip
{
	int frames = 0;
	float fps = 30.0f;
	float speed = 0.0f;          // u/s, on this character
	float dirDeg = 0.0f;         // 0 forward, + left
	float offset = 0.0f;         // added to the phase: in step with the other clips
	std::vector<BodyPose> pose;

	bool Ok() const { return frames > 0; }
	float Length() const { return frames > 1 ? ( frames - 1 ) / fps : 1.0f; }
	// `phase` 0..1; a loop's last frame repeats its first.
	void At( float phase, BodyPose& out ) const
	{
		if ( frames <= 0 )
			return;
		if ( frames == 1 )
		{
			out = pose[0];
			return;
		}
		float f = phase * ( frames - 1 );
		f = f < 0.0f ? 0.0f : f;
		int i = (int)f;
		i = i > frames - 2 ? frames - 2 : i;
		const float t = f - i > 1.0f ? 1.0f : f - i;
		out = pose[i];
		out.Blend( pose[i + 1], t );
	}
	void Loop( float phase, BodyPose& out ) const
	{
		phase += offset;
		At( phase - floorf( phase ), out );
	}
};

// One of the game's animation models (.mdl and .ani), open for reading clips.
class StudioClips
{
public:
	bool Open( const wchar_t* mdlPath )
	{
		using L = LegAnimator;
		m_bones.clear();
		if ( !L::ReadFile( mdlPath, m_mdl ) || m_mdl.size() < 0x170 || memcmp( m_mdl.data(), "IDST", 4 ) != 0 ||
			 L::I32( m_mdl, 4 ) != 44 )
			return false;
		wchar_t ani[MAX_PATH];
		wcsncpy_s( ani, mdlPath, _TRUNCATE );
		const size_t len = wcslen( ani );
		if ( len > 4 )
			wcscpy_s( ani + len - 4, MAX_PATH - ( len - 4 ), L".ani" );
		m_haveAni = L::ReadFile( ani, m_ani );
		const int nb = L::I32( m_mdl, 0x9C ), bi = L::I32( m_mdl, 0xA0 );
		if ( nb <= 0 || nb > 256 || bi <= 0 || (size_t)( bi + nb * 216 ) > m_mdl.size() )
			return false;
		m_bones.resize( nb );
		for ( int i = 0; i < nb; ++i )
		{
			const int o = bi + i * 216;
			Bone& b = m_bones[i];
			b.parent = L::I32( m_mdl, o + 4 );
			const char* name = L::Str( m_mdl, o + L::I32( m_mdl, o ) );
			for ( int k = 0; k < kAnimBones; ++k )
				if ( name && _stricmp( name, AnimBoneName( k ) ) == 0 )
					b.id = k;
			b.base.x = L::F32( m_mdl, o + 44 );
			b.base.y = L::F32( m_mdl, o + 48 );
			b.base.z = L::F32( m_mdl, o + 52 );
			b.base.w = L::F32( m_mdl, o + 56 );
			for ( int k = 0; k < 3; ++k )
			{
				b.pos[k] = L::F32( m_mdl, o + 32 + 4 * k );
				b.rot[k] = L::F32( m_mdl, o + 60 + 4 * k );
				b.posscale[k] = L::F32( m_mdl, o + 72 + 4 * k );
				b.rotscale[k] = L::F32( m_mdl, o + 84 + 4 * k );
			}
		}
		m_leg = 0.0f;
		for ( const Bone& b : m_bones )
			if ( b.id == kAbLCalf || b.id == kAbLFoot )
				m_leg += sqrtf( b.pos[0] * b.pos[0] + b.pos[1] * b.pos[1] + b.pos[2] * b.pos[2] );
		m_blocks.clear();
		const int nblk = L::I32( m_mdl, 0x160 ), blki = L::I32( m_mdl, 0x164 );
		for ( int k = 0; k < nblk && k < 1024; ++k )
			m_blocks.push_back( L::I32( m_mdl, blki + 8 * k ) );
		return m_leg > 10.0f;
	}

	bool Read( const char* name, const AnimSkeleton& sk, BodyClip& clip ) const
	{
		using L = LegAnimator;
		clip = BodyClip();
		const int na = L::I32( m_mdl, 0xB4 ), ai = L::I32( m_mdl, 0xB8 );
		for ( int i = 0; i < na && i < 4096; ++i )
		{
			const long long o = ai + (long long)i * 100;
			const char* n = L::Str( m_mdl, o + L::I32( m_mdl, o + 4 ) );
			if ( !n || _stricmp( n, name ) != 0 )
				continue;
			const float fps = L::F32( m_mdl, o + 8 );
			const int frames = L::I32( m_mdl, o + 16 );
			const int nmov = L::I32( m_mdl, o + 20 ), movi = L::I32( m_mdl, o + 24 );
			const int blk = L::I32( m_mdl, o + 52 ), aidx = L::I32( m_mdl, o + 56 );
			if ( frames <= 0 || frames > 2000 || fps <= 0.0f )
				return false;
			const std::vector<unsigned char>* buf = &m_mdl;
			long long at = o + aidx;
			if ( blk != 0 )
			{
				if ( !m_haveAni || blk < 0 || blk >= (int)m_blocks.size() )
					return false;
				buf = &m_ani;
				at = (long long)m_blocks[blk] + aidx;
			}
			const float size = sk.LegLength() / m_leg;
			clip.fps = fps;
			if ( nmov > 0 )
			{
				clip.speed = L::F32( m_mdl, o + movi + 8 ) * size;
				clip.dirDeg = atan2f( L::F32( m_mdl, o + movi + 36 ), L::F32( m_mdl, o + movi + 32 ) ) * 57.2957795f;
			}
			clip.pose.resize( frames );
			for ( int f = 0; f < frames; ++f )
				if ( !Frame( *buf, at, f, sk, size, clip.pose[f] ) )
					return false;
			clip.frames = frames;
			return true;
		}
		return false;
	}

private:
	struct Bone
	{
		int parent = -1, id = -1;
		AnimQuat base;
		float pos[3] = {}, rot[3] = {}, posscale[3] = {}, rotscale[3] = {};
	};

	static float Half( unsigned int h )
	{
		const int e = ( h >> 10 ) & 31, m = h & 1023;
		const float v = e == 0 ? m / 16777216.0f : ldexpf( 1.0f + m / 1024.0f, e - 15 );
		return h & 0x8000 ? -v : v;
	}

	bool Frame( const std::vector<unsigned char>& d, long long at, int frame, const AnimSkeleton& sk, float size,
				BodyPose& out ) const
	{
		using L = LegAnimator;
		const int nb = (int)m_bones.size();
		std::vector<AnimQuat> q( nb );
		std::vector<float> p( nb * 3 );
		for ( int i = 0; i < nb; ++i )
		{
			q[i] = m_bones[i].base;
			for ( int k = 0; k < 3; ++k )
				p[i * 3 + k] = m_bones[i].pos[k];
		}
		for ( int guard = 0; ; ++guard )
		{
			if ( guard >= 512 || at < 0 || (size_t)at + 4 > d.size() )
				return false;
			const int bone = d[(size_t)at], fl = d[(size_t)at + 1];
			const int next = L::I16( d, at + 2 );
			if ( bone < nb )
			{
				const Bone& b = m_bones[bone];
				long long v = at + 4;
				if ( fl & 0x02 )
				{
					const unsigned int x = L::U16( d, v ), y = L::U16( d, v + 2 ), zw = L::U16( d, v + 4 );
					AnimQuat r;
					r.x = ( (int)x - 32768 ) / 32768.0f;
					r.y = ( (int)y - 32768 ) / 32768.0f;
					r.z = ( (int)( zw & 0x7FFF ) - 16384 ) / 16384.0f;
					const float w = 1.0f - r.x * r.x - r.y * r.y - r.z * r.z;
					r.w = ( w > 0.0f ? sqrtf( w ) : 0.0f ) * ( zw & 0x8000 ? -1.0f : 1.0f );
					q[bone] = r;
					v += 6;
				}
				else if ( fl & 0x20 )
				{
					if ( (size_t)v + 8 > d.size() )
						return false;
					unsigned long long u = 0;
					memcpy( &u, &d[(size_t)v], 8 );
					AnimQuat r;
					r.x = ( (long long)( u & 0x1FFFFF ) - 1048576 ) / 1048576.5f;
					r.y = ( (long long)( ( u >> 21 ) & 0x1FFFFF ) - 1048576 ) / 1048576.5f;
					r.z = ( (long long)( ( u >> 42 ) & 0x1FFFFF ) - 1048576 ) / 1048576.5f;
					const float w = 1.0f - r.x * r.x - r.y * r.y - r.z * r.z;
					r.w = ( w > 0.0f ? sqrtf( w ) : 0.0f ) * ( u >> 63 ? -1.0f : 1.0f );
					q[bone] = r;
					v += 8;
				}
				else if ( fl & 0x08 )
				{
					float e[3];
					for ( int k = 0; k < 3; ++k )
					{
						const int off = L::I16( d, v + 2 * k );
						const float a = off ? L::AnimValue( d, v + off, frame, b.rotscale[k] ) : 0.0f;
						e[k] = ( fl & 0x10 ) ? a : a + b.rot[k];
					}
					q[bone] = L::EulerToQuat( e );
					v += 6;
				}
				if ( fl & 0x01 )
				{
					for ( int k = 0; k < 3; ++k )
						p[bone * 3 + k] = Half( L::U16( d, v + 2 * k ) );
				}
				else if ( fl & 0x04 )
				{
					for ( int k = 0; k < 3; ++k )
					{
						const int off = L::I16( d, v + 2 * k );
						const float a = off ? L::AnimValue( d, v + off, frame, b.posscale[k] ) : 0.0f;
						p[bone * 3 + k] = ( fl & 0x10 ) ? a : a + b.pos[k];
					}
				}
			}
			if ( next == 0 )
				break;
			at += next;
		}
		// Down the tree, then from the clip's space (forward +x) to the character's.
		bool have[kAnimBones] = {};
		AnimQuat own[kAnimBones];
		const AnimQuat turn = QAxis( 0.0f, 0.0f, 1.0f, -1.57079633f );
		for ( int i = 0; i < nb; ++i )
		{
			const int par = m_bones[i].parent;
			if ( par >= 0 && par < i )
			{
				float r[3];
				QTurn( q[par], &p[i * 3], r );
				for ( int k = 0; k < 3; ++k )
					p[i * 3 + k] = p[par * 3 + k] + r[k];
				q[i] = QMul( q[par], q[i] );
			}
			const int id = m_bones[i].id;
			if ( id < 0 )
				continue;
			have[id] = true;
			own[id] = QMul( turn, q[i] );
			if ( id == kAbPelvis )
			{
				out.hip[0] = p[i * 3 + 1] * size;
				out.hip[1] = -p[i * 3] * size;
				out.hip[2] = p[i * 3 + 2] * size;
			}
		}
		for ( int k = 0; k < kAnimBones; ++k )
			if ( have[k] )
				out.q[k] = own[k];
			else      // carried by its parent
				out.q[k] = k ? QMul( QMul( out.q[AnimBoneParent( k )], QInv( sk.bind[AnimBoneParent( k )] ) ),
									 sk.bind[k] )
							 : sk.bind[0];
		return have[kAbPelvis] && have[kAbLThigh] && have[kAbRThigh];
	}

	std::vector<unsigned char> m_mdl, m_ani;
	bool m_haveAni = false;
	std::vector<Bone> m_bones;
	std::vector<int> m_blocks;
	float m_leg = 0.0f;
};

// sinvr_anims.bin (tools/animations/export_clips.py has the layout).
class ModClips
{
public:
	bool Open( const wchar_t* path )
	{
		using L = LegAnimator;
		m_clips.clear();
		m_bones.clear();
		if ( !L::ReadFile( path, m_data ) || m_data.size() < 12 || memcmp( m_data.data(), "SVA1", 4 ) != 0 )
			return false;
		const int nb = L::I32( m_data, 4 ), nc = L::I32( m_data, 8 );
		if ( nb <= 0 || nb > 64 || nc < 0 || nc > 256 )
			return false;
		size_t at = 12;
		for ( int i = 0; i < nb; ++i, at += 36 )
		{
			if ( at + 36 > m_data.size() )
				return false;
			Bone b;
			memcpy( b.name, &m_data[at], 24 );
			b.name[23] = 0;
			for ( int k = 0; k < 3; ++k )
				b.at[k] = L::F32( m_data, at + 24 + 4 * k );
			m_bones.push_back( b );
		}
		for ( int i = 0; i < nc; ++i )
		{
			if ( at + 52 > m_data.size() )
				return false;
			Entry e;
			memcpy( e.name, &m_data[at], 40 );
			e.name[39] = 0;
			e.frames = L::I32( m_data, at + 40 );
			e.fps = L::F32( m_data, at + 44 );
			e.speed = L::F32( m_data, at + 48 );
			e.at = at + 52;
			if ( e.frames <= 0 || e.frames > 4000 || !( e.fps > 0.0f ) )
				return false;
			at = e.at + (size_t)e.frames * ( 12 + 8 * nb );
			if ( at > m_data.size() )
				return false;
			m_clips.push_back( e );
		}
		return true;
	}
	size_t Count() const { return m_clips.size(); }

	bool Read( const char* name, const AnimSkeleton& sk, BodyClip& clip ) const
	{
		using L = LegAnimator;
		clip = BodyClip();
		const Entry* e = nullptr;
		for ( const Entry& c : m_clips )
			if ( _stricmp( c.name, name ) == 0 )
				e = &c;
		static const char* const src[kAnimBones] = {
			"Hips", "Spine", "Spine1", "Spine2", "Spine2", "Neck", "Head",
			"LeftShoulder", "LeftArm", "LeftForeArm", "LeftHand", "LeftUpLeg", "LeftLeg", "LeftFoot", "LeftToeBase",
			"RightShoulder", "RightArm", "RightForeArm", "RightHand", "RightUpLeg", "RightLeg", "RightFoot",
			"RightToeBase" };
		int from[kAnimBones];
		for ( int k = 0; k < kAnimBones; ++k )
			if ( ( from[k] = Find( src[k] ) ) < 0 )
				return false;
		const float leg = Gap( from[kAbLThigh], from[kAbLCalf] ) + Gap( from[kAbLCalf], from[kAbLFoot] );
		if ( !e || leg < 0.1f )
			return false;
		// The rig rests in a T, the game's characters with their arms down: each limb
		// is first turned to where the rig's was.
		AnimQuat rest[kAnimBones];
		for ( int k = 0; k < kAnimBones; ++k )
		{
			rest[k] = sk.bind[k];
			int c = -1, cs = -1;
			if ( ( k >= kAbLUpperArm && k <= kAbLForearm ) || ( k >= kAbRUpperArm && k <= kAbRForearm ) ||
				 k == kAbLThigh || k == kAbLCalf || k == kAbRThigh || k == kAbRCalf )
			{
				c = k + 1;
				cs = from[k + 1];
			}
			if ( c < 0 || !sk.have[c] || !sk.have[k] )
				continue;
			float a[3], b[3];
			for ( int r = 0; r < 3; ++r )
			{
				a[r] = sk.at[c][r] - sk.at[k][r];
				b[r] = m_bones[cs].at[r] - m_bones[from[k]].at[r];
			}
			rest[k] = QMul( QBetween( a, b ), sk.bind[k] );
			if ( k == kAbLForearm || k == kAbRForearm )     // the hand goes with it
				rest[k + 1] = QMul( QBetween( a, b ), sk.bind[k + 1] );
		}
		const int hand[2] = { kAbLHand, kAbRHand }, fore[2] = { kAbLForearm, kAbRForearm };
		for ( int s = 0; s < 2; ++s )
			rest[hand[s]] = QMul( QMul( rest[fore[s]], QInv( sk.bind[fore[s]] ) ), sk.bind[hand[s]] );

		const float size = sk.LegLength() / leg;
		const int nb = (int)m_bones.size();
		clip.fps = e->fps;
		clip.speed = e->speed * size;
		clip.pose.resize( e->frames );
		for ( int f = 0; f < e->frames; ++f )
		{
			const size_t o = e->at + (size_t)f * ( 12 + 8 * nb );
			BodyPose& p = clip.pose[f];
			for ( int k = 0; k < 3; ++k )
				p.hip[k] = L::F32( m_data, o + 4 * k ) * size;
			for ( int k = 0; k < kAnimBones; ++k )
			{
				const size_t v = o + 12 + 8 * from[k];
				AnimQuat d;
				d.x = L::I16( m_data, v ) / 32767.0f;
				d.y = L::I16( m_data, v + 2 ) / 32767.0f;
				d.z = L::I16( m_data, v + 4 ) / 32767.0f;
				d.w = L::I16( m_data, v + 6 ) / 32767.0f;
				p.q[k] = QMul( d, rest[k] );
			}
		}
		clip.frames = e->frames;
		return true;
	}

private:
	struct Bone { char name[24]; float at[3]; };
	struct Entry { char name[40]; int frames; float fps, speed; size_t at; };
	int Find( const char* n ) const
	{
		for ( size_t i = 0; i < m_bones.size(); ++i )
			if ( _stricmp( m_bones[i].name, n ) == 0 )
				return (int)i;
		return -1;
	}
	float Gap( int a, int b ) const
	{
		const float x = m_bones[a].at[0] - m_bones[b].at[0], y = m_bones[a].at[1] - m_bones[b].at[1],
					z = m_bones[a].at[2] - m_bones[b].at[2];
		return sqrtf( x * x + y * y + z * z );
	}
	std::vector<unsigned char> m_data;
	std::vector<Bone> m_bones;
	std::vector<Entry> m_clips;
};

// ---- WHICH CLIP, WHEN -------------------------------------------------------------

struct BodyAnimInput
{
	float dt = 0.0f;
	float velocity[3] = { 0.0f, 0.0f, 0.0f };   // u/s, world
	float yaw = 0.0f;            // where the character faces, world degrees
	bool onGround = true;
	bool onLadder = false;
	float crouch = 0.0f;         // 0 standing .. 1 down
	bool armed = false;          // something in the hands: the arms are not swung
	float aim = 0.0f;            // 0 the gun lowered .. 1 pointed
	float hold = 1.0f;           // armed: how much of the stance both hands need (a lowered pistol: 0)
	float pitch = 0.0f;          // where it points or looks, + down, degrees
	float twist = 0.0f;          // and how far off the way the body faces, + left
	bool leftHanded = false;     // stances are for the right hand; this mirrors them
};

class BodyAnimator
{
public:
	bool Loaded() const { return m_loaded; }
	const char* FailReason() const { return m_fail; }
	void Unload() { m_loaded = false; }
	const AnimQuat& HeadBind() const { return m_sk.bind[kAbHead]; }

	// `humans`: male_shared.mdl or female_shared.mdl. `jumper`: a model with the
	// jump_holding clips (sintekgrunt_anims.mdl). `extra`: sinvr_anims.bin. The last
	// two may be missing.
	bool Load( const wchar_t* humans, const wchar_t* jumper, const wchar_t* extra, bool female,
			   const AnimSkeleton& sk )
	{
		m_loaded = false;
		m_fail[0] = 0;
		m_sk = sk;
		StudioClips game, jump;
		ModClips mod;
		if ( !sk.valid )
			return Fail( "this character's skeleton is not one the animations fit" );
		if ( !game.Open( humans ) )
			return Fail( "the game's shared animations were not found" );
		static const char* const dirs[8] = { "N", "NW", "W", "SW", "S", "SE", "E", "NE" };   // 45 degrees apart, leftwards
		static const char* const sets[3] = { "a_Walk", "a_Run", "a_Crouch_walk" };
		for ( int s = 0; s < 3; ++s )
			for ( int d = 0; d < 8; ++d )
			{
				char name[64];
				_snprintf_s( name, sizeof( name ), _TRUNCATE, "%s%s", sets[s], dirs[d] );
				if ( !game.Read( name, sk, m_move[s][d] ) )
					return Fail( name );
				m_move[s][d].offset = -StepPhase( m_move[s][d], d );
			}
		if ( !game.Read( "@idle_subtle", sk, m_idle ) || !game.Read( "@Idle_SMG1_Aim", sk, m_idleAim ) ||
			 !game.Read( "@Crouch_idleD", sk, m_down ) || !game.Read( "@crouch_aim_smg1", sk, m_downAim ) )
			return Fail( "an idle animation is missing" );
		m_haveJump = jump.Open( jumper ) && jump.Read( "@jump_holding_jump", sk, m_jump ) &&
					 jump.Read( "@jump_holding_glide", sk, m_glide ) && jump.Read( "@jump_holding_land", sk, m_land );
		m_haveMod = mod.Open( extra );
		m_charge = m_climb = BodyClip();
		if ( m_haveMod )
		{
			BodyClip c;
			if ( female && mod.Read( "Walking_Woman", sk, c ) )
				Replace( m_move[0][0], c );
			if ( mod.Read( "Running", sk, c ) )
			{
				const BodyClip own = m_move[1][0];
				Replace( m_move[1][0], c );
				// A woman keeps the game's own run from the hips up; the long stride
				// under it is what keeps the feet from sliding at the player's speed.
				if ( female )
					UpperFrom( m_move[1][0], own );
			}
			if ( mod.Read( "Rifle_Charge_inplace", sk, m_charge ) )
				m_charge.offset = -StepPhase( m_charge, 0 );
			if ( mod.Read( "Fast_Ladder_Climb", sk, m_climb ) )
				CentreClimb();
		}
		for ( BodyClip* c : { &m_idleAim, &m_downAim, &m_down, &m_jump, &m_glide, &m_land } )
			Mirrored( *c, c == &m_idleAim ? m_mirror[0] : c == &m_downAim ? m_mirror[1] : c == &m_down ? m_mirror[2]
						  : c == &m_jump ? m_mirror[3] : c == &m_glide ? m_mirror[4] : m_mirror[5] );
		m_speed = m_going = m_running = m_low = m_air = m_ladder = m_aim = 0.0f;
		m_airTime = 0.0f;
		m_landTime = 10.0f;
		m_wasUp = false;
		m_started = false;
		m_female = female;
		m_loaded = true;
		Log( "animation: %s character | walk %.0f u/s, run %.0f, crouched %.0f | jump %s | sinvr_anims.bin %s (%d clips)",
			 female ? "female" : "male", m_move[0][0].speed, m_move[1][0].speed, m_move[2][0].speed,
			 m_haveJump ? "yes" : "none", m_haveMod ? "yes" : "not found", (int)mod.Count() );
		return true;
	}

	const BodyPose& Update( const BodyAnimInput& in )
	{
		if ( !m_loaded )
			return m_out;
		const float dt = in.dt > 0.0f && in.dt < 0.25f ? in.dt : 0.0f;
		const float yr = in.yaw * 0.01745329252f, cy = cosf( yr ), sy = sinf( yr );
		float fwd = in.velocity[0] * cy + in.velocity[1] * sy;
		float left = -in.velocity[0] * sy + in.velocity[1] * cy;
		float speed = sqrtf( fwd * fwd + left * left );
		if ( speed > 900.0f )      // a teleport
			speed = fwd = left = 0.0f;
		float turned = in.yaw - m_yaw;
		turned -= 360.0f * floorf( ( turned + 180.0f ) / 360.0f );
		m_yaw = in.yaw;
		m_clock += dt;

		m_speed = Follow( m_speed, speed, dt, 0.08f );
		if ( speed > 8.0f )
		{
			const float a = atan2f( left, fwd ) * 57.2957795f;
			float d = a - m_dir;
			d -= 360.0f * floorf( ( d + 180.0f ) / 360.0f );
			m_dir += d * ( m_going < 0.1f ? 1.0f : Share( dt, 0.09f ) );
			m_dir -= 360.0f * floorf( ( m_dir + 180.0f ) / 360.0f );
		}
		// Turning on the spot takes steps.
		m_turning = Follow( m_turning, dt > 0.0f ? fabsf( turned ) / dt : 0.0f, dt, 0.12f );
		const float onSpot = Clamp01( ( m_turning - 50.0f ) / 120.0f ) * 0.55f;
		const float going = Clamp01( ( m_speed - 8.0f ) / 30.0f );
		m_going = Follow( m_going, going > onSpot ? going : onSpot, dt, 0.09f );
		m_low = Follow( m_low, Clamp01( in.crouch ), dt, 0.05f );
		m_aim = Follow( m_aim, in.armed ? Clamp01( in.aim ) : 0.0f, dt, 0.08f );
		m_armed = Follow( m_armed, in.armed ? Clamp01( in.hold ) : 0.0f, dt, 0.12f );
		const float walkSpeed = m_move[0][0].speed, runSpeed = m_move[1][0].speed;
		const float back = fabsf( m_dir ) > 100.0f ? 0.6f : 1.0f;     // nobody sprints backwards
		m_running = Follow( m_running, back * Clamp01( ( m_speed - walkSpeed * 1.4f ) / ( ( runSpeed - walkSpeed ) * 0.6f ) ),
							dt, 0.12f );

		// The steps, all in one phase so that they blend.
		const float w[3] = { ( 1.0f - m_running ) * ( 1.0f - m_low ), m_running * ( 1.0f - m_low ), m_low };
		float at = m_dir / 45.0f;
		at = at < 0.0f ? at + 8.0f : at;
		const int a = (int)at % 8, b = ( a + 1 ) % 8;
		const float t = at - floorf( at );
		float clipSpeed = 0.0f, clipLen = 0.0f;
		for ( int s = 0; s < 3; ++s )
		{
			clipSpeed += w[s] * Mix( m_move[s][a].speed, m_move[s][b].speed, t );
			clipLen += w[s] * Mix( m_move[s][a].Length(), m_move[s][b].Length(), t );
		}
		if ( clipSpeed > 1.0f && clipLen > 0.05f )
		{
			float rate = m_speed / clipSpeed;
			rate = rate < 0.75f ? 0.75f : rate > 1.55f ? 1.55f : rate;
			m_phase += dt * rate / clipLen;
			m_phase -= floorf( m_phase );
		}

		// Standing or crouching, relaxed or ready.
		BodyPose p, q;
		const int hand = in.leftHanded ? 1 : 0;
		const float ready = m_aim > 0.35f * m_armed ? m_aim : 0.35f * m_armed;
		Still( m_idle, p );
		Still( hand ? m_mirror[0] : m_idleAim, q );
		p.Blend( q, ready );
		if ( m_low > 0.001f )
		{
			BodyPose d;
			Still( hand ? m_mirror[2] : m_down, d );
			Still( hand ? m_mirror[1] : m_downAim, q );
			d.Blend( q, m_armed );
			p.Blend( d, Ease( m_low ) );
		}
		if ( m_going > 0.001f )
		{
			BodyPose g;
			float sum = 0.0f;
			for ( int s = 0; s < 3; ++s )
			{
				if ( w[s] < 0.001f )
					continue;
				BodyPose c, d;
				m_move[s][a].Loop( m_phase, c );
				if ( s == 1 && a == 0 && m_charge.Ok() && m_armed > 0.001f )
				{
					m_charge.Loop( m_phase, d );
					c.Blend( d, m_armed * ( m_female ? 0.45f : 1.0f ) );   // it stoops
				}
				m_move[s][b].Loop( m_phase, d );
				if ( s == 1 && b == 0 && m_charge.Ok() && m_armed > 0.001f )
				{
					BodyPose e;
					m_charge.Loop( m_phase, e );
					d.Blend( e, m_armed * ( m_female ? 0.45f : 1.0f ) );
				}
				c.Blend( d, t );
				sum += w[s];
				if ( sum <= w[s] )
					g = c;
				else
					g.Blend( c, w[s] / sum );
			}
			p.Blend( g, Ease( m_going ) );
		}

		// Off the ground. A step down a kerb is not a jump.
		m_airTime = in.onGround || in.onLadder ? 0.0f : m_airTime + dt;
		const bool rising = in.velocity[2] > 90.0f;
		const bool up = m_airTime > ( rising ? 0.0f : 0.14f );
		if ( up && !m_wasUp )
			m_jumpTime = rising ? 0.0f : 10.0f;
		if ( !up && m_wasUp )
		{
			m_landTime = 0.0f;
			m_landHard = Clamp01( ( m_fall - 120.0f ) / 330.0f );
		}
		m_wasUp = up;
		m_fall = up ? ( -in.velocity[2] > 0.0f ? -in.velocity[2] : 0.0f ) : m_fall;
		m_jumpTime += dt;
		m_landTime += dt;
		m_air = Follow( m_air, up ? 1.0f : 0.0f, dt, up ? 0.06f : 0.07f );
		if ( m_haveJump && m_air > 0.001f )
		{
			// A short hop's worth of knees, then hanging.
			const BodyClip& j = hand ? m_mirror[3] : m_jump;
			j.At( Clamp01( m_jumpTime / j.Length() ), q );
			BodyPose g;
			Still( hand ? m_mirror[4] : m_glide, g );
			q.Blend( g, Ease( Clamp01( ( m_jumpTime - 0.15f ) / 0.35f ) ) );
			q.hip[2] = Mix( q.hip[2], p.hip[2], 0.5f );
			p.Blend( q, Ease( m_air ) * ( 1.0f - 0.5f * m_low ) );
		}
		if ( m_haveJump && m_landTime < 0.45f )
		{
			// The knees take it: as far down as the fall was fast, less on the move.
			const BodyClip& l = hand ? m_mirror[5] : m_land;
			const float s = m_landTime / 0.45f;
			l.At( 0.35f + 0.65f * s, q );
			const float in2 = Clamp01( m_landTime / 0.07f );
			p.Blend( q, in2 * ( 1.0f - Ease( s ) ) * ( 0.25f + 0.6f * m_landHard ) * ( 1.0f - 0.6f * m_going ) *
						( 1.0f - m_low ) );
		}
		m_ladder = Follow( m_ladder, in.onLadder ? 1.0f : 0.0f, dt, 0.08f );
		if ( m_climb.Ok() && m_ladder > 0.001f )
		{
			// The game climbs at 200 units a second, ten times round this clip: a blur.
			// So hand over hand keeps to a person's pace, true to the rungs only when slow.
			const float up = fabsf( in.velocity[2] );
			const float pace = m_climbPace * 1.85f * up / ( up + 75.0f );      // times round a second
			m_climbPhase += dt * ( in.velocity[2] < 0.0f ? -pace : pace );
			m_climbPhase -= floorf( m_climbPhase );
			m_climb.At( m_climbPhase, q );
			p.Blend( q, Ease( m_ladder ) );
		}

		// Looking and aiming: up and down from the waist up, and round. x is the
		// character's left, so + about it tips the front down.
		m_pitch = Follow( m_pitch, in.pitch < -70.0f ? -70.0f : in.pitch > 60.0f ? 60.0f : in.pitch, dt, 0.04f );
		m_twist = Follow( m_twist, in.twist < -70.0f ? -70.0f : in.twist > 70.0f ? 70.0f : in.twist, dt, 0.04f );
		const float bend = ( 0.35f + 0.45f * m_aim ) * ( 1.0f - m_ladder );
		p.Bend( 1.0f, 0.0f, 0.0f, m_pitch * bend * 0.01745329252f );
		p.Bend( 0.0f, 0.0f, 1.0f, m_twist * ( 1.0f - m_ladder ) * 0.01745329252f );
		if ( !m_started )
			m_started = true;
		m_out = p;
		return m_out;
	}

	const BodyPose& Pose() const { return m_out; }
	// On a ladder: how much, and how far in front of the body the hands take the rungs.
	float Ladder() const { return m_ladder; }
	float ClimbPace() const { return m_climbPace; }
	void SetClimbPace( float k ) { m_climbPace = k; }
	float ClimbReach() const { return m_climbReach; }
	bool FeetDown() const { return m_air < 0.5f && m_ladder < 0.5f; }
	float Going() const { return m_going; }
	void LogState() const
	{
		if ( m_loaded )
			Log( "animation: %.0f u/s towards %.0f | going %.2f run %.2f low %.2f air %.2f ladder %.2f aim %.2f", m_speed,
				 m_dir, m_going, m_running, m_low, m_air, m_ladder, m_aim );
		else
			Log( "animation: none -- %s", m_fail[0] ? m_fail : "not loaded" );
	}

private:
	static float Clamp01( float v ) { return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v; }
	static float Mix( float a, float b, float t ) { return a + ( b - a ) * t; }
	static float Ease( float t ) { return t * t * ( 3.0f - 2.0f * t ); }
	static float Share( float dt, float time ) { return 1.0f - expf( -dt / time ); }
	static float Follow( float v, float to, float dt, float time ) { return v + ( to - v ) * Share( dt, time ); }

	void Still( const BodyClip& c, BodyPose& out ) const
	{
		const float n = m_clock / c.Length();
		c.At( n - floorf( n ), out );
	}

	// Where in the cycle the left leg swings: what lines two walks up.
	float StepPhase( const BodyClip& c, int dir ) const
	{
		if ( c.frames < 3 )
			return 0.0f;
		const float along = dir * 0.785398163f;      // the way it goes, from forward, leftwards
		const float wx = sinf( along ), wy = -cosf( along );
		float re = 0.0f, im = 0.0f;
		for ( int f = 0; f < c.frames - 1; ++f )
		{
			float v[2] = {};
			for ( int s = 0; s < 2; ++s )
			{
				const int th = s ? kAbRThigh : kAbLThigh;
				for ( int part = 0; part < 2; ++part )
				{
					const int a = th + part;
					const float bone[3] = { m_sk.at[a + 1][0] - m_sk.at[a][0], m_sk.at[a + 1][1] - m_sk.at[a][1],
											m_sk.at[a + 1][2] - m_sk.at[a][2] };
					float r[3];
					QTurn( QMul( c.pose[f].q[a], QInv( m_sk.bind[a] ) ), bone, r );
					v[s] += r[0] * wx + r[1] * wy;
				}
			}
			const float ph = 6.28318531f * f / ( c.frames - 1 );
			re += ( v[0] - v[1] ) * cosf( ph );
			im += ( v[0] - v[1] ) * sinf( ph );
		}
		// The phase is ADDED to the clock, so this is minus where the swing peaks.
		return -atan2f( im, re ) / 6.28318531f;
	}
	// `slot` with the body above the legs from `own`, in step with it.
	static void UpperFrom( BodyClip& slot, const BodyClip& own )
	{
		for ( int f = 0; f < slot.frames; ++f )
		{
			BodyPose u;
			const float at = (float)f / (float)( slot.frames > 1 ? slot.frames - 1 : 1 ) - slot.offset;
			own.Loop( at - floorf( at ), u );
			for ( int k = 0; k < kAnimBones; ++k )
			{
				int r = k;       // up to the thigh or the pelvis
				while ( r > 0 && r != kAbLThigh && r != kAbRThigh )
					r = AnimBoneParent( r );
				if ( r != kAbLThigh && r != kAbRThigh )
					slot.pose[f].q[k] = u.q[k];
			}
		}
	}
	// The climb was recorded a good metre to one side of its own middle. Put it over
	// the player's feet, and measure how far off the ladder it wants to be.
	void CentreClimb()
	{
		float mid[2] = {}, low = 1e9f, reach = -1e9f;
		for ( const BodyPose& p : m_climb.pose )
			for ( int k = 0; k < 2; ++k )
				mid[k] += p.hip[k] / (float)m_climb.pose.size();
		for ( BodyPose& p : m_climb.pose )
		{
			p.hip[0] -= mid[0];
			p.hip[1] -= mid[1];
			float at[kAnimBones][3];
			for ( int k = 0; k < kAnimBones; ++k )
			{
				const int par = AnimBoneParent( k );
				if ( k == 0 || par < 0 )
				{
					memcpy( at[k], p.hip, sizeof( at[k] ) );
					continue;
				}
				const float bone[3] = { m_sk.at[k][0] - m_sk.at[par][0], m_sk.at[k][1] - m_sk.at[par][1],
										m_sk.at[k][2] - m_sk.at[par][2] };
				float r[3];
				QTurn( QMul( p.q[par], QInv( m_sk.bind[par] ) ), bone, r );
				for ( int j = 0; j < 3; ++j )
					at[k][j] = at[par][j] + r[j];
			}
			for ( int k : { kAbLFoot, kAbRFoot, kAbLToe, kAbRToe } )
				low = at[k][2] < low ? at[k][2] : low;
			for ( int k : { kAbLHand, kAbRHand } )
				reach = -at[k][1] > reach ? -at[k][1] : reach;     // it faces -y
		}
		for ( BodyPose& p : m_climb.pose )
			p.hip[2] -= low - 1.0f;
		// The wrist, and the palm beyond it, closed on the rung. That leaves the knees
		// just clear of it and the balls of the feet on it.
		m_climbReach = reach + 4.5f;
		Log( "animation: the climb was %.0f units aside and %.0f back; its hands reach %.0f", mid[0], mid[1], m_climbReach );
	}
	void Replace( BodyClip& slot, const BodyClip& with )
	{
		slot = with;
		slot.offset = -StepPhase( slot, 0 );
	}

	// The same clip the other way round.
	void Mirrored( const BodyClip& c, BodyClip& out ) const
	{
		out = c;
		for ( BodyPose& p : out.pose )
		{
			const BodyPose was = p;
			for ( int k = 0; k < kAnimBones; ++k )
			{
				const int m = AnimBoneMirror( k );
				// How the other side's bone is turned from rest, reflected in x.
				AnimQuat d = QMul( was.q[m], QInv( m_sk.bind[m] ) );
				d.y = -d.y;
				d.z = -d.z;
				p.q[k] = QMul( d, m_sk.bind[k] );
			}
			p.hip[0] = -was.hip[0];
		}
	}

	bool Fail( const char* why )
	{
		strncpy_s( m_fail, why, _TRUNCATE );
		LogError( "animation: the character cannot be animated -- %s", why );
		return false;
	}

	bool m_loaded = false, m_started = false, m_female = false;
	float m_climbReach = 16.0f;
	float m_climbPace = 1.0f;      // third_person_climb_pace
	char m_fail[96] = "";
	AnimSkeleton m_sk;
	BodyClip m_move[3][8];        // walk, run, crouched x forward, then round to the left
	BodyClip m_idle, m_idleAim, m_down, m_downAim, m_jump, m_glide, m_land, m_charge, m_climb;
	BodyClip m_mirror[6];
	bool m_haveJump = false, m_haveMod = false;

	BodyPose m_out;
	float m_clock = 0.0f, m_phase = 0.0f, m_climbPhase = 0.0f;
	float m_yaw = 0.0f, m_dir = 0.0f, m_speed = 0.0f, m_turning = 0.0f;
	float m_going = 0.0f, m_running = 0.0f, m_low = 0.0f, m_air = 0.0f, m_ladder = 0.0f, m_aim = 0.0f, m_armed = 0.0f;
	float m_pitch = 0.0f, m_twist = 0.0f;
	float m_airTime = 0.0f, m_jumpTime = 10.0f, m_landTime = 10.0f, m_landHard = 0.0f, m_fall = 0.0f;
	bool m_wasUp = false;
};

} // namespace sinvr
