// Drawing a game model ourselves: the first step towards a VR body.
//
// ---- WHAT THIS PROVES -----------------------------------------------------------
//
// SiN has a full model of Blade (models/characters/Blade/blade.mdl: 62 bones,
// the standard HL2 human skeleton, fingers included) but nothing in a level
// draws it, and no entity class the console can spawn uses it. The game's own
// client-side effects show another way in: they build a renderable of their
// own and hand it to the engine's model renderer (IVModelRender::DrawModel,
// VEngineModel012), which lights and draws it like any other model. This file
// does the same with Blade, standing in his bind pose in front of the player.
//
// If that works -- lit by the game, correct in both eyes, hidden behind walls --
// everything after it is a matter of which bones we write: Blade's gloved
// hands following the controllers, then a full body.
//
// ---- THE PARTS ------------------------------------------------------------------
//
//   LoadModel      IVEngineClient slot 13: loads blade.mdl client-side whether
//                  or not the map precached it. Checked by asking the model
//                  info interface for the loaded model's name.
//   BodyRenderable a hand-built object with the exact virtual layout of the
//                  2004 SDK's IClientUnknown and IClientRenderable -- the same
//                  interface versions SiN reports. Every method counts its
//                  calls, and SetupBones sanity-checks its arguments, so a
//                  layout mismatch shows up in the log rather than as garbage.
//   bind pose      read from the .mdl file on disk: each bone's poseToBone
//                  matrix, inverted, is that bone in model space.
//   the draw       IVModelRender::DrawModel is hooked. The first opaque model
//                  the engine draws in each eye's MAIN view -- the view whose
//                  camera sits at the eye, which rules out the 3D skybox and
//                  reflections -- is followed by Blade.
//
// Everything is behind body_proof (default 0) and every call into the engine
// is guarded: a fault turns the feature off for the session and says why.
#pragma once

#include <windows.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "stereo.h"
#include "soft_body.h"
#include "draw_probe.h"
#include "grip_pose.h"
#include "skeleton_fix.h"
#include "leg_anim.h"
#include "body_anim.h"
#include "../input/manual_reload.h"
#include "../sdk/source_interfaces.h"
#include "../sdk/hand_grab.h"
#include "grab_glow.h"
#include "../hooks/vtable_hook.h"
#include "../../common/log.h"

namespace sinvr {


// ---- SDK 2004 layouts, declaration order = vtable order -------------------------
class BodyHandleEntity
{
public:
	virtual ~BodyHandleEntity() {}
	virtual void SetRefEHandle( const void* handle ) = 0;
	virtual const void* GetRefEHandle() const = 0;
};

class BodyClientUnknown : public BodyHandleEntity
{
public:
	virtual void* GetCollideable() = 0;
	virtual void* GetClientNetworkable() = 0;
	virtual void* GetClientRenderable() = 0;
	virtual void* GetIClientEntity() = 0;
	virtual void* GetBaseEntity() = 0;
	virtual void* GetClientThinkable() = 0;
};

class BodyClientRenderable
{
public:
	virtual void* GetIClientUnknown() = 0;                                      //  0
	virtual const Vector& GetRenderOrigin() = 0;                                //  1
	virtual const QAngle& GetRenderAngles() = 0;                                //  2
	virtual bool ShouldDraw() = 0;                                              //  3
	virtual bool IsTransparent() = 0;                                           //  4
	virtual bool UsesFrameBufferTexture() = 0;                                  //  5
	virtual unsigned short GetShadowHandle() const = 0;                         //  6
	virtual unsigned short& RenderHandle() = 0;                                 //  7
	virtual const void* GetModel() const = 0;                                   //  8
	virtual int DrawModel( int flags ) = 0;                                     //  9
	virtual int GetBody() = 0;                                                  // 10
	virtual void ComputeFxBlend() = 0;                                          // 11
	virtual int GetFxBlend() = 0;                                               // 12
	virtual void GetColorModulation( float* color ) = 0;                        // 13
	virtual bool LODTest() = 0;                                                 // 14
	virtual bool SetupBones( Matrix3x4* out, int maxBones, int boneMask,
							 float currentTime ) = 0;                           // 15
	virtual void SetupWeights() = 0;                                            // 16
	virtual void DoAnimationEvents() = 0;                                       // 17
	virtual void* GetPVSNotifyInterface() = 0;                                  // 18
	virtual void GetRenderBounds( Vector& mins, Vector& maxs ) = 0;             // 19
	virtual void GetRenderBoundsWorldspace( Vector& mins, Vector& maxs ) = 0;   // 20
	virtual void GetShadowRenderBounds( Vector& mins, Vector& maxs, int type ) = 0; // 21
	virtual bool ShouldReceiveProjectedTextures( int flags ) = 0;              // 22
	virtual bool GetShadowCastDistance( float* dist, int type ) const = 0;      // 23
	virtual bool GetShadowCastDirection( Vector* dir, int type ) const = 0;     // 24
};

constexpr int kBodyMethodCount = 25;
constexpr int kBodyMaxBones = 128;
constexpr int kBodyMaxFlex = 1024;

inline const char* BodyMethodName( int i )
{
	static const char* const names[kBodyMethodCount] = {
		"GetIClientUnknown", "GetRenderOrigin", "GetRenderAngles", "ShouldDraw",
		"IsTransparent", "UsesFrameBufferTexture", "GetShadowHandle", "RenderHandle",
		"GetModel", "DrawModel", "GetBody", "ComputeFxBlend", "GetFxBlend",
		"GetColorModulation", "LODTest", "SetupBones", "SetupWeights",
		"DoAnimationEvents", "GetPVSNotifyInterface", "GetRenderBounds",
		"GetRenderBoundsWorldspace", "GetShadowRenderBounds",
		"ShouldReceiveProjectedTextures", "GetShadowCastDistance",
		"GetShadowCastDirection" };
	return ( i >= 0 && i < kBodyMethodCount ) ? names[i] : "?";
}

// Source's AngleMatrix: pitch, yaw, roll in degrees -> a 3x4 with the origin.
inline void BodyAngleMatrix( const QAngle& a, const Vector& o, Matrix3x4& out )
{
	const float d = 0.01745329252f;
	const float sy = sinf( a.y * d ), cy = cosf( a.y * d );
	const float sp = sinf( a.x * d ), cp = cosf( a.x * d );
	const float sr = sinf( a.z * d ), cr = cosf( a.z * d );
	out.m[0][0] = cp * cy;  out.m[1][0] = cp * sy;  out.m[2][0] = -sp;
	out.m[0][1] = sr * sp * cy + cr * -sy;  out.m[1][1] = sr * sp * sy + cr * cy;  out.m[2][1] = sr * cp;
	out.m[0][2] = cr * sp * cy + -sr * -sy; out.m[1][2] = cr * sp * sy + -sr * cy; out.m[2][2] = cr * cp;
	out.m[0][3] = o.x;  out.m[1][3] = o.y;  out.m[2][3] = o.z;
}

inline void BodyConcat( const Matrix3x4& a, const Matrix3x4& b, Matrix3x4& out )
{
	for ( int r = 0; r < 3; ++r )
	{
		for ( int c = 0; c < 3; ++c )
			out.m[r][c] = a.m[r][0] * b.m[0][c] + a.m[r][1] * b.m[1][c] + a.m[r][2] * b.m[2][c];
		out.m[r][3] = a.m[r][0] * b.m[0][3] + a.m[r][1] * b.m[1][3] + a.m[r][2] * b.m[2][3] + a.m[r][3];
	}
}

// Inverse of a rigid (rotation + translation) 3x4.
inline void BodyInvertRigid( const Matrix3x4& a, Matrix3x4& out )
{
	for ( int r = 0; r < 3; ++r )
		for ( int c = 0; c < 3; ++c )
			out.m[r][c] = a.m[c][r];
	for ( int r = 0; r < 3; ++r )
		out.m[r][3] = -( out.m[r][0] * a.m[0][3] + out.m[r][1] * a.m[1][3] + out.m[r][2] * a.m[2][3] );
}

class BodyRenderable : public BodyClientUnknown, public BodyClientRenderable
{
public:
	// ---- IClientUnknown --------------------------------------------------------
	void SetRefEHandle( const void* ) override {}
	const void* GetRefEHandle() const override { return &m_nullHandle; }
	void* GetCollideable() override { return nullptr; }
	void* GetClientNetworkable() override { return nullptr; }
	void* GetClientRenderable() override { return static_cast<BodyClientRenderable*>( this ); }
	void* GetIClientEntity() override { return nullptr; }
	void* GetBaseEntity() override { return nullptr; }
	void* GetClientThinkable() override { return nullptr; }

	// ---- IClientRenderable -----------------------------------------------------
	void* GetIClientUnknown() override { Count( 0 ); return static_cast<BodyClientUnknown*>( this ); }
	const Vector& GetRenderOrigin() override { Count( 1 ); return m_origin; }
	const QAngle& GetRenderAngles() override { Count( 2 ); return m_angles; }
	bool ShouldDraw() override { Count( 3 ); return true; }
	bool IsTransparent() override { Count( 4 ); return false; }
	bool UsesFrameBufferTexture() override { Count( 5 ); return false; }
	unsigned short GetShadowHandle() const override { Count( 6 ); return 0xFFFF; }
	unsigned short& RenderHandle() override { Count( 7 ); return m_renderHandle; }
	const void* GetModel() const override { Count( 8 ); return m_model; }
	int DrawModel( int ) override { Count( 9 ); return 0; }
	int GetBody() override { Count( 10 ); return 0; }
	void ComputeFxBlend() override { Count( 11 ); }
	int GetFxBlend() override { Count( 12 ); return 255; }
	void GetColorModulation( float* color ) override
	{
		Count( 13 );
		if ( color ) { color[0] = color[1] = color[2] = 1.0f; }
	}
	bool LODTest() override { Count( 14 ); return true; }
	bool SetupBones( Matrix3x4* out, int maxBones, int boneMask, float currentTime ) override
	{
		Count( 15 );
		if ( !m_sawSetupBones )
		{
			m_sawSetupBones = true;
			m_firstMaxBones = maxBones;
			m_firstBoneMask = boneMask;
			m_firstTime = currentTime;
		}
		m_lastTime = currentTime;
		// The arguments are the layout check: a renderable called through the
		// wrong slot would see a bone count that is not a bone count.
		if ( !out || maxBones < m_numBones || maxBones > 1024 )
		{
			++m_badSetupBones;
			return false;
		}
		memcpy( out, m_boneToWorld, sizeof( Matrix3x4 ) * m_numBones );
		// Moved joints (skeleton_fix.h): posed * inverse(movedBind) * originalBind.
		if ( m_fixCount )
			for ( int i = 0; i < m_numBones; ++i )
				if ( m_hasFix[i] )
					BodyConcat( m_boneToWorld[i], m_fix[i], out[i] );
		return true;
	}
	void SetupWeights() override { Count( 16 ); }
	void DoAnimationEvents() override { Count( 17 ); }
	void* GetPVSNotifyInterface() override { Count( 18 ); return nullptr; }
	void GetRenderBounds( Vector& mins, Vector& maxs ) override
	{
		Count( 19 );
		mins = { -32.0f, -32.0f, -4.0f };
		maxs = { 32.0f, 32.0f, 84.0f };
	}
	void GetRenderBoundsWorldspace( Vector& mins, Vector& maxs ) override
	{
		Count( 20 );
		mins = { m_origin.x - 48.0f, m_origin.y - 48.0f, m_origin.z - 4.0f };
		maxs = { m_origin.x + 48.0f, m_origin.y + 48.0f, m_origin.z + 84.0f };
	}
	void GetShadowRenderBounds( Vector& mins, Vector& maxs, int ) override
	{
		Count( 21 );
		GetRenderBounds( mins, maxs );
	}
	bool ShouldReceiveProjectedTextures( int ) override { Count( 22 ); return true; }
	bool GetShadowCastDistance( float*, int ) const override { Count( 23 ); return false; }
	bool GetShadowCastDirection( Vector*, int ) const override { Count( 24 ); return false; }

	// ---- ours ------------------------------------------------------------------
	void SetModel( const void* model ) { m_model = model; }
	const void* Model() const { return m_model; }

	// Bind pose, model space, from the file. False if it could not be read.
	bool LoadBindPose( const char* mdlPath )
	{
		FILE* f = nullptr;
		if ( fopen_s( &f, mdlPath, "rb" ) != 0 || !f )
			return false;
		fseek( f, 0, SEEK_END );
		const long size = ftell( f );
		fseek( f, 0, SEEK_SET );
		if ( size < 0x200 || size > 64 * 1024 * 1024 )
		{
			fclose( f );
			return false;
		}
		unsigned char* data = (unsigned char*)malloc( (size_t)size );
		const bool ok = data && fread( data, 1, (size_t)size, f ) == (size_t)size;
		fclose( f );
		if ( !ok || memcmp( data, "IDST", 4 ) != 0 || *(int*)( data + 4 ) != 44 )
		{
			free( data );
			return false;
		}

		// studiohdr_t v44: numbones at 0x9C, boneindex at 0xA0; mstudiobone_t is
		// 216 bytes with poseToBone at +96 (2004 SDK studio.h).
		const int numBones = *(int*)( data + 0x9C );
		const int boneIndex = *(int*)( data + 0xA0 );
		if ( numBones <= 0 || numBones > kBodyMaxBones ||
			 boneIndex <= 0 || boneIndex + numBones * 216 > size )
		{
			free( data );
			return false;
		}
		for ( int i = 0; i < numBones; ++i )
		{
			const unsigned char* bone = data + boneIndex + i * 216;
			Matrix3x4 poseToBone;
			memcpy( &poseToBone, bone + 96, sizeof( poseToBone ) );
			BodyInvertRigid( poseToBone, m_boneToModel[i] );

			const int nameOffset = *(const int*)bone;
			const long nameAt = (long)( boneIndex + i * 216 ) + nameOffset;
			m_boneName[i][0] = 0;
			if ( nameAt > 0 && nameAt < size )
			{
				int n = 0;
				while ( nameAt + n < size && data[nameAt + n] && n < (int)sizeof( m_boneName[i] ) - 1 )
				{
					m_boneName[i][n] = (char)data[nameAt + n];
					++n;
				}
				m_boneName[i][n] = 0;
			}
			m_parent[i] = *(const int*)( bone + 4 );
		}
		m_numBones = numBones;
		m_numFlex = *(int*)( data + 0x104 );
		free( data );
		memcpy( m_bindOrig, m_boneToModel, sizeof( Matrix3x4 ) * numBones );
		memset( m_hasFix, 0, sizeof( m_hasFix ) );
		m_fixCount = 0;
		memset( m_haveRef, 0, sizeof( m_haveRef ) );
		ClassifyBones();
		return true;
	}

	// ---- FINGERS THAT REST DIFFERENTLY ------------------------------------------
	//
	// Every grip and the curl are turns from BLADE's rest pose. Viktor shares it;
	// Jessica and Elexis were modelled with their fingers straighter and spread
	// (up to 50 degrees apart, 2026-12-24), so the same turns left their hands
	// open on the gun. The hand bones' axes do agree, and so do the knuckles
	// within half a unit: their finger joints start from Blade's rotation, on
	// their own offsets. `ref` is Blade's skeleton, read from blade.mdl.
	int UseRestFingersOf( const BodyRenderable& ref )
	{
		int n = 0;
		for ( int i = 0; i < m_numBones; ++i )
		{
			m_haveRef[i] = false;
			if ( m_fingerOf[i] < 0 )
				continue;
			for ( int j = 0; j < ref.m_numBones; ++j )
			{
				const int p = ref.m_parent[j];
				if ( p < 0 || _stricmp( m_boneName[i], ref.m_boneName[j] ) != 0 )
					continue;
				Matrix3x4 pInv;
				BodyInvertRigid( ref.m_boneToModel[p], pInv );
				BodyConcat( pInv, ref.m_boneToModel[j], m_refLocal[i] );
				m_haveRef[i] = true;
				++n;
				break;
			}
		}
		return n;
	}

	// A bone in its parent's space at rest (fingers: see above).
	void RestLocal( int i, Matrix3x4& local ) const
	{
		Matrix3x4 pInv;
		BodyInvertRigid( m_boneToModel[m_parent[i]], pInv );
		BodyConcat( pInv, m_boneToModel[i], local );
		if ( m_haveRef[i] )
			for ( int r = 0; r < 3; ++r )
				for ( int c = 0; c < 3; ++c )
					local.m[r][c] = m_refLocal[i].m[r][c];
	}
	int Riders() const
	{
		int n = 0;
		for ( int i = 0; i < m_numBones; ++i )
			n += m_rides[i] ? 1 : 0;
		return n;
	}

	// ---- HANDS ONLY -----------------------------------------------------------
	//
	// Blade is one mesh, but every vertex follows a bone. Keep the forearms,
	// hands and fingers; shrink every other bone to a single point, and the
	// geometry on it collapses to that point and draws nothing.
	//
	// Two points, not one per bone: the right upper arm goes to the RIGHT elbow
	// and everything else to the LEFT. With only two, every collapsed triangle
	// lies on the line between them -- no area, nothing drawn -- while the
	// vertices blended between upper arm and forearm close neatly at the elbow.
	void SetHandsOnly( bool on ) { m_handsOnly = on; }
	bool HandsOnly() const { return m_handsOnly; }
	int KeptBones() const
	{
		int n = 0;
		for ( int i = 0; i < m_numBones; ++i )
			n += m_keep[i] ? 1 : 0;
		return n;
	}
	bool HaveElbows() const { return m_leftElbow >= 0 && m_rightElbow >= 0; }

	// ---- ONE HAND ON A CONTROLLER ---------------------------------------------
	//
	// Keep one side only ('L' or 'R'; 0 = both) -- the off hand, until the
	// weapon hand can be posed around each gun. Re-classifies the bones.
	void SetKeepSide( char side )
	{
		m_keepSide = side;
		ClassifyBones();
	}
	char KeepSide() const { return m_keepSide; }

	// Moves the kept side so its hand bone sits on the controller.
	//
	// The hand's own axes come from Blade's skeleton, not from a guess about
	// how the bone is oriented: "forward" is wrist to the middle of the finger
	// bases, "across" is pinky base to index base. Holding a controller the
	// knuckles point along it and the index finger is on top, so forward goes
	// to the controller's forward and across to its up -- and the palm then
	// faces inward on its own, because each hand's handedness is built in.
	//
	// `tune` rotates that fit in the controller's own frame, and `offset`
	// (forward, right, up, in the controller's frame) moves the wrist off the
	// controller's tracked centre. Both are cfg values, tuned in the headset.
	// ---- THE ARM: a two-bone IK from an estimated shoulder ---------------------
	//
	// Reported 2026-12-20: with the forearm bolted rigidly to the hand, turning
	// the wrist swung the whole forearm around it like a lever, elbow and all.
	// A real elbow stays roughly put and the forearm simply runs elbow to wrist.
	//
	// So the shoulder is estimated from the head (below it, out to the side,
	// slightly back, in the head's yaw), and the elbow solved from shoulder,
	// wrist and Blade's own upper-arm and forearm lengths, bent towards a pole
	// that points down and out the way an arm hangs. The forearm runs from the
	// elbow to the wrist and twists along its own length to follow the hand.
	// The upper arm stays hidden, so the shoulder only has to make a believable
	// elbow -- this is the same solve a full body will use, with a real torso.
	struct ArmModel
	{
		bool enabled = true;     // body_arm_ik
		float down = 9.0f;       // body_shoulder_down: below the eyes, units
		float out = 6.5f;        // body_shoulder_out: to the side
		float back = 1.5f;       // body_shoulder_back: behind the eyes
		float wristMax = 45.0f;  // body_wrist_max: degrees the GUN hand's wrist may bend
		// The off hand's. Reported 2026-12-20: at 15 the hand and forearm looked
		// locked together -- the cap exists for the gun grips, which the off
		// hand does not hold, so it gets a real wrist.
		float wristMaxOff = 70.0f;   // body_wrist_max_off
	};
	// ---- HOW MUCH OF BLADE SHOWS (body_show) ----------------------------------
	//
	// Every level is the same posing; what changes is which bones fold away and
	// where to. Hidden bones fold onto one line through each side's anchor --
	// the wrist for hands, the elbow for forearms, the shoulder for arms -- so a
	// folded triangle has no area. Full body places everything that is not a
	// posed arm from Blade's bind pose, turned to the body's yaw with his neck on
	// the estimated neck (SetTorso), and folds only the head away.
	enum ShowLevel
	{
		kShowHands = 0,
		kShowForearms = 1,
		kShowArms = 2,
		kShowFull = 3,
	};
	void SetShow( int level )
	{
		m_showSet = level < kShowHands ? kShowHands : ( level > kShowFull ? kShowFull : level );
		m_show = m_third ? (int)kShowFull : m_showSet;
	}
	int ShowSetting() const { return m_showSet; }
	// Seen from outside: all of the body whatever body_show says, and the head,
	// turned the way the player's is (world angles), unless the eyes are in it.
	void SetThirdPerson( bool on, bool head, const QAngle& headAngles )
	{
		m_third = on;
		m_show = on ? (int)kShowFull : m_showSet;
		m_drawHead = on && head;
		m_headAngles = headAngles;
	}
	int Show() const { return m_show; }
	// Seen whole, from outside: its arms must hold together (Shrug, SwingElbow,
	// PuppetArmRoll), where in first person the hands and cuffs come first.
	bool Outside() const { return m_puppet || ( m_third && m_torsoValid && m_show >= kShowFull ); }

	// ---- MOVED BY ANIMATION (body_anim.h) -----------------------------------------
	//
	// The bones the clips know, as this character has them at rest.
	void FillAnimSkeleton( AnimSkeleton& s ) const
	{
		s = AnimSkeleton();
		for ( int i = 0; i < m_numBones; ++i )
			for ( int k = 0; k < kAnimBones; ++k )
			{
				if ( _stricmp( m_boneName[i], AnimBoneName( k ) ) != 0 )
					continue;
				s.have[k] = true;
				MatrixToQuat( m_boneToModel[i], s.bind[k] );
				for ( int r = 0; r < 3; ++r )
					s.at[k][r] = m_boneToModel[i].m[r][3];
			}
		// A character without some spine bone: it goes where its parent goes.
		for ( int k = 1; k < kAnimBones; ++k )
			if ( !s.have[k] )
			{
				s.bind[k] = s.bind[AnimBoneParent( k )];
				memcpy( s.at[k], s.at[AnimBoneParent( k )], sizeof( s.at[k] ) );
			}
		s.valid = s.have[kAbPelvis] && s.have[kAbSpine] && s.have[kAbLThigh] && s.have[kAbLCalf] && s.have[kAbLFoot] &&
				  s.have[kAbRThigh] && s.have[kAbRFoot] && s.LegLength() > 10.0f;
	}
	// All of the body in `pose`, standing at `feet` and facing `yawDegrees`; null to
	// go back to following the player. `onGround`: the lower foot is set on the
	// floor, whatever the clip's own legs make of it. Before the hands are placed:
	// arms that hold something are solved over it.
	void SetPuppet( const BodyPose* pose, const Vector& feet, float yawDegrees, bool onGround, float dt )
	{
		m_puppet = pose != nullptr && m_spine2Bone >= 0 && m_neckBone >= 0;
		if ( !m_puppet )
		{
			m_puppetLift = 0.0f;
			m_puppetLiftOk = false;
			return;
		}
		Matrix3x4 root;
		BodyAngleMatrix( QAngle{ 0.0f, yawDegrees + 90.0f, 0.0f }, feet, root );
		float sole = 1e9f;
		for ( int i = 0; i < m_numBones; ++i )
		{
			const int p = m_parent[i];
			Matrix3x4& out = m_puppetWorld[i];
			int k = 0;
			while ( k < kAnimBones && _stricmp( m_boneName[i], AnimBoneName( k ) ) != 0 )
				++k;
			Matrix3x4 local = m_boneToModel[i];
			if ( p >= 0 && p < i )
			{
				Matrix3x4 pInv;
				BodyInvertRigid( m_boneToModel[p], pInv );
				BodyConcat( pInv, m_boneToModel[i], local );
			}
			if ( k == kAnimBones )
			{
				BodyConcat( p >= 0 && p < i ? m_puppetWorld[p] : root, local, out );
				continue;
			}
			Matrix3x4 turned;
			QuatToMatrix( pose->q[k], turned );
			BodyConcat( root, turned, out );
			const float hip[3] = { pose->hip[0], pose->hip[1], pose->hip[2] };
			const float off[3] = { local.m[0][3], local.m[1][3], local.m[2][3] };
			float at[3];
			if ( k == kAbPelvis || p < 0 || p >= i )
				Transform( root, hip, at );
			else
				Transform( m_puppetWorld[p], off, at );
			for ( int r = 0; r < 3; ++r )
				out.m[r][3] = at[r];
			if ( k == kAbLFoot || k == kAbLToe || k == kAbRFoot || k == kAbRToe )
			{
				const Matrix3x4& b = m_boneToModel[i];
				const float ground[3] = { b.m[0][3], b.m[1][3], 0.0f };   // under it, at rest
				Matrix3x4 inv;
				BodyInvertRigid( b, inv );
				float l[3], w[3];
				Transform( inv, ground, l );
				Transform( out, l, w );
				sole = w[2] < sole ? w[2] : sole;
			}
		}
		// Eased, so a run's moment in the air stays one.
		const float want = onGround && sole < 1e8f ? feet.z - sole : 0.0f;
		// Up out of the floor sooner than down onto it.
		const float time = want > m_puppetLift ? 0.025f : 0.08f;
		const float ease = m_puppetLiftOk && dt < 0.25f ? 1.0f - expf( -( dt > 0.0f ? dt : 0.0f ) / time ) : 1.0f;
		m_puppetLift += ( want - m_puppetLift ) * ease;
		m_puppetLiftOk = true;
		for ( int i = 0; i < m_numBones; ++i )
			m_puppetWorld[i].m[2][3] += m_puppetLift;
		memcpy( m_puppetRaw, m_puppetWorld, sizeof( Matrix3x4 ) * m_numBones );
		// The chest, for the shoulders and the soft parts; the neck for the head.
		Matrix3x4 inv;
		BodyInvertRigid( m_boneToModel[m_spine2Bone], inv );
		BodyConcat( m_puppetWorld[m_spine2Bone], inv, m_torso );
		m_lower = m_waist = m_torso;
		for ( int r = 0; r < 3; ++r )
			m_neckW[r] = m_puppetWorld[m_neckBone].m[r][3];
		m_torsoValid = true;
		m_legScale = 1.0f;
		m_ikWeight = 0.0f;
		m_soleValid = false;
		m_haveHead = true;
		m_headYaw = yawDegrees;
	}
	bool Puppet() const { return m_puppet; }
	// Where the neck is, and which way the chest is (forward, left, up), posed.
	const float* PuppetNeck() const { return m_neckW; }
	// Where the animation itself has a hand.
	const Matrix3x4& PuppetHand( int side ) const { return m_puppetWorld[m_handBone[side] >= 0 ? m_handBone[side] : 0]; }
	// The puppet with nothing in its hands.
	void PlacePuppet( const QAngle& angles )
	{
		m_sidePosed[0] = m_sidePosed[1] = m_upperPosed[0] = m_upperPosed[1] = false;
		FoldHidden();
		m_origin = Vector{ m_torso.m[0][3], m_torso.m[1][3], m_neckW[2] - 15.0f };
		m_origin.x = m_neckW[0];
		m_origin.y = m_neckW[1];
		m_angles = angles;
		m_placed = true;
	}
	// The shoulder blade goes a little after the hand, as a real one does: without it the
	// whole reach is the upper arm's and the shoulder folds in. `share` 0 puts it back.
	void Shrug( int side, const float hand[3], float share )
	{
		const int ua = m_upperArmBone[side], cl = ua >= 0 ? m_parent[ua] : -1;
		if ( !Outside() || cl < 0 )
			return;
		if ( !m_puppet )      // the chest carries it, as it is at rest
			for ( int i = cl; i < m_numBones; ++i )
				BodyConcat( m_torso, m_boneToModel[i], m_puppetRaw[i] );
		m_shrugged[side] = true;
		const Matrix3x4& c = m_puppetRaw[cl];
		Matrix3x4 turn;
		float from[3], to[3];
		for ( int k = 0; k < 3; ++k )
		{
			from[k] = m_puppetRaw[ua].m[k][3] - c.m[k][3];
			to[k] = hand[k] - c.m[k][3];
		}
		const float lf = sqrtf( Dot3( from, from ) ), lt = sqrtf( Dot3( to, to ) );
		if ( lf < 0.1f || lt < 0.1f )
			return;
		float cs = Dot3( from, to ) / ( lf * lt );
		cs = cs > 1.0f ? 1.0f : cs < -1.0f ? -1.0f : cs;
		const float angle = acosf( cs );
		const float go = share * kShrugMax * tanhf( kShrugShare * angle / kShrugMax );
		const float f = angle > 0.01f ? sinf( go ) / sinf( angle > 3.1f ? 3.1f : angle ) : 0.0f;
		const float g = angle > 0.01f ? sinf( angle - go ) / sinf( angle > 3.1f ? 3.1f : angle ) : 1.0f;
		float mid[3];
		for ( int k = 0; k < 3; ++k )
			mid[k] = from[k] / lf * g + to[k] / lt * f;
		RotationBetween( from, mid, turn );
		for ( int i = cl; i < m_numBones; ++i )
		{
			int p = i;
			while ( p > cl )
				p = m_parent[p];
			if ( p != cl )
				continue;
			const Matrix3x4 raw = m_puppetRaw[i];
			for ( int r = 0; r < 3; ++r )
				for ( int q = 0; q < 4; ++q )
				{
					float v = q == 3 ? c.m[r][3] : 0.0f;
					for ( int k = 0; k < 3; ++k )
						v += turn.m[r][k] * ( raw.m[k][q] - ( q == 3 ? c.m[k][3] : 0.0f ) );
					m_puppetWorld[i].m[r][q] = v;
				}
		}
	}
	// An arm posed on the gun, let go of it: `w` = 1 is the animation's own arm. Joint
	// by joint, so it swings down from the shoulder and keeps its length. After the
	// hand has been posed, every time it has.
	void LetGo( int side, float w )
	{
		if ( !m_puppet || w <= 0.0f || side < 0 || side > 1 )
			return;
		const int ua = m_upperArmBone[side];
		if ( ua < 0 )
			return;
		w = w > 1.0f ? 1.0f : w;
		const char letter = side ? 'R' : 'L';
		for ( int i = 0; i < m_numBones; ++i )
			m_tmp[i] = m_boneToWorld[i];
		{
			const int hb = m_handBone[side], cl = m_parent[ua];
			if ( hb >= 0 && cl >= 0 )
			{
				const float at[3] = { m_tmp[hb].m[0][3], m_tmp[hb].m[1][3], m_tmp[hb].m[2][3] };
				Shrug( side, at, 1.0f - w );
				m_boneToWorld[cl] = m_puppetWorld[cl];
			}
		}
		for ( int i = 0; i < m_numBones; ++i )
		{
			const int p = m_parent[i];
			if ( p < 0 || p >= i || SideOf( m_boneName[i] ) != letter || !( i == ua || IsHandPart( i ) ) )
				continue;
			Matrix3x4 inv, on, off, turned;
			BodyInvertRigid( m_tmp[p], inv );
			BodyConcat( inv, m_tmp[i], on );
			BodyInvertRigid( m_puppetWorld[p], inv );
			BodyConcat( inv, m_puppetWorld[i], off );
			AnimQuat a, b;
			MatrixToQuat( on, a );
			MatrixToQuat( off, b );
			QuatToMatrix( QBlend( a, b, w ), turned );
			for ( int k = 0; k < 3; ++k )
				turned.m[k][3] = on.m[k][3] + ( off.m[k][3] - on.m[k][3] ) * w;
			BodyConcat( m_boneToWorld[p], turned, m_boneToWorld[i] );
		}
		m_sidePosed[side] = m_upperPosed[side] = true;
		FoldHidden();
	}
	static void MatrixToQuat( const Matrix3x4& m, AnimQuat& q )
	{
		const float t = m.m[0][0] + m.m[1][1] + m.m[2][2];
		if ( t > 0.0f )
		{
			const float s = sqrtf( t + 1.0f ) * 2.0f;
			q.w = 0.25f * s;
			q.x = ( m.m[2][1] - m.m[1][2] ) / s;
			q.y = ( m.m[0][2] - m.m[2][0] ) / s;
			q.z = ( m.m[1][0] - m.m[0][1] ) / s;
			return;
		}
		const int i = m.m[0][0] > m.m[1][1] ? ( m.m[0][0] > m.m[2][2] ? 0 : 2 ) : ( m.m[1][1] > m.m[2][2] ? 1 : 2 );
		const int j = ( i + 1 ) % 3, k = ( i + 2 ) % 3;
		const float s = sqrtf( 1.0f + m.m[i][i] - m.m[j][j] - m.m[k][k] ) * 2.0f;
		float v[3];
		v[i] = 0.25f * s;
		v[j] = ( m.m[j][i] + m.m[i][j] ) / s;
		v[k] = ( m.m[k][i] + m.m[i][k] ) / s;
		q.w = ( m.m[k][j] - m.m[j][k] ) / s;
		q.x = v[0]; q.y = v[1]; q.z = v[2];
	}

	// The body under the head, for full body: the neck in world space and the
	// body's world yaw (body_yaw.h). Blade faces -y in his model space, so his
	// model yaw is the body's plus 90.
	//
	// Three pieces, so the feet can stay planted while the head moves:
	//   lower (pelvis, legs)  upright, standing on the planted feet --
	//                          `feetOffset` is world x/y from the neck to them;
	//   waist (Spine, Spine1) and chest (Spine2 and up) bent at the hip joint
	//                          to reach the neck.
	// `backDeg` then leans waist and chest back from the hips, neck and all, for
	// looking down. (Until 2.0.0 the chest curled about Spine2 with the neck
	// held in place, which pushed the belly out instead of leaning.)
	void SetTorso( const Vector& neck, float yawDegrees, bool valid,
				   const float* feetOffset = nullptr, float backDeg = 0.0f )
	{
		m_shrugged[0] = m_shrugged[1] = false;
		m_torsoValid = valid && m_neckBone >= 0;
		if ( !m_torsoValid )
			return;
		m_yaw = yawDegrees;
		m_backDeg = backDeg;
		m_neckIn = neck;
		m_canFold = false;
		Matrix3x4 R;
		const QAngle a = { 0.0f, yawDegrees + 90.0f, 0.0f };
		BodyAngleMatrix( a, Vector{ 0.0f, 0.0f, 0.0f }, R );
		const Matrix3x4& bn = m_boneToModel[m_neckBone];
		float n[3] = { neck.x, neck.y, neck.z };
		for ( int r = 0; r < 3; ++r )
			m_neckW[r] = n[r];
		const float Nb[3] = { bn.m[0][3], bn.m[1][3], bn.m[2][3] };
		const float fx = feetOffset ? feetOffset[0] : 0.0f, fy = feetOffset ? feetOffset[1] : 0.0f;

		if ( m_spineBone < 0 || m_spine2Bone < 0 )
		{
			// No spine to bend: one rigid piece on the neck, as before.
			Place( R, Nb, n, m_torso );
			m_lower = m_waist = m_torso;
			m_hipZ = m_lower.m[2][3] + Nb[2];
			return;
		}
		const Matrix3x4& js = m_boneToModel[m_spineBone];
		const float J[3] = { js.m[0][3], js.m[1][3], js.m[2][3] };

		// Lower body: upright, the bind neck's column over the planted feet,
		// raised by what leaning over drops the neck, so the hips stay put.
		float JN[3], RJN[3];
		for ( int k = 0; k < 3; ++k )
			JN[k] = J[k] - Nb[k];
		Rotate( R, JN, RJN );
		const float jx = n[0] + fx + RJN[0], jy = n[1] + fy + RJN[1];
		const float dxy = sqrtf( ( n[0] - jx ) * ( n[0] - jx ) + ( n[1] - jy ) * ( n[1] - jy ) );
		const float S = sqrtf( JN[0] * JN[0] + JN[1] * JN[1] + JN[2] * JN[2] );
		const float raise = dxy < S ? S - sqrtf( S * S - dxy * dxy ) : S;
		const float lowerNeck[3] = { n[0] + fx, n[1] + fy, n[2] + raise };
		Place( R, Nb, lowerNeck, m_lower );
		float Jw[3];
		Transform( m_lower, J, Jw );
		m_hipZ = Jw[2];
		m_canFold = true;

		// The neck, leaned back about the hip joint, away from the way he faces.
		{
			const float t = backDeg * 0.01745329252f, c = cosf( t ), sn = sinf( t );
			const float fx0 = cosf( yawDegrees * 0.01745329252f ), fy0 = sinf( yawDegrees * 0.01745329252f );
			const float ox = n[0] - Jw[0], oy = n[1] - Jw[1], oz = n[2] - Jw[2];
			const float a = ox * fx0 + oy * fy0;
			const float a2 = a * c - oz * sn;
			n[0] += ( a2 - a ) * fx0;
			n[1] += ( a2 - a ) * fy0;
			n[2] = Jw[2] + oz * c + a * sn;
			for ( int r = 0; r < 3; ++r )
				m_neckW[r] = n[r];
		}

		// Hip joint to neck, then the bend that points it at the real neck.
		float v[3], Rv[3];
		for ( int k = 0; k < 3; ++k )
			v[k] = Nb[k] - J[k];
		Rotate( R, v, Rv );
		const float target[3] = { n[0] - Jw[0], n[1] - Jw[1], n[2] - Jw[2] };
		Matrix3x4 W, WR;
		RotationBetween( Rv, target, W );
		BodyConcat( W, R, WR );
		Place( WR, J, Jw, m_waist );
		Place( WR, Nb, n, m_torso );
	}

	// Rotation `rot` (its translation ignored) placed so model point `from`
	// lands on world point `to`.
	static void Place( const Matrix3x4& rot, const float from[3], const float to[3], Matrix3x4& out )
	{
		for ( int r = 0; r < 3; ++r )
		{
			for ( int c = 0; c < 3; ++c )
				out.m[r][c] = rot.m[r][c];
			out.m[r][3] = to[r] - ( rot.m[r][0] * from[0] + rot.m[r][1] * from[1] +
									rot.m[r][2] * from[2] );
		}
	}
	static void Rotate( const Matrix3x4& m, const float v[3], float out[3] )
	{
		for ( int r = 0; r < 3; ++r )
			out[r] = m.m[r][0] * v[0] + m.m[r][1] * v[1] + m.m[r][2] * v[2];
	}
	static void Transform( const Matrix3x4& m, const float v[3], float out[3] )
	{
		for ( int r = 0; r < 3; ++r )
			out[r] = m.m[r][0] * v[0] + m.m[r][1] * v[1] + m.m[r][2] * v[2] + m.m[r][3];
	}
	// The smallest rotation turning direction `a` onto direction `b`.
	static void RotationBetween( const float a[3], const float b[3], Matrix3x4& m )
	{
		memset( &m, 0, sizeof( m ) );
		m.m[0][0] = m.m[1][1] = m.m[2][2] = 1.0f;
		const float la = sqrtf( a[0] * a[0] + a[1] * a[1] + a[2] * a[2] );
		const float lb = sqrtf( b[0] * b[0] + b[1] * b[1] + b[2] * b[2] );
		if ( la < 1e-4f || lb < 1e-4f )
			return;
		const float u[3] = { a[0] / la, a[1] / la, a[2] / la };
		const float w[3] = { b[0] / lb, b[1] / lb, b[2] / lb };
		float ax[3] = { u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2], u[0] * w[1] - u[1] * w[0] };
		const float s = sqrtf( ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2] );
		const float c = u[0] * w[0] + u[1] * w[1] + u[2] * w[2];
		if ( s < 1e-6f )
			return;
		for ( int k = 0; k < 3; ++k )
			ax[k] /= s;
		const float k1 = 1.0f - c;
		m.m[0][0] = c + ax[0] * ax[0] * k1;
		m.m[0][1] = ax[0] * ax[1] * k1 - ax[2] * s;
		m.m[0][2] = ax[0] * ax[2] * k1 + ax[1] * s;
		m.m[1][0] = ax[1] * ax[0] * k1 + ax[2] * s;
		m.m[1][1] = c + ax[1] * ax[1] * k1;
		m.m[1][2] = ax[1] * ax[2] * k1 - ax[0] * s;
		m.m[2][0] = ax[2] * ax[0] * k1 - ax[1] * s;
		m.m[2][1] = ax[2] * ax[1] * k1 + ax[0] * s;
		m.m[2][2] = c + ax[2] * ax[2] * k1;
	}

	// Which piece of the body a bone rides with (SetTorso).
	const Matrix3x4& SegmentOf( int i ) const
	{
		return m_seg[i] == 2 ? m_torso : ( m_seg[i] == 1 ? m_waist : m_lower );
	}

	// ---- FEET ON THE FLOOR ------------------------------------------------------
	//
	// The body hangs from the player's neck, and a neck long enough to look right
	// puts the feet under the floor (the game's eye is 64 units up, Blade's own is
	// 67). So the legs are scaled up and down between the hip joint, which stays
	// put, and the floor, where the lower foot of this frame's pose is set down:
	// k = (hip - floor) / (hip - sole). From the Tomb Raider: Legend mod's full
	// body, where the same thing holds the feet still in a crouch. Seen from
	// above, shorter legs do not show. After SetTorso and SetLegPose.
	//
	// `standNeck` is how high the neck is over the floor when standing, and
	// `crouch` how far down from there the player is (CrouchAmount). From there on
	// the body folds and the legs are solved: see Fold and SolveLegs.
	void SetFloor( float floorZ, bool valid, float dt, float standNeck = 0.0f, float crouch = 0.0f,
				   float walking = 0.0f )
	{
		m_legScale = 1.0f;
		m_ikWeight = 0.0f;
		if ( !valid || !m_torsoValid )
		{
			m_soleValid = false;
			return;
		}
		const Matrix3x4 upright = m_lower;
		const bool fold = crouch > 0.0f && m_canFold;
		if ( fold )
			Fold( floorZ, crouch );
		// The lowest of both heels and toes, in the lower body's own space.
		float sole = 1e9f, soleOf[2] = { 1e9f, 1e9f };
		for ( int i = 0; i < m_numBones; ++i )
		{
			const int leg = m_legOf[i];
			if ( leg < 0 )
				continue;
			PoseLegModel( i );
			const int part = leg % 4;     // thigh, calf, foot, toe
			if ( part < 2 )
				continue;
			const Matrix3x4& b = m_boneToModel[i];
			const float ground[3] = { b.m[0][3], b.m[1][3], 0.0f };   // under it, at rest
			Matrix3x4 inv;
			BodyInvertRigid( b, inv );
			float l[3], p[3];
			Transform( inv, ground, l );
			Transform( m_legModel[i], l, p );
			sole = p[2] < sole ? p[2] : sole;
			soleOf[leg / 4] = p[2] < soleOf[leg / 4] ? p[2] : soleOf[leg / 4];
		}
		if ( sole > 1e8f )
			return;
		// Eased, so the moment of a run with both feet up does not pull them down.
		const float k = m_soleValid && dt > 0.0f && dt < 0.25f ? 1.0f - expf( -dt / 0.1f ) : 1.0f;
		m_sole += ( sole - m_sole ) * k;
		m_soleValid = true;
		if ( fold )
			SolveLegs( floorZ, standNeck, crouch, walking, upright, soleOf );
		const float legs = m_hipZ - ( m_lower.m[2][3] + m_sole );
		if ( legs < 1.0f )
			return;
		const float s = ( m_hipZ - floorZ ) / legs;
		m_legScale = s < kLegScaleMin ? kLegScaleMin : ( s > kLegScaleMax ? kLegScaleMax : s );
	}
	float LegScale() const { return m_legScale; }

	// 0 standing .. 1 a full crouch, from the neck's height over the floor now and
	// standing. The first few units are a slouch or a step's bob, not a crouch.
	static float CrouchAmount( float neckHeight, float standNeck )
	{
		const float c = ( standNeck - neckHeight - 4.0f ) / 26.0f;
		return c < 0.0f ? 0.0f : ( c > 1.0f ? 1.0f : c );
	}

	// ---- CROUCHING ----------------------------------------------------------------
	//
	// Upright, the hips hang 20 units below the neck, and in a crouch the neck is
	// 19 above the floor: the hips were IN it, and no leg can fix that. So the body
	// folds as anyone's does: the hips go back and the chest tips forward over the
	// knees, as far as it takes to keep the hips kHipMin off the floor. The neck
	// stays under the player's head throughout.
	void Fold( float floorZ, float crouch )
	{
		const Matrix3x4& bn = m_boneToModel[m_neckBone];
		const Matrix3x4& js = m_boneToModel[m_spineBone];
		const float Nb[3] = { bn.m[0][3], bn.m[1][3], bn.m[2][3] };
		const float J[3] = { js.m[0][3], js.m[1][3], js.m[2][3] };
		const float v[3] = { Nb[0] - J[0], Nb[1] - J[1], Nb[2] - J[2] };
		const float S = sqrtf( v[0] * v[0] + v[1] * v[1] + v[2] * v[2] );
		const float yr = m_yaw * 0.01745329252f, fx = cosf( yr ), fy = sinf( yr );
		const float c = crouch * crouch * ( 3.0f - 2.0f * crouch );

		// The lean: some with any crouch, more if the hips would be too low.
		const float room = ( m_neckIn.z - floorZ - kHipMin ) / S;
		const float need = acosf( room < 0.0f ? 0.0f : ( room > 1.0f ? 1.0f : room ) );
		float lean = kFoldEasy * c;
		// Eased together, so the one taking over from the other does not show.
		const float d = lean - need, soft = 0.12f * c;
		lean = 0.5f * ( lean + need + sqrtf( d * d + soft * soft ) ) - 0.5f * soft * ( 1.0f - c );
		lean = lean > kFoldMax ? kFoldMax : lean;
		// Looking down leans back while standing; folded there is no belly to clear.
		lean -= m_backDeg * 0.01745329252f * ( 1.0f - c );

		// Hips: under the planted column, then back by the lean.
		float Jw[3];
		Transform( m_lower, J, Jw );
		float hx = Jw[0] - fx * S * sinf( lean > 0.0f ? lean : 0.0f );
		float hy = Jw[1] - fy * S * sinf( lean > 0.0f ? lean : 0.0f );
		float dx = m_neckIn.x - hx, dy = m_neckIn.y - hy;
		float far2 = sqrtf( dx * dx + dy * dy );
		const float most = S * sinf( kFoldMax );
		if ( far2 > most )     // the head is out past where the feet could hold it
		{
			hx = m_neckIn.x - dx * most / far2;
			hy = m_neckIn.y - dy * most / far2;
			far2 = most;
		}
		float n[3] = { m_neckIn.x, m_neckIn.y, m_neckIn.z };
		const float hz = n[2] - sqrtf( S * S - far2 * far2 );
		if ( lean < 0.0f )     // still leaning back: the neck goes, not the hips
		{
			n[0] += fx * S * sinf( lean );
			n[1] += fy * S * sinf( lean );
			n[2] = hz + S * cosf( lean );
		}
		const float to[3] = { hx, hy, hz };
		for ( int r = 0; r < 3; ++r )
			m_neckW[r] = n[r];

		Matrix3x4 R, W, WR;
		BodyAngleMatrix( QAngle{ 0.0f, m_yaw + 90.0f, 0.0f }, Vector{ 0.0f, 0.0f, 0.0f }, R );
		float Rv[3];
		Rotate( R, v, Rv );
		const float target[3] = { n[0] - to[0], n[1] - to[1], n[2] - to[2] };
		RotationBetween( Rv, target, W );
		BodyConcat( W, R, WR );
		Place( WR, J, to, m_waist );
		Place( WR, Nb, n, m_torso );
		Place( R, J, to, m_lower );
		m_hipZ = to[2];
		// The pelvis tips part of the way, so the waist does not take all the bend.
		const float half[3] = { Rv[0] + ( target[0] - Rv[0] ) * kPelvisTilt,
								Rv[1] + ( target[1] - Rv[1] ) * kPelvisTilt,
								Rv[2] + ( target[2] - Rv[2] ) * kPelvisTilt };
		RotationBetween( Rv, half, W );
		BodyConcat( W, R, WR );
		Place( WR, J, to, m_pelvis );
	}

	// Two bones from each hip to where the animation puts that foot, on the floor.
	// `upright` is the unfolded lower body: the feet stay under it, planted.
	void SolveLegs( float floorZ, float standNeck, float crouch, float walking,
					const Matrix3x4& upright, const float soleOf[2] )
	{
		int bone[kLegBoneCount];
		for ( int k = 0; k < kLegBoneCount; ++k )
			bone[k] = -1;
		for ( int i = 0; i < m_numBones; ++i )
			if ( m_legOf[i] >= 0 )
				bone[m_legOf[i]] = i;
		for ( int k = 0; k < kLegBoneCount; ++k )
			if ( bone[k] < 0 && k % 4 != 3 )
				return;
		const float yr = m_yaw * 0.01745329252f;
		const float f[3] = { cosf( yr ), sinf( yr ), 0.0f };
		const float c = crouch * crouch * ( 3.0f - 2.0f * crouch );
		// The legs keep the length they stand at.
		const Matrix3x4& js = m_boneToModel[m_spineBone];
		const float torso = m_boneToModel[m_neckBone].m[2][3] - js.m[2][3];
		float len = ( standNeck - torso ) / js.m[2][3];
		len = len < 0.6f ? 0.6f : ( len > kLegScaleMax ? kLegScaleMax : len );
		// The feet come back a little under the weight.
		const float hipBack = ( upright.m[0][3] - m_lower.m[0][3] ) * f[0] + ( upright.m[1][3] - m_lower.m[1][3] ) * f[1];

		for ( int side = 0; side < 2; ++side )
		{
			const int t = side * 4;
			Matrix3x4 A[4];     // the animated leg, in the world
			for ( int k = 0; k < 4; ++k )
				if ( bone[t + k] >= 0 )
					BodyConcat( upright, m_legModel[bone[t + k]], A[k] );
			// The ankle: as high over the floor as its own sole says, and lifted off
			// it only by walking (the idle's two feet are not level on this pelvis).
			const float lift = ( soleOf[side] - m_sole ) * walking;
			float ankle[3] = { A[2].m[0][3] - f[0] * hipBack * kFeetBack, A[2].m[1][3] - f[1] * hipBack * kFeetBack,
							   floorZ + ( m_legModel[bone[t + 2]].m[2][3] - soleOf[side] ) + ( lift > 0.0f ? lift : 0.0f ) };
			const Matrix3x4& tb = m_boneToModel[bone[t]];
			const float hipModel[3] = { tb.m[0][3], tb.m[1][3], tb.m[2][3] };
			float hip[3];
			Transform( m_pelvis, hipModel, hip );

			float upper[3], lower[3], line[3], la = 0, lb = 0, D = 0;
			for ( int r = 0; r < 3; ++r )
			{
				upper[r] = A[1].m[r][3] - A[0].m[r][3];
				lower[r] = A[2].m[r][3] - A[1].m[r][3];
				line[r] = ankle[r] - hip[r];
				la += upper[r] * upper[r];
				lb += lower[r] * lower[r];
				D += line[r] * line[r];
			}
			la = sqrtf( la );
			lb = sqrtf( lb );
			D = sqrtf( D );
			if ( la < 1.0f || lb < 1.0f || D < 0.5f )
				return;
			float a = la * len, b = lb * len;
			if ( D > ( a + b ) * 0.998f )      // out of reach: longer rather than off the floor
			{
				const float s = D / ( ( a + b ) * 0.998f );
				a *= s;
				b *= s;
			}
			const float shortest = fabsf( a - b ) + 0.5f;
			const float Dk = D < shortest ? shortest : D;
			for ( int r = 0; r < 3; ++r )
				line[r] /= D;

			// The knee's side: the animation's own while nearly standing, forward and
			// a little out and up in a crouch.
			const float out = side == 0 ? 1.0f : -1.0f;
			float pole[3], anim[3] = {}, along = 0, al = 0, AL[3], ALl = 0;
			for ( int r = 0; r < 3; ++r )
			{
				AL[r] = A[2].m[r][3] - A[0].m[r][3];
				ALl += AL[r] * AL[r];
			}
			ALl = sqrtf( ALl );
			for ( int r = 0; r < 3; ++r )
				along += upper[r] * AL[r] / ALl;
			for ( int r = 0; r < 3; ++r )
			{
				anim[r] = upper[r] - AL[r] / ALl * along;
				al += anim[r] * anim[r];
			}
			al = sqrtf( al );
			pole[0] = f[0] - f[1] * out * 0.35f;
			pole[1] = f[1] + f[0] * out * 0.35f;
			pole[2] = 0.45f;
			for ( int r = 0; r < 3; ++r )
				pole[r] = pole[r] * ( 0.15f + c ) + ( al > 0.01f ? anim[r] / al : 0.0f ) * ( 1.0f - c );
			float pd = pole[0] * line[0] + pole[1] * line[1] + pole[2] * line[2], pl = 0;
			for ( int r = 0; r < 3; ++r )
			{
				pole[r] -= line[r] * pd;
				pl += pole[r] * pole[r];
			}
			pl = sqrtf( pl );
			if ( pl < 1e-3f )
				return;
			const float x = ( a * a - b * b + Dk * Dk ) / ( 2.0f * Dk );
			const float y = sqrtf( a * a > x * x ? a * a - x * x : 0.0f );
			float knee[3], nu[3], nl[3];
			for ( int r = 0; r < 3; ++r )
			{
				knee[r] = hip[r] + line[r] * x + pole[r] / pl * y;
				nu[r] = knee[r] - hip[r];
				nl[r] = ankle[r] - knee[r];
			}
			Aim( A[0], upper, nu, hip, m_legIK[t] );
			Aim( A[1], lower, nl, knee, m_legIK[t + 1] );
			m_legIK[t + 2] = A[2];
			for ( int r = 0; r < 3; ++r )
				m_legIK[t + 2].m[r][3] = ankle[r];
			if ( bone[t + 3] >= 0 )
			{
				m_legIK[t + 3] = A[3];
				for ( int r = 0; r < 3; ++r )
					m_legIK[t + 3].m[r][3] += ankle[r] - A[2].m[r][3];
			}
		}
		const float w = crouch / 0.25f > 1.0f ? 1.0f : crouch / 0.25f;
		m_ikWeight = w * w * ( 3.0f - 2.0f * w );
	}

	// Bone `from`, whose length runs along `was`, turned to run along `now` from
	// `at` and stretched to its length.
	static void Aim( const Matrix3x4& from, const float was[3], const float now[3], const float at[3],
					 Matrix3x4& out )
	{
		Matrix3x4 W;
		RotationBetween( was, now, W );
		BodyConcat( W, from, out );
		const float lw = sqrtf( was[0] * was[0] + was[1] * was[1] + was[2] * was[2] );
		const float ln = sqrtf( now[0] * now[0] + now[1] * now[1] + now[2] * now[2] );
		const float k = ln / lw - 1.0f;
		for ( int c = 0; c < 3; ++c )
		{
			const float d = ( out.m[0][c] * now[0] + out.m[1][c] * now[1] + out.m[2][c] * now[2] ) / ( ln * ln );
			for ( int r = 0; r < 3; ++r )
				out.m[r][c] += now[r] * d * k;
		}
		for ( int r = 0; r < 3; ++r )
			out.m[r][3] = at[r];
	}

	// The women's soft parts (soft_body.h): once a frame, after SetTorso. `bob`
	// is a walking step's lift, which the hanging torso does not have itself.
	void UpdateSoft( float dt, float yawDegrees, float bob, float limitDeg, float squish, int amount )
	{
		// The high amount is the one the angle and squish were tuned at.
		static const float kShown[kSoftAmounts] = { 0.0f, 0.42f, 0.68f, 1.0f, 1.26f };
		amount = amount < 0 ? 0 : amount >= kSoftAmounts ? kSoftAmounts - 1 : amount;
		if ( amount == kSoftOff )
			limitDeg = 0.0f;
		float turn = yawDegrees - m_softYaw;
		turn -= 360.0f * floorf( ( turn + 180.0f ) / 360.0f );
		m_softYaw = yawDegrees;
		const bool jump = fabsf( turn ) > 10.0f && fabsf( turn ) > 900.0f * dt;   // snap turn
		for ( int k = 0; k < 2; ++k )
		{
			if ( m_softBone[k] < 0 )
				continue;
			if ( !m_torsoValid || m_show < kShowFull )
			{
				m_softPart[k].Reset();
				continue;
			}
			float p[3], t[3];
			Transform( m_torso, m_softPivot[k], p );
			Transform( m_torso, m_softTip[k], t );
			p[2] += bob;
			t[2] += bob;
			m_softPart[k].Update( p, t, dt, jump, limitDeg, squish, kShown[amount] );
			m_softPart[k].Lift( -bob );
			m_softMax = fabsf( m_softPart[k].Degrees() ) > m_softMax ? fabsf( m_softPart[k].Degrees() ) : m_softMax;
		}
		// The glutes, from the pose just made (a puppet) or the last one drawn.
		const float yaw = yawDegrees * 0.01745329252f;
		const float left[3] = { -sinf( yaw ), cosf( yaw ), 0.0f }, back[3] = { -cosf( yaw ), -sinf( yaw ), 0.0f };
		for ( int k = 0; k < 2; ++k )
		{
			if ( m_gluteBone[k] < 0 )
				continue;
			const Matrix3x4* const w = m_puppet ? m_puppetWorld : m_boneToWorld;
			if ( !m_torsoValid || m_show < kShowFull || ( !m_puppet && !m_gluteDrawn ) )
			{
				m_glute[k].Reset();
				continue;
			}
			float on[2][3];
			const int by[2] = { m_parent[m_gluteBone[k]], m_thighBone[k] };
			const Matrix3x4& g = m_boneToModel[m_gluteBone[k]];
			const float c[3] = { g.m[0][3], g.m[1][3], g.m[2][3] };
			for ( int i = 0; i < 2; ++i )
			{
				Matrix3x4 inv, skin;
				BodyInvertRigid( m_boneToModel[by[i]], inv );
				BodyConcat( w[by[i]], inv, skin );
				Transform( skin, c, on[i] );
				on[i][2] += bob;
			}
			m_glute[k].Update( on[0], on[1], left, back, dt, jump, amount );
			const float* o = m_glute[k].Offset();
			const float len = sqrtf( o[0] * o[0] + o[1] * o[1] + o[2] * o[2] );
			m_gluteMax = len > m_gluteMax ? len : m_gluteMax;
		}
	}
	bool HasGlutes() const { return m_gluteBone[0] >= 0 && m_gluteBone[1] >= 0; }
	float GluteMax() const { return m_gluteMax; }
	// The glute bones: between the pelvis and the thigh in the measure their skin was
	// taken from them, so at rest nothing shows, and the spring's offset on top.
	void PoseGlutes()
	{
		m_gluteDrawn = ( m_show >= kShowFull && m_torsoValid ) || m_puppet;
		for ( int k = 0; k < 2; ++k )
		{
			const int g = m_gluteBone[k];
			if ( g < 0 )
				continue;
			constexpr float kThigh = 0.12f;       // kGluteThigh in blade_vr.h
			Matrix3x4 inv, skin[2], both;
			const int by[2] = { m_parent[g], m_thighBone[k] };
			for ( int i = 0; i < 2; ++i )
			{
				BodyInvertRigid( m_boneToModel[by[i]], inv );
				BodyConcat( m_boneToWorld[by[i]], inv, skin[i] );
			}
			for ( int r = 0; r < 3; ++r )
				for ( int c = 0; c < 4; ++c )
					both.m[r][c] = skin[0].m[r][c] * ( 1.0f - kThigh ) + skin[1].m[r][c] * kThigh;
			BodyConcat( both, m_boneToModel[g], m_boneToWorld[g] );
			if ( m_gluteDrawn )
				for ( int r = 0; r < 3; ++r )
					m_boneToWorld[g].m[r][3] += m_glute[k].Offset()[r];
		}
	}
	bool HasSoft() const { return m_softBone[0] >= 0 || m_softBone[1] >= 0; }
	float SoftDeg( int k ) const { return fabsf( m_softPart[k].Degrees() ); }
	float SoftMax() const { return m_softMax; }

	// One leg bone in the lower body's model space: its parent's pose, its own
	// bind offset, the animation's local rotation. Parents come first.
	void PoseLegModel( int i )
	{
		const int p = m_parent[i];
		if ( !m_legOn || p < 0 || p >= i )
		{
			m_legModel[i] = m_boneToModel[i];
			return;
		}
		const Matrix3x4& parentModel = ( m_legOf[p] >= 0 ) ? m_legModel[p] : m_boneToModel[p];
		Matrix3x4 pInv, bindLocal, local;
		BodyInvertRigid( m_boneToModel[p], pInv );
		BodyConcat( pInv, m_boneToModel[i], bindLocal );
		QuatToMatrix( m_legPose[m_legOf[i]], local );
		for ( int r = 0; r < 3; ++r )
			local.m[r][3] = bindLocal.m[r][3];
		BodyConcat( parentModel, local, m_legModel[i] );
	}

	// How far Blade's feet hang below his neck in the bind pose (model units).
	float NeckHeight() const
	{
		if ( m_neckBone < 0 )
			return 0.0f;
		float footZ = 1e9f;
		for ( int i = 0; i < m_numBones; ++i )
			if ( m_legOf[i] == kLegLFoot || m_legOf[i] == kLegRFoot )
				footZ = m_boneToModel[i].m[2][3] < footZ ? m_boneToModel[i].m[2][3] : footZ;
		return footZ < 1e8f ? m_boneToModel[m_neckBone].m[2][3] - footZ : 55.0f;
	}

	// The legs' local rotations for full body, or off for Blade's bind pose.
	void SetLegPose( bool on, const LegAnimator* legs )
	{
		m_legOn = on && legs && legs->Loaded();
		if ( m_legOn )
			for ( int k = 0; k < kLegBoneCount; ++k )
				m_legPose[k] = legs->Pose( k );
	}

	float WristBend( int side ) const { return m_wristBend[side]; }
	void SetArmModel( const ArmModel& a ) { m_arm = a; }
	const ArmModel& GetArmModel() const { return m_arm; }
	const ArmModel& Arm() const { return m_arm; }

	// The head, for the shoulder estimate. Pass valid = false to fall back to
	// the rigid forearm.
	void SetHead( const Vector& head, float yawDegrees, bool valid )
	{
		m_head = head;
		m_headYaw = yawDegrees;
		m_haveHead = valid;
	}

	bool PlaceHand( const Vector& ctrlOrigin, const QAngle& ctrlAngles, const QAngle& tune,
					const Vector& offset )
	{
		return PlaceSide( ( m_keepSide == 'R' ) ? 1 : 0, false, ctrlOrigin, ctrlAngles, tune,
						  offset );
	}

	// The GUN hand with no gun in it: on its own controller, like the off hand.
	// After PlaceHand, which starts the frame. `tune` and `offset` are the off
	// hand's; they are mirrored here. If a gun is drawn after all, its grip
	// (PoseFromGrip / PoseFromGun) simply replaces this.
	bool PlaceEmptyGunHand( const Vector& ctrlOrigin, const QAngle& ctrlAngles,
							const QAngle& tune, const Vector& offset )
	{
		return PlaceSide( ( m_keepSide == 'R' ) ? 0 : 1, true, ctrlOrigin, ctrlAngles,
						  QAngle{ tune.x, -tune.y, -tune.z },
						  Vector{ offset.x, -offset.y, offset.z } );
	}
	unsigned int EmptyGunHands() const { return m_emptyGunHands; }

	bool PlaceSide( int side, bool emptyGun, const Vector& ctrlOrigin, const QAngle& ctrlAngles,
					const QAngle& tune, const Vector& offset )
	{
		const int hand = m_handBone[side];
		const int index = m_fingerBase[side][1];
		const int pinky = m_fingerBase[side][4];
		if ( hand < 0 || index < 0 || pinky < 0 )
			return false;

		// The hand's forward and across, in the hand bone's own frame.
		const Matrix3x4& hb = m_boneToModel[hand];
		float fwdM[3] = { 0, 0, 0 };
		int nf = 0;
		for ( int f = 1; f <= 4; ++f )
		{
			const int fb = m_fingerBase[side][f];
			if ( fb < 0 )
				continue;
			for ( int k = 0; k < 3; ++k )
				fwdM[k] += m_boneToModel[fb].m[k][3] - hb.m[k][3];
			++nf;
		}
		float acrossM[3];
		for ( int k = 0; k < 3; ++k )
			acrossM[k] = m_boneToModel[index].m[k][3] - m_boneToModel[pinky].m[k][3];
		// Model -> hand-bone local: multiply by the transpose of its rotation.
		float aF[3], aX[3];
		for ( int r = 0; r < 3; ++r )
		{
			aF[r] = hb.m[0][r] * fwdM[0] + hb.m[1][r] * fwdM[1] + hb.m[2][r] * fwdM[2];
			aX[r] = hb.m[0][r] * acrossM[0] + hb.m[1][r] * acrossM[1] + hb.m[2][r] * acrossM[2];
		}
		if ( !Orthonormal( aF, aX ) )
			return false;
		float aZ[3];
		Cross( aF, aX, aZ );

		// The controller's frame, with the tuning rotation applied in it.
		Matrix3x4 ctrl, tuneM, ctrlTuned;
		const Vector zero = { 0.0f, 0.0f, 0.0f };
		BodyAngleMatrix( ctrlAngles, ctrlOrigin, ctrl );
		BodyAngleMatrix( tune, zero, tuneM );
		BodyConcat( ctrl, tuneM, ctrlTuned );
		// Source matrix columns: 0 forward, 1 left, 2 up.
		float wF[3] = { ctrlTuned.m[0][0], ctrlTuned.m[1][0], ctrlTuned.m[2][0] };
		float wU[3] = { ctrlTuned.m[0][2], ctrlTuned.m[1][2], ctrlTuned.m[2][2] };
		if ( !Orthonormal( wF, wU ) )
			return false;
		float wZ[3];
		Cross( wF, wU, wZ );

		// R maps the hand's (forward, across, third) onto (fwd, up, third): R = B A^T.
		Matrix3x4 target;
		for ( int r = 0; r < 3; ++r )
			for ( int c = 0; c < 3; ++c )
				target.m[r][c] = wF[r] * aF[c] + wU[r] * aX[c] + wZ[r] * aZ[c];
		// The wrist, offset in the untuned controller frame.
		for ( int r = 0; r < 3; ++r )
			target.m[r][3] = ctrl.m[r][3] + ctrl.m[r][0] * offset.x - ctrl.m[r][1] * offset.y +
							 ctrl.m[r][2] * offset.z;

		// One rigid move for the whole side: delta = target * inverse(hand bind).
		Matrix3x4 handInv, delta;
		BodyInvertRigid( hb, handInv );
		BodyConcat( target, handInv, delta );

		float elbow[3] = { target.m[0][3], target.m[1][3], target.m[2][3] };
		const int fa = m_forearmBone[side];
		const int ua = m_upperArmBone[side];
		Matrix3x4 forearm;
		bool solved = false;
		if ( fa >= 0 )
		{
			// Rigid first: where the forearm would be bolted to the hand. Kept
			// for its TWIST, and as the fallback when there is no head pose.
			BodyConcat( delta, m_boneToModel[fa], forearm );
			m_emptyGun = emptyGun;
			if ( m_arm.enabled && m_haveHead && ua >= 0 )
				solved = SolveForearm( side, target, forearm );
			m_emptyGun = false;
			elbow[0] = forearm.m[0][3]; elbow[1] = forearm.m[1][3]; elbow[2] = forearm.m[2][3];
		}
		if ( solved )
			++m_ikSolves;
		const char letter = side ? 'R' : 'L';
		for ( int i = 0; i < m_numBones; ++i )
		{
			const bool mine = SideOf( m_boneName[i] ) == letter && IsHandPart( i );
			if ( i == fa && fa >= 0 )
			{
				m_boneToWorld[i] = forearm;
			}
			else if ( mine && m_fingerOf[i] >= 0 && m_parent[i] >= 0 && m_parent[i] < i )
			{
				// A finger joint: its bind-pose LOCAL transform, then the curl
				// about its own z, on top of the (already posed) parent. Source
				// stores parents before children, so the parent is done.
				Matrix3x4 local, curled, rz;
				RestLocal( i, local );
				CurlMatrix( m_curl[emptyGun ? 1 : 0], m_fingerOf[i], m_fingerSeg[i], rz );
				BodyConcat( local, rz, curled );
				BodyConcat( m_boneToWorld[m_parent[i]], curled, m_boneToWorld[i] );
			}
			else if ( mine )
			{
				BodyConcat( delta, m_boneToModel[i], m_boneToWorld[i] );
			}
		}
		if ( emptyGun )
		{
			m_sidePosed[side] = true;
			m_upperPosed[side] = false;
			if ( solved )
				PoseUpperArm( side );
			FoldHidden();
			++m_emptyGunHands;
			return true;
		}
		// A new frame: the controller side is posed, the gun side waits for the
		// gun (PoseFromGun, at the gun's draw) and stays folded away until then.
		m_sidePosed[side] = true;
		m_sidePosed[1 - side] = false;
		m_upperPosed[side] = m_upperPosed[1 - side] = false;
		m_fallback[0] = elbow[0]; m_fallback[1] = elbow[1]; m_fallback[2] = elbow[2];
		if ( solved )
			PoseUpperArm( side );
		FoldHidden();

		// Lighting is sampled at the render origin, so it goes to the hand.
		m_origin = { target.m[0][3], target.m[1][3], target.m[2][3] };
		m_angles = ctrlAngles;
		m_placed = true;
		++m_handPlacements;
		return true;
	}
	unsigned int HandPlacements() const { return m_handPlacements; }
	unsigned int IkSolves() const { return m_ikSolves; }

	// ---- THE GUN HAND: copied from the game's own animated hand ----------------
	//
	// Every first-person gun (v_magnum, v_assault_rifle, v_scattergun) carries a
	// full arm skeleton -- hidden by the mod's hands.vmt -- animated around the
	// gun by the game: grip, trigger finger, reloads. Measured 2026-12-20: its
	// hand and finger bones have the same axes as Blade's (bind-pose local
	// rotations agree within 1.5 degrees); only the proportions differ, the
	// viewmodel hand being ~20% bigger. So Blade's hand bone takes the game
	// hand's matrix outright, each finger joint takes the game's LOCAL rotation
	// with Blade's own bone offset (his hand stays his size), and the forearm is
	// solved by the arm IK like the off hand's.
	//
	// Matched by name: "NEW_Bip01_R_Finger21" <-> "ValveBiped.Bip01_R_Finger21".
	static const char* RigKey( const char* n )
	{
		const char* p = strstr( n, "Bip01_" );
		return p ? p : n;
	}
	// `vmNames` are the gun model's bone names; fills m_vmMap. Returns matches.
	int BuildGunMap( const char ( *vmNames )[64], int vmCount )
	{
		int matched = 0;
		for ( int i = 0; i < m_numBones; ++i )
		{
			m_vmMap[i] = m_vmMirror[i] = -1;
			const char* key = RigKey( m_boneName[i] );
			if ( key == m_boneName[i] )
				continue;   // not a Bip01 bone
			// The same bone on the other side: "Bip01_L_" <-> "Bip01_R_".
			char other[64];
			strncpy_s( other, key, _TRUNCATE );
			if ( strlen( other ) > 7 && other[7] == '_' )
			{
				if ( other[6] == 'L' || other[6] == 'l' ) other[6] = 'R';
				else if ( other[6] == 'R' || other[6] == 'r' ) other[6] = 'L';
			}
			for ( int j = 0; j < vmCount; ++j )
			{
				if ( m_vmMap[i] < 0 && _stricmp( key, RigKey( vmNames[j] ) ) == 0 )
				{
					m_vmMap[i] = j;
					++matched;
				}
				if ( m_vmMirror[i] < 0 && _stricmp( other, RigKey( vmNames[j] ) ) == 0 )
					m_vmMirror[i] = j;
			}
		}
		// A bone on the gun's centre line, for the mirror plane: the muzzle
		// (magnum, rifle), else the gun body (scattergun "scattergun", rifle
		// "gun"). -1 = mirror through the game's hand instead.
		m_gunCentre = -1;
		static const char* const centre[] = { "muzzle", "scattergun", "gun" };
		for ( int c = 0; c < 3 && m_gunCentre < 0; ++c )
			for ( int j = 0; j < vmCount; ++j )
			{
				const char* n = vmNames[j];
				const char* dot = strrchr( n, '.' );
				const char* tail = dot ? dot + 1 : n;
				if ( _strnicmp( tail, centre[c], strlen( centre[c] ) ) == 0 &&
					 !strstr( n, "Bip01" ) )
				{
					m_gunCentre = j;
					break;
				}
			}
		return matched;
	}
	int GunCentre() const { return m_gunCentre; }
	int GunRightHandIndex() const { return m_handBone[1] >= 0 ? m_vmMap[m_handBone[1]] : -1; }

	// Pose side `side` (0 left, 1 right) from the gun's bones this frame.
	//
	// MIRRORED, for left-handed play (2026-12-20): the gun is always the game's
	// right-handed model, so the hand on it in the LEFT controller is the game's
	// right hand reflected across the gun's centre plane onto Blade's LEFT hand.
	// Blade's left bones are his right ones with local z flipped (measured: the
	// same offsets with z negated), so a reflected right-hand matrix becomes a
	// left-hand one as  S * M * diag(1,1,-1)  -- S the plane reflection. Both
	// reflections together make it a proper rotation again.
	void GunBone( int j, const Matrix3x4* vm, bool mirror, const float* c, const float* n,
				  Matrix3x4& out ) const
	{
		out = vm[j];
		if ( !mirror )
			return;
		for ( int col = 0; col < 3; ++col )
		{
			const float dp = out.m[0][col] * n[0] + out.m[1][col] * n[1] + out.m[2][col] * n[2];
			const float s = ( col == 2 ) ? -1.0f : 1.0f;
			for ( int r = 0; r < 3; ++r )
				out.m[r][col] = s * ( out.m[r][col] - 2.0f * n[r] * dp );
		}
		const float pd = ( out.m[0][3] - c[0] ) * n[0] + ( out.m[1][3] - c[1] ) * n[1] +
						 ( out.m[2][3] - c[2] ) * n[2];
		for ( int r = 0; r < 3; ++r )
			out.m[r][3] -= 2.0f * n[r] * pd;
	}

	bool PoseFromGun( int side, const Matrix3x4* vm, int vmCount, bool mirror = false,
					  const float* planePoint = nullptr, const float* planeNormal = nullptr,
					  float maxJump = -1.0f )
	{
		if ( mirror && ( !planePoint || !planeNormal ) )
			return false;
		const int* map = mirror ? m_vmMirror : m_vmMap;
		const int hand = m_handBone[side];
		if ( hand < 0 || map[hand] < 0 || map[hand] >= vmCount )
			return false;
		const char want = side ? 'R' : 'L';
		const float* c = planePoint;
		const float* n = planeNormal;

		// The OFF hand only: the game's hand must be near where the controller
		// put Blade's. On a one-handed gun (the magnum) the game keeps its left
		// hand off-screen, and taking that pose made the hand vanish.
		if ( maxJump > 0.0f )
		{
			Matrix3x4 cand;
			GunBone( map[hand], vm, mirror, c, n, cand );
			float dd = 0.0f;
			for ( int k = 0; k < 3; ++k )
			{
				const float e = cand.m[k][3] - m_boneToWorld[hand].m[k][3];
				dd += e * e;
			}
			m_lastOffGap = sqrtf( dd );
			if ( m_lastOffGap > maxJump )
				return false;
		}

		GunBone( map[hand], vm, mirror, c, n, m_boneToWorld[hand] );
		Matrix3x4 handInv, delta;
		BodyInvertRigid( m_boneToModel[hand], handInv );
		BodyConcat( m_boneToWorld[hand], handInv, delta );

		const int fa = m_forearmBone[side];
		for ( int i = 0; i < m_numBones; ++i )
		{
			if ( i == hand || i == fa || SideOf( m_boneName[i] ) != want || !IsHandPart( i ) )
				continue;
			const int p = m_parent[i];
			if ( m_fingerOf[i] >= 0 && p >= 0 && p < i && map[i] >= 0 && map[p] >= 0 &&
				 map[i] < vmCount && map[p] < vmCount )
			{
				// The game's local rotation, Blade's local offset.
				Matrix3x4 gp, gi, vpInv, vmLocal, bpInv, bladeLocal;
				GunBone( map[p], vm, mirror, c, n, gp );
				GunBone( map[i], vm, mirror, c, n, gi );
				BodyInvertRigid( gp, vpInv );
				BodyConcat( vpInv, gi, vmLocal );
				BodyInvertRigid( m_boneToModel[p], bpInv );
				BodyConcat( bpInv, m_boneToModel[i], bladeLocal );
				// The game's joint POSITIONS too, by default (body_gun_lengths):
				// tested 2026-12-20, Blade's own lengths curled his fingers into
				// and past the grip -- the game's pose was animated for its own
				// joint spacing (bases ~5 units out, Blade's ~4).
				if ( !m_gameLengths )
					for ( int r = 0; r < 3; ++r )
						vmLocal.m[r][3] = bladeLocal.m[r][3];
				BodyConcat( m_boneToWorld[p], vmLocal, m_boneToWorld[i] );
			}
			else
			{
				// Attachments and weapon joints: rigid with the hand.
				BodyConcat( delta, m_boneToModel[i], m_boneToWorld[i] );
			}
		}

		// The forearm: rigid for its twist, then the arm IK.
		if ( fa >= 0 )
		{
			Matrix3x4 forearm;
			BodyConcat( delta, m_boneToModel[fa], forearm );
			bool solved = false;
			if ( m_arm.enabled && m_haveHead && m_upperArmBone[side] >= 0 )
				solved = SolveForearm( side, m_boneToWorld[hand], forearm );
			m_boneToWorld[fa] = forearm;
			m_sidePosed[side] = true;
			m_upperPosed[side] = false;
			if ( solved )
				PoseUpperArm( side );
		}
		else
		{
			m_sidePosed[side] = true;
		}
		FoldHidden();
		++m_gunPoses;
		if ( m_gunDumps > 0 )
		{
			--m_gunDumps;
			DumpGunHand( side, vm, vmCount, mirror, c, n );
		}
		return true;
	}

	// One-shot numbers for "the fingers look mangled": for each finger joint,
	// how far the game bends it from Blade's rest (the game's local rotation
	// against Blade's bind local), the determinant of the matrix Blade gets
	// (+1 = a proper rotation, -1 = turned inside out), and how far the joint
	// lands from where its parent's bind offset says it should.
	void DumpGunHand( int side, const Matrix3x4* vm, int vmCount, bool mirror, const float* c,
					  const float* n )
	{
		const int* map = mirror ? m_vmMirror : m_vmMap;
		const char want = side ? 'R' : 'L';
		Log( "body proof: --- gun hand dump (Blade's %s hand, %s) ---", side ? "RIGHT" : "LEFT",
			 mirror ? "mirrored from the game's right" : "the game's own" );
		for ( int i = 0; i < m_numBones; ++i )
		{
			if ( SideOf( m_boneName[i] ) != want || !IsHandPart( i ) )
				continue;
			const int p = m_parent[i];
			const Matrix3x4& w = m_boneToWorld[i];
			const float det =
				w.m[0][0] * ( w.m[1][1] * w.m[2][2] - w.m[1][2] * w.m[2][1] ) -
				w.m[0][1] * ( w.m[1][0] * w.m[2][2] - w.m[1][2] * w.m[2][0] ) +
				w.m[0][2] * ( w.m[1][0] * w.m[2][1] - w.m[1][1] * w.m[2][0] );
			float bend = -1.0f, gap = -1.0f;
			if ( p >= 0 && map[i] >= 0 && map[p] >= 0 && map[i] < vmCount && map[p] < vmCount )
			{
				Matrix3x4 gp, gi, gpInv, gl, bpInv, bl;
				GunBone( map[p], vm, mirror, c, n, gp );
				GunBone( map[i], vm, mirror, c, n, gi );
				BodyInvertRigid( gp, gpInv );
				BodyConcat( gpInv, gi, gl );
				BodyInvertRigid( m_boneToModel[p], bpInv );
				BodyConcat( bpInv, m_boneToModel[i], bl );
				float tr = 0.0f;
				for ( int r = 0; r < 3; ++r )
					for ( int k = 0; k < 3; ++k )
						tr += gl.m[r][k] * bl.m[r][k];
				float cs = ( tr - 1.0f ) * 0.5f;
				cs = cs > 1.0f ? 1.0f : ( cs < -1.0f ? -1.0f : cs );
				bend = acosf( cs ) * 57.2957795f;
				// The game's own joint offset vs Blade's -- proportions.
				gap = sqrtf( gl.m[0][3] * gl.m[0][3] + gl.m[1][3] * gl.m[1][3] +
							 gl.m[2][3] * gl.m[2][3] );
			}
			Log( "  %-34s game map %3d | bent %6.1f deg from Blade's rest | det %+.3f | game "
				 "offset %5.2f, Blade's %5.2f",
				 m_boneName[i], map[i], bend, det, gap,
				 p >= 0 ? BoneGap( i, p ) : 0.0f );
		}
	}
	float LastOffGap() const { return m_lastOffGap; }
	void SetGameLengths( bool on ) { m_gameLengths = on; }
	bool GameLengths() const { return m_gameLengths; }
	unsigned int GunPoses() const { return m_gunPoses; }

	// ---- A HAND FROM THE POSE TOOL ---------------------------------------------
	//
	// The pose in sinvr_grips.ini, built on Blade's own skeleton -- the rules are
	// in grip_pose.h ("keep both the same" with the tool). `srcSide` is the side
	// the pose was authored for: 1 = the right (gun) hand, 0 = the left
	// (support) hand. Mirrored, it lands on the other side -- see grip_pose.h.
	static void Reflect( const Matrix3x4& in, const float* c, const float* n, Matrix3x4& out )
	{
		out = in;
		for ( int col = 0; col < 3; ++col )
		{
			const float dp = out.m[0][col] * n[0] + out.m[1][col] * n[1] + out.m[2][col] * n[2];
			const float s = ( col == 2 ) ? -1.0f : 1.0f;
			for ( int r = 0; r < 3; ++r )
				out.m[r][col] = s * ( out.m[r][col] - 2.0f * n[r] * dp );
		}
		const float pd = ( out.m[0][3] - c[0] ) * n[0] + ( out.m[1][3] - c[1] ) * n[1] +
						 ( out.m[2][3] - c[2] ) * n[2];
		for ( int r = 0; r < 3; ++r )
			out.m[r][3] -= 2.0f * n[r] * pd;
	}

	static void JointMatrix( int finger, const GripJoint& j, float extraBend, Matrix3x4& out )
	{
		const float d2r = 0.01745329252f;
		const float s = ( finger == 0 ) ? 1.0f : -1.0f;
		const float a = s * ( j.bend + extraBend ) * d2r, b = j.spread * d2r, t = j.twist * d2r;
		Matrix3x4 rz = {}, ry = {}, rx = {}, tmp;
		rz.m[0][0] = cosf( a ); rz.m[0][1] = -sinf( a ); rz.m[1][0] = sinf( a ); rz.m[1][1] = cosf( a );
		rz.m[2][2] = 1.0f;
		ry.m[0][0] = cosf( b ); ry.m[0][2] = sinf( b ); ry.m[2][0] = -sinf( b ); ry.m[2][2] = cosf( b );
		ry.m[1][1] = 1.0f;
		rx.m[0][0] = 1.0f; rx.m[1][1] = cosf( t ); rx.m[1][2] = -sinf( t ); rx.m[2][1] = sinf( t );
		rx.m[2][2] = cosf( t );
		BodyConcat( rz, ry, tmp );
		BodyConcat( tmp, rx, out );
	}

	bool PoseFromGrip( int srcSide, const GripHand& h, const Matrix3x4& frameWorld, bool mirror,
					   float triggerPull = 0.0f, float triggerDeg = 0.0f )
	{
		const int hand = m_handBone[srcSide];
		if ( !h.valid || hand < 0 )
			return false;
		const char srcLetter = srcSide ? 'R' : 'L';
		const int dstSide = mirror ? 1 - srcSide : srcSide;
		const int dstHand = m_handBone[dstSide];
		if ( dstHand < 0 )
			return false;

		// The authored side, into scratch.
		Matrix3x4 local;
		const QAngle ang = { h.pose[3], h.pose[4], h.pose[5] };
		const Vector pos = { h.pose[0], h.pose[1], h.pose[2] };
		BodyAngleMatrix( ang, pos, local );
		BodyConcat( frameWorld, local, m_tmp[hand] );
		Matrix3x4 handInv, delta;
		BodyInvertRigid( m_boneToModel[hand], handInv );
		BodyConcat( m_tmp[hand], handInv, delta );
		const int fa = m_forearmBone[srcSide];
		for ( int i = 0; i < m_numBones; ++i )
		{
			if ( i == hand || i == fa || SideOf( m_boneName[i] ) != srcLetter || !IsHandPart( i ) )
				continue;
			const int p = m_parent[i];
			if ( m_fingerOf[i] >= 0 && p >= 0 && p < i )
			{
				Matrix3x4 bindLocal, jm, posed;
				RestLocal( i, bindLocal );
				const int f = m_fingerOf[i];
				const float extra = ( f == 1 ) ? triggerPull * triggerDeg : 0.0f;
				JointMatrix( f, h.joints[f][m_fingerSeg[i]], extra, jm );
				BodyConcat( bindLocal, jm, posed );
				BodyConcat( m_tmp[p], posed, m_tmp[i] );
			}
			else
			{
				BodyConcat( delta, m_boneToModel[i], m_tmp[i] );
			}
		}

		// Onto the drawn side, reflected for left-handed play.
		const float c[3] = { frameWorld.m[0][3], frameWorld.m[1][3], frameWorld.m[2][3] };
		const float n[3] = { frameWorld.m[0][1], frameWorld.m[1][1], frameWorld.m[2][1] };
		for ( int i = 0; i < m_numBones; ++i )
		{
			if ( i == fa || SideOf( m_boneName[i] ) != srcLetter || !IsHandPart( i ) )
				continue;
			const int dst = mirror ? m_mirror[i] : i;
			if ( dst < 0 )
				continue;
			if ( mirror )
				Reflect( m_tmp[i], c, n, m_boneToWorld[dst] );
			else
				m_boneToWorld[dst] = m_tmp[i];
		}

		// The forearm, the arm IK and the upper arm, as for the game's hand.
		Matrix3x4 dInv, dDelta;
		BodyInvertRigid( m_boneToModel[dstHand], dInv );
		BodyConcat( m_boneToWorld[dstHand], dInv, dDelta );
		const int dfa = m_forearmBone[dstSide];
		m_sidePosed[dstSide] = true;
		m_upperPosed[dstSide] = false;
		if ( dfa >= 0 )
		{
			Matrix3x4 forearm;
			BodyConcat( dDelta, m_boneToModel[dfa], forearm );
			bool solved = false;
			if ( m_arm.enabled && m_haveHead && m_upperArmBone[dstSide] >= 0 )
				solved = SolveForearm( dstSide, m_boneToWorld[dstHand], forearm );
			m_boneToWorld[dfa] = forearm;
			if ( solved )
				PoseUpperArm( dstSide );
		}
		FoldHidden();
		++m_gripPoses;
		return true;
	}
	unsigned int GripPoses() const { return m_gripPoses; }

	// The middle of the palm in the hand bone's own space: halfway from the
	// hand bone to its middle finger's base. Guns scale about this point, so
	// the grip stays in the hand (grip_pose.h `scale`).
	bool PalmLocal( int side, float out[3] ) const
	{
		const int h = m_handBone[side];
		if ( h < 0 )
			return false;
		for ( int i = 0; i < m_numBones; ++i )
		{
			if ( m_parent[i] != h || m_fingerOf[i] != 2 || m_fingerSeg[i] != 0 )
				continue;
			Matrix3x4 hInv, local;
			BodyInvertRigid( m_boneToModel[h], hInv );
			BodyConcat( hInv, m_boneToModel[i], local );
			for ( int k = 0; k < 3; ++k )
				out[k] = 0.5f * local.m[k][3];
			return true;
		}
		return false;
	}
	// The skeleton tool's moves are Blade's; the others keep their own joints.
	void SetBladeSkeleton( bool on ) { m_bladeSkeleton = on; }
	// The skeleton tool's joint moves (skeleton_fix.h). Rebuilds the bind pose
	// the posing uses from the file's original, every time the file changes.
	// Returns how many bones moved.
	int ApplySkeleton( const SkeletonFix& sk )
	{
		if ( !m_bladeSkeleton )
			return 0;
		memcpy( m_boneToModel, m_bindOrig, sizeof( Matrix3x4 ) * m_numBones );
		memset( m_hasFix, 0, sizeof( m_hasFix ) );
		m_fixCount = 0;
		for ( int e = 0; e < sk.Count(); ++e )
		{
			const SkeletonMove& mv = sk.Move( e );
			int i = -1;
			for ( int j = 0; j < m_numBones; ++j )
				if ( _stricmp( m_boneName[j], mv.bone ) == 0 )
					i = j;
			if ( i < 0 || SideOf( m_boneName[i] ) != 'R' || !IsHandPart( i ) )
				continue;
			for ( int pass = 0; pass < 2; ++pass )
			{
				const int b = pass ? m_mirror[i] : i;
				const int h = m_handBone[pass ? 0 : 1];
				if ( b < 0 || h < 0 )
					continue;
				const float d[3] = { mv.d[0], mv.d[1], pass ? -mv.d[2] : mv.d[2] };
				for ( int r = 0; r < 3; ++r )
					m_boneToModel[b].m[r][3] += m_bindOrig[h].m[r][0] * d[0] +
												m_bindOrig[h].m[r][1] * d[1] +
												m_bindOrig[h].m[r][2] * d[2];
				Matrix3x4 movedInv;
				BodyInvertRigid( m_boneToModel[b], movedInv );
				BodyConcat( movedInv, m_bindOrig[b], m_fix[b] );
				if ( !m_hasFix[b] )
				{
					m_hasFix[b] = true;
					++m_fixCount;
				}
			}
		}
		// The forearm length follows a moved wrist.
		const int s = ( m_keepSide == 'R' ) ? 1 : 0;
		if ( m_forearmBone[s] >= 0 && m_handBone[s] >= 0 )
			m_foreLen = BoneGap( m_forearmBone[s], m_handBone[s] );
		return m_fixCount;
	}

	int HandBone( int side ) const { return m_handBone[side]; }
	int ParentOf( int i ) const { return i >= 0 && i < m_numBones ? m_parent[i] : -1; }
	// For the tool's snapshot: Blade's bones exactly as last posed.
	const char* BoneName( int i ) const { return m_boneName[i]; }
	const Matrix3x4& BoneWorld( int i ) const { return m_boneToWorld[i]; }
	const Matrix3x4& BindOf( int i ) const { return m_boneToModel[i]; }
	int GunMapped( int side, bool mirror = false ) const
	{
		const int h = m_handBone[side];
		return ( h >= 0 && ( mirror ? m_vmMirror[h] : m_vmMap[h] ) >= 0 ) ? 1 : 0;
	}

	// ---- THE UPPER ARMS, and folding away everything else -------------------
	//
	// Reported 2026-12-20 (screenshot): with the hands far apart, the hidden
	// body drew huge stretched skin triangles between them. Hidden bones were
	// folded onto each side's ELBOW, so any triangle joining a bone of one
	// side to the chest or the other side spanned the gap between the elbows.
	//
	// Now each posed side shows its upper arm, from the estimated shoulder to
	// the solved elbow, and every hidden bone folds onto ONE LINE: its side's
	// shoulder point, or the midpoint of the two for the head, spine and legs.
	// A triangle whose corners all lie on one line has no area, so nothing
	// hidden can show however far apart the hands are.
	void ShoulderPoint( int side, float S[3] ) const
	{
		if ( ( m_puppet || ( m_shrugged[side] && Outside() ) ) && m_upperArmBone[side] >= 0 )
		{
			for ( int k = 0; k < 3; ++k )
				S[k] = m_puppetWorld[m_upperArmBone[side]].m[k][3];
			return;
		}
		if ( m_show >= kShowFull && m_torsoValid && m_upperArmBone[side] >= 0 )
		{
			const Matrix3x4& u = m_boneToModel[m_upperArmBone[side]];
			for ( int k = 0; k < 3; ++k )
				S[k] = m_torso.m[k][0] * u.m[0][3] + m_torso.m[k][1] * u.m[1][3] +
					   m_torso.m[k][2] * u.m[2][3] + m_torso.m[k][3];
			return;
		}
		const float yaw = m_headYaw * 0.01745329252f;
		const float bf[3] = { cosf( yaw ), sinf( yaw ), 0.0f };
		const float br[3] = { sinf( yaw ), -cosf( yaw ), 0.0f };   // Source's right
		const float sgn = ( side == 0 ) ? -1.0f : 1.0f;            // outward
		const float h[3] = { m_head.x, m_head.y, m_head.z };
		for ( int k = 0; k < 3; ++k )
			S[k] = h[k] + br[k] * sgn * m_arm.out - bf[k] * m_arm.back -
				   ( k == 2 ? m_arm.down : 0.0f );
	}

	// An animated character's upper arm: swung from where the shoulder blade holds it,
	// and rolled only as far as the elbow's own bend asks. By the forearm, as in first
	// person, the hand's whole roll arrives at the shoulder and wrings it.
	void PuppetArmRoll( int side, const float along[3], float y[3] ) const
	{
		const int ua = m_upperArmBone[side], fa = m_forearmBone[side], cl = m_parent[ua];
		if ( cl < 0 )
			return;
		float x[3] = { along[0], along[1], along[2] };
		const float l = sqrtf( Dot3( x, x ) );
		if ( l < 0.01f )
			return;
		for ( int k = 0; k < 3; ++k )
			x[k] /= l;
		Matrix3x4 inv, local, rest, swing, held;
		BodyInvertRigid( m_boneToModel[cl], inv );
		BodyConcat( inv, m_boneToModel[ua], local );
		BodyConcat( m_puppetWorld[cl], local, rest );
		const float rx[3] = { rest.m[0][0], rest.m[1][0], rest.m[2][0] };
		RotationBetween( rx, x, swing );
		BodyConcat( swing, rest, held );
		for ( int k = 0; k < 3; ++k )
			y[k] = held.m[k][1];
		// The hinge: across both bones at rest, and across both now.
		const Matrix3x4 &bu = m_boneToModel[ua], &bf = m_boneToModel[fa], &f = m_boneToWorld[fa];
		const float b0[3] = { bu.m[0][0], bu.m[1][0], bu.m[2][0] }, b1[3] = { bf.m[0][0], bf.m[1][0], bf.m[2][0] };
		const float f1[3] = { f.m[0][0], f.m[1][0], f.m[2][0] };
		float h0[3], h[3], hl[3], hw[3];
		Cross( b0, b1, h0 );
		Cross( x, f1, h );
		const float s0 = sqrtf( Dot3( h0, h0 ) ), s = sqrtf( Dot3( h, h ) );
		if ( s0 < 0.02f || s < 0.02f )
			return;
		for ( int c = 0; c < 3; ++c )
			hl[c] = ( bu.m[0][c] * h0[0] + bu.m[1][c] * h0[1] + bu.m[2][c] * h0[2] ) / s0;
		Rotate( held, hl, hw );
		float side3[3];
		Cross( hw, h, side3 );
		float a = atan2f( Dot3( side3, x ), Dot3( hw, h ) );
		const float bent = s > 0.5f ? 1.0f : s / 0.5f;
		a = kArmRollMax * tanhf( a * kArmRollShare / kArmRollMax ) * bent * bent * ( 3.0f - 2.0f * bent );
		float z[3];
		Cross( x, y, z );
		const float ca = cosf( a ), sa = sinf( a );
		for ( int k = 0; k < 3; ++k )
			y[k] = y[k] * ca + z[k] * sa;
	}
	static constexpr float kArmRollShare = 0.3f, kArmRollMax = 0.6f;
	static constexpr float kShrugShare = 0.35f, kShrugMax = 0.45f;

	// Shoulder to the solved elbow, twisted to match the forearm.
	void PoseUpperArm( int side )
	{
		const int ua = m_upperArmBone[side], fa = m_forearmBone[side];
		if ( ua < 0 || fa < 0 )
			return;
		float S[3];
		ShoulderPoint( side, S );
		const Matrix3x4& f = m_boneToWorld[fa];
		// The upper arm the forearm implies (bind-pose elbow angle) -- for its y.
		Matrix3x4 uaInv, local, localInv, implied;
		BodyInvertRigid( m_boneToModel[ua], uaInv );
		BodyConcat( uaInv, m_boneToModel[fa], local );
		BodyInvertRigid( local, localInv );
		BodyConcat( f, localInv, implied );
		float x[3], y[3], z[3];
		for ( int k = 0; k < 3; ++k )
		{
			x[k] = f.m[k][3] - S[k];
			y[k] = implied.m[k][1];
		}
		const bool whole = m_puppet || ( m_shrugged[side] && Outside() );
		const float reach = sqrtf( Dot3( x, x ) );
		if ( whole )
			PuppetArmRoll( side, x, y );
		if ( !Orthonormal( x, y ) )
			return;
		Cross( x, y, z );
		Matrix3x4& u = m_boneToWorld[ua];
		for ( int k = 0; k < 3; ++k )
		{
			u.m[k][0] = x[k];
			u.m[k][1] = y[k];
			u.m[k][2] = z[k];
			u.m[k][3] = f.m[k][3] - x[k] * m_upperLen;
		}
		// A hand further out than the arm goes (yours may be longer): the arm gives,
		// rather than come out of its shoulder.
		if ( whole && reach > 1.0f && m_upperLen > 1.0f )
		{
			float s = reach / m_upperLen;
			s = s < 0.85f ? 0.85f : s > 1.35f ? 1.35f : s;
			for ( int k = 0; k < 3; ++k )
			{
				u.m[k][0] = x[k] * s;
				u.m[k][3] = f.m[k][3] - x[k] * m_upperLen * s;
			}
		}
		m_upperPosed[side] = true;
	}

	void FoldHidden()
	{
		const bool full = m_show >= kShowFull && m_torsoValid;
		float pts[3][3];   // [0] left anchor, [1] right anchor, [2] between
		if ( m_haveHead && m_arm.enabled )
		{
			for ( int s = 0; s < 2; ++s )
			{
				ShoulderPoint( s, pts[s] );
				// Hands fold onto the wrist, forearms onto the elbow.
				const int at = !m_sidePosed[s]              ? -1
							 : ( m_show <= kShowHands )     ? m_handBone[s]
							 : ( m_show == kShowForearms )  ? m_forearmBone[s]
															: -1;
				if ( at >= 0 )
					for ( int k = 0; k < 3; ++k )
						pts[s][k] = m_boneToWorld[at].m[k][3];
			}
			for ( int k = 0; k < 3; ++k )
				pts[2][k] = 0.5f * ( pts[0][k] + pts[1][k] );
		}
		else
		{
			// No head pose: everything to one point, as before the arm IK.
			for ( int q = 0; q < 3; ++q )
				for ( int k = 0; k < 3; ++k )
					pts[q][k] = m_fallback[k];
		}
		// The head turns about its own joint, which the chest carries.
		const bool drawHead = full && m_drawHead && m_headBone >= 0;
		Matrix3x4 headM = {};
		if ( drawHead )
		{
			Matrix3x4 look, face, turn;
			BodyAngleMatrix( m_headAngles, Vector{ 0.0f, 0.0f, 0.0f }, look );
			BodyAngleMatrix( QAngle{ 0.0f, 90.0f, 0.0f }, Vector{ 0.0f, 0.0f, 0.0f }, face );   // models face -y
			BodyConcat( look, face, turn );   // not into an input
			const Matrix3x4& h = m_boneToModel[m_headBone];
			const float joint[3] = { h.m[0][3], h.m[1][3], h.m[2][3] };
			float at[3];
			Transform( m_torso, joint, at );
			Place( turn, joint, at, headM );
		}
		for ( int i = 0; i < m_numBones; ++i )
		{
			const char s = SideOf( m_boneName[i] );
			const int si = ( s == 'R' ) ? 1 : ( s == 'L' ) ? 0 : -1;
			const bool armPart = si >= 0 && ( IsHandPart( i ) || i == m_upperArmBone[si] );
			if ( si >= 0 && m_sidePosed[si] && armPart )
			{
				bool keep = true;
				if ( i == m_upperArmBone[si] )
					keep = m_upperPosed[si] && m_show >= kShowArms;
				else if ( NameHas( m_boneName[i], "Forearm" ) )
					keep = m_show >= kShowForearms;
				if ( keep )
					continue;
			}
			if ( m_puppet )
			{
				m_boneToWorld[i] = m_puppetWorld[i];
				if ( m_softOf[i] >= 0 )
					m_softPart[m_softOf[i]].Apply( m_boneToWorld[i].m, i != m_softBone[m_softOf[i]] );
				continue;
			}
			// Full body: the torso, legs and collarbones from the bind pose.
			// Walking legs: each leg bone is its parent's pose times Blade's own
			// bind offset with the animation's local rotation (Source's way of
			// putting a shared animation on a model). Parents come first.
			if ( full && !armPart && !m_isHead[i] )
			{
				if ( si >= 0 && m_shrugged[si] && UnderShoulder( i, si ) )
					m_boneToWorld[i] = m_puppetWorld[i];
				else if ( m_legOf[i] >= 0 )
				{
					PoseLegModel( i );
					BodyConcat( m_lower, m_legModel[i], m_boneToWorld[i] );
				}
				else
				{
					BodyConcat( SegmentOf( i ), m_boneToModel[i], m_boneToWorld[i] );
					if ( m_softOf[i] >= 0 )
						m_softPart[m_softOf[i]].Apply( m_boneToWorld[i].m, i != m_softBone[m_softOf[i]] );
				}
				// The legs and pelvis reach from the hip joint to the floor (SetFloor).
				if ( m_seg[i] == 0 && m_legScale != 1.0f )
				{
					Matrix3x4& w = m_boneToWorld[i];
					for ( int c = 0; c < 3; ++c )
						w.m[2][c] *= m_legScale;
					w.m[2][3] = m_hipZ + ( w.m[2][3] - m_hipZ ) * m_legScale;
				}
				// Crouched: the solved legs and the tipped pelvis take over.
				if ( m_seg[i] == 0 && m_ikWeight > 0.0f )
				{
					Matrix3x4& w = m_boneToWorld[i];
					Matrix3x4 k;
					if ( m_legOf[i] >= 0 )
						k = m_legIK[m_legOf[i]];
					else
						BodyConcat( m_pelvis, m_boneToModel[i], k );
					for ( int r = 0; r < 3; ++r )
						for ( int c = 0; c < 4; ++c )
							w.m[r][c] += ( k.m[r][c] - w.m[r][c] ) * m_ikWeight;
				}
				continue;
			}
			if ( drawHead && m_isHead[i] )
			{
				BodyConcat( i == m_neckBone ? m_torso : headM, m_boneToModel[i], m_boneToWorld[i] );
				continue;
			}
			const float* at = ( full && m_isHead[i] ) ? m_neckW : pts[si >= 0 ? si : 2];
			Matrix3x4& m = m_boneToWorld[i];
			memset( &m, 0, sizeof( m ) );
			m.m[0][3] = at[0]; m.m[1][3] = at[1]; m.m[2][3] = at[2];
		}
		// Last, the bones Blade does not have: they go where their parent went,
		// folded away with it when it is hidden. Parents come first.
		for ( int i = 0; i < m_numBones; ++i )
		{
			if ( !m_rides[i] )
				continue;
			const int p = m_parent[i];
			Matrix3x4 pInv, bindLocal;
			BodyInvertRigid( m_boneToModel[p], pInv );
			BodyConcat( pInv, m_boneToModel[i], bindLocal );
			BodyConcat( m_boneToWorld[p], bindLocal, m_boneToWorld[i] );
		}
		PoseGlutes();
	}

	// The shoulder blade of `side`, or on it.
	bool UnderShoulder( int i, int side ) const
	{
		const int cl = m_upperArmBone[side] >= 0 ? m_parent[m_upperArmBone[side]] : -1;
		while ( i > cl )
			i = m_parent[i];
		return cl >= 0 && i == cl;
	}

	static void QuatToMatrix( const LegAnimator::Quat& q, Matrix3x4& m )
	{
		const float x = q.x, y = q.y, z = q.z, w = q.w;
		m.m[0][0] = 1.0f - 2.0f * ( y * y + z * z );
		m.m[1][0] = 2.0f * ( x * y + w * z );
		m.m[2][0] = 2.0f * ( x * z - w * y );
		m.m[0][1] = 2.0f * ( x * y - w * z );
		m.m[1][1] = 1.0f - 2.0f * ( x * x + z * z );
		m.m[2][1] = 2.0f * ( y * z + w * x );
		m.m[0][2] = 2.0f * ( x * z + w * y );
		m.m[1][2] = 2.0f * ( y * z - w * x );
		m.m[2][2] = 1.0f - 2.0f * ( x * x + y * y );
		m.m[0][3] = m.m[1][3] = m.m[2][3] = 0.0f;
	}

	bool IsHandPart( int i ) const
	{
		const char* n = m_boneName[i];
		return NameHas( n, "Forearm" ) || NameHas( n, "Hand" ) || NameHas( n, "Finger" ) ||
			   NameHas( n, "Anim_Attachment" );
	}

	// ---- FINGERS --------------------------------------------------------------
	//
	// Curl per finger, [0] thumb .. [4] pinky, 0 = Blade's relaxed bind pose,
	// 1 = closed, from SteamVR's skeletal summary. Measured from blade.mdl
	// (2026-12-20), the same on both hands: every finger joint bends about its
	// own z, with local y pointing to the BACK of the hand, so a curl swings x
	// towards -y. The thumb's x/y span the palm plane with y towards the pinky,
	// so it sweeps across the palm the other way, towards +y.
	// Two sets: the off hand's, and the gun hand's for when it is empty.
	void SetCurl( const float curl[5], bool gunHand = false )
	{
		for ( int f = 0; f < 5; ++f )
		{
			float c = curl[f];
			m_curl[gunHand ? 1 : 0][f] = c < 0.0f ? 0.0f : ( c > 1.0f ? 1.0f : c );
		}
		++m_curlUpdates;
	}
	const float* Curl() const { return m_curl[0]; }
	unsigned int CurlUpdates() const { return m_curlUpdates; }

	void CurlMatrix( const float curl[5], int finger, int seg, Matrix3x4& out ) const
	{
		// Degrees at full curl: base, middle, tip.
		static const float kFinger[3] = { 70.0f, 95.0f, 60.0f };
		static const float kThumb[3] = { 35.0f, 30.0f, 35.0f };
		const float maxDeg = ( finger == 0 ) ? kThumb[seg] : kFinger[seg];
		const float sign = ( finger == 0 ) ? 1.0f : -1.0f;
		const float a = sign * maxDeg * curl[finger] * 0.01745329252f;
		const float c = cosf( a ), s = sinf( a );
		memset( &out, 0, sizeof( out ) );
		out.m[0][0] = c;  out.m[0][1] = -s;
		out.m[1][0] = s;  out.m[1][1] = c;
		out.m[2][2] = 1.0f;
	}
	float UpperArmLength() const { return m_upperLen; }
	float ForearmLength() const { return m_foreLen; }

	int NumBones() const { return m_numBones; }
	int FlexCount() const { return m_numFlex; }

	// Places the model and rebuilds its bones in world space.
	void Place( const Vector& origin, const QAngle& angles )
	{
		m_origin = origin;
		m_angles = angles;
		Matrix3x4 modelToWorld;
		BodyAngleMatrix( angles, origin, modelToWorld );
		for ( int i = 0; i < m_numBones; ++i )
			BodyConcat( modelToWorld, m_boneToModel[i], m_boneToWorld[i] );

		if ( m_handsOnly && HaveElbows() )
		{
			// Each collapsed bone: no rotation or scale at all, only the elbow it
			// collapses to. Read before anything is overwritten -- the elbows are
			// forearm bones, which are kept.
			float elbow[2][3];
			for ( int s = 0; s < 2; ++s )
			{
				const Matrix3x4& fa = m_boneToWorld[s == 0 ? m_leftElbow : m_rightElbow];
				elbow[s][0] = fa.m[0][3];
				elbow[s][1] = fa.m[1][3];
				elbow[s][2] = fa.m[2][3];
			}
			for ( int i = 0; i < m_numBones; ++i )
			{
				if ( m_keep[i] )
					continue;
				const float* p = elbow[m_collapseRight[i] ? 1 : 0];
				Matrix3x4& m = m_boneToWorld[i];
				memset( &m, 0, sizeof( m ) );
				m.m[0][3] = p[0];
				m.m[1][3] = p[1];
				m.m[2][3] = p[2];
			}
		}
		m_placed = true;
	}
	bool Placed() const { return m_placed; }
	const Vector& Origin() const { return m_origin; }
	const QAngle& Angles() const { return m_angles; }

	void LogCalls() const
	{
		char line[1024] = "";
		for ( int i = 0; i < kBodyMethodCount; ++i )
		{
			if ( !m_calls[i] )
				continue;
			const size_t len = strlen( line );
			_snprintf_s( line + len, sizeof( line ) - len, _TRUNCATE, "%s%s x%u",
						 len ? ", " : "", BodyMethodName( i ), m_calls[i] );
		}
		Log( "body proof: renderable calls -- %s", line[0] ? line : "(none yet)" );
		if ( m_sawSetupBones )
			Log( "body proof: first SetupBones(maxBones=%d, boneMask=0x%X, time=%.2f) | our bones %d"
				 " | %u call(s) refused as malformed -- refused calls mean the layout is wrong",
				 m_firstMaxBones, m_firstBoneMask, m_firstTime, m_numBones, m_badSetupBones );
	}

private:
	void Count( int i ) const { ++m_calls[i]; }

	static bool NameHas( const char* name, const char* part )
	{
		return name && strstr( name, part ) != nullptr;
	}

	// An animated character's elbow, swung round the line from shoulder to hand to where
	// the wrist bends least, but not far from where an elbow hangs. The arm stays whole;
	// moving the elbow off it, as the wrist cap below does, pulls it from the shoulder.
	static void SwingElbow( const float dir[3], const float S[3], const float W[3], float a, float b, float cosA,
							float sinA, const Matrix3x4& rigid, float perp[3] )
	{
		float across[3];
		Cross( dir, perp, across );
		const auto Cost = [&]( float t ) {
			float c = 0.0f;
			for ( int k = 0; k < 3; ++k )
			{
				const float p = perp[k] * cosf( t ) + across[k] * sinf( t );
				c += ( W[k] - S[k] - a * ( cosA * dir[k] + sinA * p ) ) / b * rigid.m[k][0];
			}
			c = c > 1.0f ? 1.0f : c < -1.0f ? -1.0f : c;
			const float bend = acosf( c );
			const float over = bend > 0.45f ? bend - 0.45f : 0.0f;
			return over * over + 0.22f * t * t;
		};
		float best = 0.0f, least = 1e9f;
		for ( int i = -12; i <= 12; ++i )
		{
			const float t = i * 0.12f, v = Cost( t );
			if ( v < least )
			{
				least = v;
				best = t;
			}
		}
		for ( float step = 0.06f; step > 0.002f; step *= 0.5f )
		{
			const float l = Cost( best - step ), r = Cost( best + step );
			if ( l < least && l <= r )
			{
				least = l;
				best -= step;
			}
			else if ( r < least )
			{
				least = r;
				best += step;
			}
		}
		for ( int k = 0; k < 3; ++k )
			perp[k] = perp[k] * cosf( best ) + across[k] * sinf( best );
	}

	// The forearm from an elbow solved off the estimated shoulder. `forearm`
	// comes in as the rigid placement (its twist is kept) and goes out solved.
	bool SolveForearm( int side, const Matrix3x4& handWorld, Matrix3x4& forearm )
	{
		const float a = m_upperLen, b = m_foreLen;
		if ( a < 1.0f || b < 1.0f )
			return false;

		// The body frame, from the head's yaw.
		const float yaw = m_headYaw * 0.01745329252f;
		const float bf[3] = { cosf( yaw ), sinf( yaw ), 0.0f };
		const float br[3] = { sinf( yaw ), -cosf( yaw ), 0.0f };   // Source's right
		const float sgn = ( side == 0 ) ? -1.0f : 1.0f;            // outward
		float S[3], W[3], dir[3];
		for ( int k = 0; k < 3; ++k )
			W[k] = handWorld.m[k][3];
		Shrug( side, W, 1.0f );
		ShoulderPoint( side, S );
		for ( int k = 0; k < 3; ++k )
		{
			dir[k] = W[k] - S[k];
		}
		const float d = sqrtf( Dot3( dir, dir ) );
		if ( d < 0.01f )
			return false;
		for ( int k = 0; k < 3; ++k )
			dir[k] /= d;

		// Law of cosines at the shoulder, the reach clamped to what the arm can do.
		float dc = d;
		const float lo = fabsf( a - b ) + 0.05f, hi = a + b - 0.05f;
		if ( dc < lo ) dc = lo;
		if ( dc > hi ) dc = hi;
		float cosA = ( a * a + dc * dc - b * b ) / ( 2.0f * a * dc );
		if ( cosA > 1.0f ) cosA = 1.0f;
		if ( cosA < -1.0f ) cosA = -1.0f;
		const float sinA = sqrtf( 1.0f - cosA * cosA );

		// The elbow bends towards a pole: down, out, a little back.
		float pole[3], perp[3];
		for ( int k = 0; k < 3; ++k )
			pole[k] = Outside() ? -m_torso.m[k][2] - m_torso.m[k][0] * sgn * 0.6f + m_torso.m[k][1] * 0.3f   // as the chest is turned
							   : ( k == 2 ? -1.0f : 0.0f ) + br[k] * sgn * 0.6f - bf[k] * 0.3f;
		const float pd = Dot3( pole, dir );
		for ( int k = 0; k < 3; ++k )
			perp[k] = pole[k] - dir[k] * pd;
		const float pl = sqrtf( Dot3( perp, perp ) );
		if ( pl < 1e-4f )
			return false;
		float E[3];
		for ( int k = 0; k < 3; ++k )
			perp[k] /= pl;
		if ( Outside() )
			SwingElbow( dir, S, W, a, b, cosA, sinA, forearm, perp );
		for ( int k = 0; k < 3; ++k )
			E[k] = S[k] + a * ( cosA * dir[k] + sinA * perp[k] );

		// The forearm: x from the elbow to the wrist, y the rigid placement's y
		// with the new x taken out -- so it still twists with the hand.
		float x[3], y[3], z[3];
		for ( int k = 0; k < 3; ++k )
		{
			x[k] = W[k] - E[k];
			y[k] = forearm.m[k][1];
		}
		if ( !Orthonormal( x, y ) )
			return false;

		// Reported 2026-12-20: a posed grip looked different in the headset than
		// in the pose tool. The hand and fingers were exact (measured from the
		// snapshot); the forearm was 31.5 degrees off the hand's own line, and
		// the glove's cuff and the back of the hand -- partly on the forearm --
		// went with it. A wrist on a grip stays nearly straight, so the bend is
		// capped at body_wrist_max: past it the forearm stays nearer the hand's
		// line and the ELBOW moves instead (the upper arm follows it).
		{
			float xr[3] = { forearm.m[0][0], forearm.m[1][0], forearm.m[2][0] };
			const float lr = sqrtf( Dot3( xr, xr ) );
			if ( lr > 1e-5f )
			{
				for ( int k = 0; k < 3; ++k )
					xr[k] /= lr;
				float c = Dot3( x, xr );
				c = c > 1.0f ? 1.0f : ( c < -1.0f ? -1.0f : c );
				const float bend = acosf( c ) * 57.2957795f;
				m_wristBend[side] = bend;
				const int offSide = ( m_keepSide == 'R' ) ? 1 : 0;
				// Seen from outside, an arm off its shoulder is worse than a bent wrist.
				const float lim = Outside() ? 85.0f : ( side == offSide || m_emptyGun ) ? m_arm.wristMaxOff : m_arm.wristMax;
				if ( lim < 179.0f && bend > lim )
				{
					float p[3];
					for ( int k = 0; k < 3; ++k )
						p[k] = x[k] - xr[k] * c;
					const float pl2 = sqrtf( Dot3( p, p ) );
					if ( pl2 > 1e-5f )
					{
						const float t = ( lim > 0.0f ? lim : 0.0f ) * 0.01745329252f;
						for ( int k = 0; k < 3; ++k )
							x[k] = xr[k] * cosf( t ) + p[k] / pl2 * sinf( t );
						for ( int k = 0; k < 3; ++k )
							y[k] = forearm.m[k][1];
						if ( !Orthonormal( x, y ) )
							return false;
					}
				}
			}
		}
		Cross( x, y, z );
		for ( int k = 0; k < 3; ++k )
		{
			forearm.m[k][0] = x[k];
			forearm.m[k][1] = y[k];
			forearm.m[k][2] = z[k];
			// The forearm always ends exactly at the wrist. If the wrist is out
			// of reach the elbow moves -- unseen, the upper arm is hidden.
			forearm.m[k][3] = W[k] - x[k] * b;
		}
		m_lastElbow[0] = forearm.m[0][3];
		m_lastElbow[1] = forearm.m[1][3];
		m_lastElbow[2] = forearm.m[2][3];
		return true;
	}

	static float Dot3( const float* a, const float* b )
	{
		return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
	}
	static void Cross( const float* a, const float* b, float* out )
	{
		out[0] = a[1] * b[2] - a[2] * b[1];
		out[1] = a[2] * b[0] - a[0] * b[2];
		out[2] = a[0] * b[1] - a[1] * b[0];
	}
	// Normalises `a`, and makes `b` the unit vector perpendicular to it in
	// their plane. False if either is degenerate.
	static bool Orthonormal( float* a, float* b )
	{
		const float la = sqrtf( Dot3( a, a ) );
		if ( la < 1e-5f )
			return false;
		for ( int k = 0; k < 3; ++k )
			a[k] /= la;
		const float d = Dot3( a, b );
		for ( int k = 0; k < 3; ++k )
			b[k] -= a[k] * d;
		const float lb = sqrtf( Dot3( b, b ) );
		if ( lb < 1e-5f )
			return false;
		for ( int k = 0; k < 3; ++k )
			b[k] /= lb;
		return true;
	}

	// 'L', 'R' or 0 for a bone, from the ValveBiped naming. The weapon-joint
	// helpers use a lower-case l, hence both cases.
	static char SideOf( const char* n )
	{
		if ( NameHas( n, "Bip01_L_" ) || NameHas( n, "Bip01_l_" ) || NameHas( n, "_LH" ) )
			return 'L';
		if ( NameHas( n, "Bip01_R_" ) || NameHas( n, "Bip01_r_" ) || NameHas( n, "_RH" ) )
			return 'R';
		return 0;
	}

	// Which bones stay, and which elbow each collapsed one goes to. By name,
	// so it follows the model rather than a numbering.
	void ClassifyBones()
	{
		m_leftElbow = m_rightElbow = -1;
		m_neckBone = -1;
		m_spineBone = m_spine2Bone = -1;
		m_softBone[0] = m_softBone[1] = -1;
		m_gluteBone[0] = m_gluteBone[1] = m_thighBone[0] = m_thighBone[1] = -1;
		m_glute[0].Reset();
		m_glute[1].Reset();
		m_gluteMax = 0.0f;
		m_gluteDrawn = false;
		m_softMax = 0.0f;
		for ( int s = 0; s < 2; ++s )
		{
			m_handBone[s] = m_forearmBone[s] = m_upperArmBone[s] = -1;
			for ( int f = 0; f < 5; ++f )
				m_fingerBase[s][f] = -1;
		}
		for ( int i = 0; i < m_numBones; ++i )
		{
			const char* n = m_boneName[i];
			const char side = SideOf( n );
			const int s = ( side == 'R' ) ? 1 : 0;
			if ( NameHas( n, "L_Forearm" ) ) m_leftElbow = i;
			if ( NameHas( n, "R_Forearm" ) ) m_rightElbow = i;
			if ( NameHas( n, "_Forearm" ) ) m_forearmBone[s] = i;
			if ( NameHas( n, "_UpperArm" ) ) m_upperArmBone[s] = i;
			if ( NameHas( n, "L_Hand" ) && !NameHas( n, "Weapon" ) ) m_handBone[0] = i;
			if ( NameHas( n, "R_Hand" ) && !NameHas( n, "Weapon" ) ) m_handBone[1] = i;
			// Finger bases: "Finger0" .. "Finger4" exactly, not "Finger01".
			const char* fp = strstr( n, "Finger" );
			if ( fp && fp[6] >= '0' && fp[6] <= '4' && fp[7] == 0 )
				m_fingerBase[s][fp[6] - '0'] = i;
			// Every finger joint: which finger, which segment ("Finger2" base,
			// "Finger21" middle, "Finger22" tip).
			m_fingerOf[i] = -1;
			m_fingerSeg[i] = 0;
			if ( fp && fp[6] >= '0' && fp[6] <= '4' )
			{
				const int seg = ( fp[7] == 0 ) ? 0 : ( fp[7] >= '1' && fp[7] <= '2' && fp[8] == 0 )
																? fp[7] - '0'
																: -1;
				if ( seg >= 0 )
				{
					m_fingerOf[i] = fp[6] - '0';
					m_fingerSeg[i] = seg;
				}
			}

			const bool handPart = NameHas( n, "Forearm" ) || NameHas( n, "Hand" ) ||
								  NameHas( n, "Finger" ) || NameHas( n, "Anim_Attachment" );
			m_keep[i] = handPart && ( m_keepSide == 0 || side == m_keepSide );
			m_collapseRight[i] = NameHas( n, "R_UpperArm" );
			if ( NameHas( n, "Neck1" ) )
				m_neckBone = i;
			if ( NameHas( n, "Head1" ) )
				m_headBone = i;
			// Body pieces: Spine2 and everything under it is the chest,
			// Spine/Spine1 the waist, the rest (pelvis, legs) the lower body.
			{
				const char* tail = strrchr( n, '_' );
				const int par = m_parent[i];
				if ( tail && _stricmp( tail, "_Spine2" ) == 0 )
				{
					m_seg[i] = 2;
					m_spine2Bone = i;
				}
				else if ( tail && ( _stricmp( tail, "_Spine" ) == 0 || _stricmp( tail, "_Spine1" ) == 0 ) )
				{
					m_seg[i] = 1;
					if ( _stricmp( tail, "_Spine" ) == 0 )
						m_spineBone = i;
				}
				else
					m_seg[i] = ( par >= 0 && par < i ) ? ( m_seg[par] == 2 ? 2 : 0 ) : 0;
			}
			m_legOf[i] = -1;
			for ( int k = 0; k < kLegBoneCount; ++k )
				if ( _stricmp( n, LegBoneName( k ) ) == 0 )
					m_legOf[i] = k;
			// The head never shows: the camera is inside it.
			// "Neck1", not "Necklace" (Elexis's hangs on her chest). Hair, a ponytail
			// and a moustache are bones too: what hangs on the head goes with it.
			m_isHead[i] = NameHas( n, "Neck1" ) || NameHas( n, "Head1" ) || NameHas( n, "forward" ) ||
						  ( m_parent[i] >= 0 && m_parent[i] < i && m_isHead[m_parent[i]] &&
							!NameHas( m_boneName[m_parent[i]], "Neck1" ) );
			// Sleeves, elbows, trouser cuffs and the ball of the foot (Elexis,
			// Viktor): not posed by name, they ride on the limb they hang from.
			// Blade has none.
			const int par = m_parent[i];
			const bool limb = IsHandPart( i ) || NameHas( n, "_UpperArm" ) || m_legOf[i] >= 0;
			m_rides[i] = !limb && par >= 0 && par < i &&
						 ( m_rides[par] || IsHandPart( par ) || NameHas( m_boneName[par], "_UpperArm" ) ||
						   m_legOf[par] >= 0 );
			if ( _stricmp( n, "sinvr_L_glute" ) == 0 )
				m_gluteBone[0] = i;
			if ( _stricmp( n, "sinvr_R_glute" ) == 0 )
				m_gluteBone[1] = i;
			if ( NameHas( n, "_L_Thigh" ) )
				m_thighBone[0] = i;
			if ( NameHas( n, "_R_Thigh" ) )
				m_thighBone[1] = i;
			// Soft parts (soft_body.h), with whatever hangs on them.
			m_softOf[i] = ( par >= 0 && par < i ) ? m_softOf[par] : -1;
			if ( m_softOf[i] < 0 && ( NameHas( n, "Breast" ) || NameHas( n, "Pectoral" ) ) )
			{
				const int side = NameHas( n, "_R_" ) ? 1 : 0;
				if ( m_softBone[side] < 0 )
				{
					m_softBone[side] = i;
					m_softOf[i] = side;
				}
			}
		}
		for ( int k = 0; k < 2; ++k )
			if ( m_gluteBone[k] >= 0 && ( m_thighBone[k] < 0 || m_parent[m_gluteBone[k]] < 0 ) )
				m_gluteBone[k] = -1;
		// Each turns about its joint, with the mass at its child (Elexis). With no
		// child the bone sits at the surface (Jessica): the joint is as deep behind
		// it as Elexis's, 4.2 back and 1.7 up. Models face -y.
		for ( int k = 0; k < 2; ++k )
		{
			if ( m_softBone[k] < 0 )
				continue;
			m_softPart[k].Reset();
			const Matrix3x4& b = m_boneToModel[m_softBone[k]];
			int child = -1;
			for ( int i = m_softBone[k] + 1; i < m_numBones && child < 0; ++i )
				if ( m_parent[i] == m_softBone[k] )
					child = i;
			for ( int r = 0; r < 3; ++r )
			{
				const float at = b.m[r][3];
				m_softTip[k][r] = child >= 0 ? m_boneToModel[child].m[r][3] : at;
				m_softPivot[k][r] = child >= 0 ? at : at + ( r == 1 ? 4.2f : ( r == 2 ? 1.7f : 0.0f ) );
			}
		}

		// Each bone's counterpart on the other side, for mirrored grips:
		// "Bip01_L_x" <-> "Bip01_R_x" (any case), "_LH" <-> "_RH".
		for ( int i = 0; i < m_numBones; ++i )
		{
			m_mirror[i] = -1;
			char want[64];
			strncpy_s( want, m_boneName[i], _TRUNCATE );
			char* b = strstr( want, "Bip01_" );
			bool swapped = false;
			if ( b && b[7] == '_' )
			{
				const char c = b[6];
				if ( c == 'L' || c == 'l' ) { b[6] = 'R'; swapped = true; }
				else if ( c == 'R' || c == 'r' ) { b[6] = 'L'; swapped = true; }
			}
			char* h = strstr( want, "_LH" );
			if ( !h ) h = strstr( want, "_RH" );
			if ( h ) { h[1] = ( h[1] == 'L' ) ? 'R' : 'L'; swapped = true; }
			if ( !swapped )
				continue;
			for ( int j = 0; j < m_numBones; ++j )
				if ( _stricmp( want, m_boneName[j] ) == 0 )
					m_mirror[i] = j;
		}

		// Blade's own arm lengths, from the bind pose (11.7 and 11.5 units).
		m_upperLen = m_foreLen = 0.0f;
		const int s = ( m_keepSide == 'R' ) ? 1 : 0;
		if ( m_upperArmBone[s] >= 0 && m_forearmBone[s] >= 0 && m_handBone[s] >= 0 )
		{
			m_upperLen = BoneGap( m_upperArmBone[s], m_forearmBone[s] );
			m_foreLen = BoneGap( m_forearmBone[s], m_handBone[s] );
		}
	}

	float BoneGap( int i, int j ) const
	{
		float d[3];
		for ( int k = 0; k < 3; ++k )
			d[k] = m_boneToModel[i].m[k][3] - m_boneToModel[j].m[k][3];
		return sqrtf( Dot3( d, d ) );
	}

	char m_boneName[kBodyMaxBones][64] = {};
	float m_wristBend[2] = {};   // the last solved wrist bend, degrees, before the cap
	Matrix3x4 m_bindOrig[kBodyMaxBones] = {};   // blade.mdl's bind, unmoved
	Matrix3x4 m_fix[kBodyMaxBones] = {};        // inverse(moved) * original
	bool m_hasFix[kBodyMaxBones] = {};
	int m_fixCount = 0;
	bool m_bladeSkeleton = true;
	int m_parent[kBodyMaxBones] = {};
	bool m_keep[kBodyMaxBones] = {};
	bool m_isHead[kBodyMaxBones] = {};
	bool m_rides[kBodyMaxBones] = {};           // follows its parent (ClassifyBones)
	bool m_haveRef[kBodyMaxBones] = {};         // rests as Blade's finger does
	Matrix3x4 m_refLocal[kBodyMaxBones] = {};
	// Walking legs (leg_anim.h): which leg bone each bone is, the animated
	// local rotations, and the legs' model-space pose built from them.
	int m_legOf[kBodyMaxBones] = {};
	int m_seg[kBodyMaxBones] = {};     // 0 lower, 1 waist, 2 chest
	int m_spineBone = -1, m_spine2Bone = -1;
	Matrix3x4 m_lower = {}, m_waist = {};
	bool m_legOn = false;
	LegAnimator::Quat m_legPose[kLegBoneCount];
	Matrix3x4 m_legModel[kBodyMaxBones];
	int m_neckBone = -1;
	static constexpr float kLegScaleMin = 0.35f, kLegScaleMax = 1.15f;
	float m_hipZ = 0.0f;           // the hip joint, world z (SetTorso)
	float m_sole = 0.0f;           // the lower foot's sole, lower body's space, eased
	bool m_soleValid = false;
	float m_legScale = 1.0f;       // up and down only
	// Crouching (Fold, SolveLegs).
	static constexpr float kHipMin = 10.0f;                 // the hip joint off the floor
	static constexpr float kFoldEasy = 0.55f, kFoldMax = 1.42f;   // radians
	static constexpr float kPelvisTilt = 0.4f, kFeetBack = 0.3f;
	Vector m_neckIn = { 0.0f, 0.0f, 0.0f };
	float m_yaw = 0.0f, m_backDeg = 0.0f;
	bool m_canFold = false;
	Matrix3x4 m_pelvis = {}, m_legIK[kLegBoneCount] = {};
	float m_ikWeight = 0.0f;       // 0 the scaled legs, 1 the solved ones
	SoftPart m_softPart[2];        // left, right (UpdateSoft)
	GlutePart m_glute[2];
	int m_gluteBone[2] = { -1, -1 }, m_thighBone[2] = { -1, -1 };
	bool m_gluteDrawn = false;
	float m_gluteMax = 0.0f;
	int m_softBone[2] = { -1, -1 };
	int m_softOf[kBodyMaxBones];   // which part a bone turns with, -1 none (ClassifyBones)
	float m_softPivot[2][3] = {}, m_softTip[2][3] = {};   // model space
	float m_softYaw = 0.0f, m_softMax = 0.0f;
	int m_show = kShowArms, m_showSet = kShowArms;
	bool m_shrugged[2] = { false, false };   // this frame, from outside
	bool m_third = false, m_drawHead = false;
	QAngle m_headAngles = { 0.0f, 0.0f, 0.0f };
	int m_headBone = -1;
	bool m_torsoValid = false;
	Matrix3x4 m_torso = {};
	float m_neckW[3] = { 0.0f, 0.0f, 0.0f };
	bool m_collapseRight[kBodyMaxBones] = {};
	int m_leftElbow = -1;
	int m_rightElbow = -1;
	bool m_handsOnly = false;
	char m_keepSide = 0;
	int m_handBone[2] = { -1, -1 };        // [0] left, [1] right
	bool m_puppet = false, m_puppetLiftOk = false;   // SetPuppet
	float m_puppetLift = 0.0f;
	Matrix3x4 m_puppetWorld[kBodyMaxBones], m_puppetRaw[kBodyMaxBones];
	int m_forearmBone[2] = { -1, -1 };
	int m_fingerBase[2][5] = { { -1, -1, -1, -1, -1 }, { -1, -1, -1, -1, -1 } };
	unsigned int m_handPlacements = 0;
	int m_upperArmBone[2] = { -1, -1 };
	float m_upperLen = 0.0f;
	float m_foreLen = 0.0f;
	ArmModel m_arm;
	Vector m_head = { 0.0f, 0.0f, 0.0f };
	float m_headYaw = 0.0f;
	bool m_haveHead = false;
	unsigned int m_ikSolves = 0;
	int m_fingerOf[kBodyMaxBones] = {};
	int m_fingerSeg[kBodyMaxBones] = {};
	float m_curl[2][5] = {};       // [0] off hand, [1] gun hand while empty
	bool m_emptyGun = false;       // PlaceSide is solving an empty gun hand
	unsigned int m_emptyGunHands = 0;
	int m_vmMap[kBodyMaxBones] = {};
	int m_mirror[kBodyMaxBones] = {};
	Matrix3x4 m_tmp[kBodyMaxBones];
	unsigned int m_gripPoses = 0;
	int m_vmMirror[kBodyMaxBones] = {};
	int m_gunCentre = -1;
	int m_gunDumps = 1;
	bool m_gameLengths = true;
	float m_lastOffGap = -1.0f;
	bool m_sidePosed[2] = { false, false };
	bool m_upperPosed[2] = { false, false };
	float m_fallback[3] = { 0.0f, 0.0f, 0.0f };
	unsigned int m_gunPoses = 0;
	unsigned int m_curlUpdates = 0;
	float m_lastElbow[3] = { 0.0f, 0.0f, 0.0f };

	Vector m_origin = { 0.0f, 0.0f, 0.0f };
	QAngle m_angles = { 0.0f, 0.0f, 0.0f };
	unsigned short m_renderHandle = 0xFFFF;
	int m_nullHandle = -1;
	const void* m_model = nullptr;
	int m_numBones = 0, m_numFlex = 0;
	Matrix3x4 m_boneToModel[kBodyMaxBones] = {};
	Matrix3x4 m_boneToWorld[kBodyMaxBones] = {};
	bool m_placed = false;

	mutable unsigned int m_calls[kBodyMethodCount] = {};
	bool m_sawSetupBones = false;
	int m_firstMaxBones = 0;
	int m_firstBoneMask = 0;
	float m_firstTime = 0.0f;
public:
	float m_lastTime = 0.0f;   // the engine's time at its last SetupBones call
private:
	unsigned int m_badSetupBones = 0;
};

// ---- the proof's state, and the DrawModel hook ---------------------------------
// ---- a magazine on its own (manual reload) -----------------------------------
//
// The gun's own model, drawn a second time with every bone collapsed to a point
// except the magazine's -- so only the magazine shows, with the game's own
// texture and lighting and no new files. All three magazines are weighted
// 100% to their bone and the bone sits at the middle of the mesh (measured
// from the shipped .mdl files), so the bone's position IS where the magazine
// appears.
class MagRenderable : public BodyClientUnknown, public BodyClientRenderable
{
public:
	void SetRefEHandle( const void* ) override {}
	const void* GetRefEHandle() const override { return &m_nullHandle; }
	void* GetCollideable() override { return nullptr; }
	void* GetClientNetworkable() override { return nullptr; }
	void* GetClientRenderable() override { return static_cast<BodyClientRenderable*>( this ); }
	void* GetIClientEntity() override { return nullptr; }
	void* GetBaseEntity() override { return nullptr; }
	void* GetClientThinkable() override { return nullptr; }

	void* GetIClientUnknown() override { return static_cast<BodyClientUnknown*>( this ); }
	const Vector& GetRenderOrigin() override { return m_origin; }
	const QAngle& GetRenderAngles() override { return m_angles; }
	bool ShouldDraw() override { return true; }
	bool IsTransparent() override { return false; }
	bool UsesFrameBufferTexture() override { return false; }
	unsigned short GetShadowHandle() const override { return 0xFFFF; }
	unsigned short& RenderHandle() override { return m_renderHandle; }
	const void* GetModel() const override { return m_model; }
	int DrawModel( int ) override { return 0; }
	int GetBody() override { return 0; }
	void ComputeFxBlend() override {}
	int GetFxBlend() override { return 255; }
	void GetColorModulation( float* color ) override
	{
		if ( color ) { color[0] = color[1] = color[2] = 1.0f; }
	}
	bool LODTest() override { return true; }
	bool SetupBones( Matrix3x4* out, int maxBones, int, float ) override
	{
		if ( !out || m_bone < 0 || m_bone >= maxBones || m_numBones > maxBones ||
			 maxBones > 1024 )
			return false;
		// Collapsed AT the magazine, not at the world origin, so nothing is
		// stretched across the map if a vertex has a stray weight.
		for ( int i = 0; i < m_numBones; ++i )
		{
			memset( &out[i], 0, sizeof( Matrix3x4 ) );
			for ( int r = 0; r < 3; ++r )
				out[i].m[r][3] = m_bones.m[r][3];
		}
		out[m_bone] = m_bones;
		return true;
	}
	void SetupWeights() override {}
	void DoAnimationEvents() override {}
	void* GetPVSNotifyInterface() override { return nullptr; }
	void GetRenderBounds( Vector& mins, Vector& maxs ) override
	{
		mins = { -8.0f, -8.0f, -8.0f };
		maxs = { 8.0f, 8.0f, 8.0f };
	}
	void GetRenderBoundsWorldspace( Vector& mins, Vector& maxs ) override
	{
		mins = { m_origin.x - 8.0f, m_origin.y - 8.0f, m_origin.z - 8.0f };
		maxs = { m_origin.x + 8.0f, m_origin.y + 8.0f, m_origin.z + 8.0f };
	}
	void GetShadowRenderBounds( Vector& mins, Vector& maxs, int ) override
	{
		GetRenderBounds( mins, maxs );
	}
	bool ShouldReceiveProjectedTextures( int ) override { return true; }
	bool GetShadowCastDistance( float*, int ) const override { return false; }
	bool GetShadowCastDirection( Vector*, int ) const override { return false; }

	// Where the engine takes its light from, when not where it is drawn.
	void LightAt( const Vector& at ) { m_origin = at; }

	// The magazine bone's world matrix; the model and its bone count.
	void Place( const void* model, int numBones, int bone, const Matrix3x4& world )
	{
		m_model = model;
		m_numBones = numBones;
		m_bone = bone;
		m_bones = world;
		m_origin = { world.m[0][3], world.m[1][3], world.m[2][3] };
	}
	const Vector& Origin() const { return m_origin; }
	const QAngle& Angles() const { return m_angles; }
	const void* Model() const { return m_model; }

private:
	const void* m_model = nullptr;
	int m_numBones = 0;
	int m_bone = -1;
	Matrix3x4 m_bones = {};
	Vector m_origin = { 0.0f, 0.0f, 0.0f };
	QAngle m_angles = { 0.0f, 0.0f, 0.0f };
	unsigned short m_renderHandle = 0xFFFF;
	int m_nullHandle = -1;
};

// A whole model posed from a given set of bones (the weapon wheel's guns):
// `place * rel[i]` per bone, and the hidden ones (arms) collapsed to a point.
class BonesRenderable : public MagRenderable
{
public:
	bool SetupBones( Matrix3x4* out, int maxBones, int, float ) override
	{
		if ( !out || m_count <= 0 || m_count > maxBones || maxBones > 1024 )
			return false;
		memcpy( out, m_b, sizeof( Matrix3x4 ) * m_count );
		return true;
	}
	void Place( const void* model, int n, const Matrix3x4& place, const Matrix3x4* rel,
				const bool* hidden, const Vector& at )
	{
		if ( n > kBodyMaxBones )
			n = kBodyMaxBones;
		Matrix3x4 o = {};
		o.m[0][3] = at.x;
		o.m[1][3] = at.y;
		o.m[2][3] = at.z;
		MagRenderable::Place( model, n, 0, o );
		m_count = n;
		for ( int i = 0; i < n; ++i )
		{
			if ( hidden[i] )
				m_b[i] = o;
			else
				BodyConcat( place, rel[i], m_b[i] );
		}
		// o has a zero rotation: hidden bones are a point at the icon.
	}

private:
	Matrix3x4 m_b[kBodyMaxBones];
	int m_count = 0;
};

// What the character looks at. The engine keeps one eye target for every model, set by
// whoever was drawn last: without this the eyes follow some NPC's.
struct BodyEyes
{
	bool valid = false;
	Vector at = { 0, 0, 0 };      // world
	unsigned faults = 0;
};

struct BodyProof
{
	BodyEyes eyes;
	bool enabled = false;
	bool failed = false;          // a fault or a failed check: off for the session
	char failReason[160] = "";
	void* modelRender = nullptr;  // VEngineModel012
	BodyRenderable renderable;
	VTableHook hook;
	int lastPassDrawn = -1;       // the eye pass Blade was last drawn in
	unsigned int draws = 0;
	unsigned int drawFaults = 0;
	unsigned int rejectedView = 0;
	float lastCamGap = 0.0f;
	bool inOurDraw = false;

	// ---- third build: once per RENDER TARGET, after a NEAR model ----------
	// The second build's dump settled it: each eye draws the 3D skybox first
	// (skyline_terrain_b, 17,600 units from the eye) and the camera this file
	// tracks never moves for the main view -- the mod loads that one itself,
	// and the tracker skips our own loads. So "after the first model on a new
	// camera" put Blade in the skybox almost every time.
	//
	// What does tell the main scene apart is the model the ENGINE is drawing:
	// skybox models are thousands of units away, scene models are within a
	// few hundred. So Blade goes in after the first opaque model within
	// kNearModel of the eye -- once per colour target per eye, so a water
	// reflection drawn first gets him too, and the main view still does.
	void* drawnTargets[4] = {};
	int drawnTargetCount = 0;

	// ---- the dependable draw point: right after the GUN ---------------------
	// "After the first near model" fails in a bare room with nothing in it, and
	// hands have to be there every frame. The viewmodel is drawn in every eye's
	// main view whenever the player is armed, so while it is being seen Blade
	// is drawn straight after it instead. Unarmed, the near-model rule stays.
	void* viewModel = nullptr;     // C_BaseViewModel*, from dllmain each frame
	int lastVmPass = -1000;        // the last pass the viewmodel was drawn in
	int vmDrawnPass = -1;          // the last pass Blade was drawn after it
	unsigned int afterGun = 0;
	unsigned int afterNear = 0;
	unsigned int drewNothing = 0;    // DrawModel returned 0: the engine declined
	int lastResult = 0;

	// ---- one-frame dump of every model draw in one eye --------------------
	int dumpsLeft = 1;
	int dumpPass = -1;               // the pass being dumped, -1 = waiting
	int dumpLines = 0;
	unsigned int framesPlaced = 0;

	// ---- the gun hand: the game's own hand bones, read off the gun ------------
	const void* gunModel = nullptr;     // the gun model the name map was built for
	bool gunMapped = false;            // its arm bones matched Blade's
	bool gunOffHand = false;           // two-handed: the off hand from the gun too
	float letGo = 0.0f;                // and how far it has left it (an animated character)
	bool gunMirror = false;            // left-handed: Blade's LEFT hand, mirrored
	const GripSection* grip = nullptr; // the tool's pose for this gun, if any
	int gripFrameBone = -1;            // its frame_bone in the gun's bones
	Matrix3x4 gunEntity;               // the gun's draw origin and angles
	bool gunEntityValid = false;
	int gunHandBone = -1;              // the game's right hand in the gun's bones
	Matrix3x4 gunBones[kBodyMaxBones];
	unsigned int gunReads = 0;
	unsigned int gunReadFails = 0;

	// ---- gun scale (grip_pose.h `scale`): the viewmodel's SetupBones ------
	VTableHook vmBonesHook;            // C_BaseViewModel's renderable, slot 15
	bool inGunRead = false;            // our own read: leave the bones unscaled
	int gunBoneCount = 0;
	unsigned int gunScaled = 0;

	// ---- manual reload (input/manual_reload.h) --------------------------------
	int gunMagBone = -1;               // Magazine / Clip
	int gunSlideBone = -1;             // the magnum's slide (Slide_Release)
	// A loose round the game's own (hidden) off hand carries for the reload
	// animation: the scattergun's shell, the rifle's grenade. Out of view on a
	// flat screen; in VR it floated in mid-air (reported 2026-12-21).
	int gunPropBone = -1;
	bool gunPropAlways = false;   // hidden everywhere (the rifle's grenade)
	// The magnum's magazine slides in and out of its well along this many
	// units instead of jumping to the hand; 0 for guns without a well.
	float magRail = 0.0f;
	float magHandUp[3] = { 0.0f, 0.0f, 1.0f };   // the held magazine's top, world
	bool magHandUpValid = false;
	unsigned int magOnRail = 0;
	// The grenades on the belt (input/grenade_belt.h), one bone each.
	MagRenderable beltNade[5];
	bool beltNadeOn[5] = {};
	MagRenderable handNade;       // the one in the off hand
	bool handNadeOn = false;
	bool nadeInHand = false;      // set each frame by the grenade belt
	const void* nadeModel = nullptr;
	unsigned int nadePosed = 0;
	unsigned int propHidden = 0;
	bool magHidden = false;            // set each frame from ManualReload
	float slideBack = 0.0f;            // how far the slide is drawn back
	bool magOnHip = false;             // draw the pouch magazine
	bool magInHand = false;            // draw the held magazine
	bool pouchValid = false;
	Vector pouchWorld = { 0.0f, 0.0f, 0.0f };
	float pouchYaw = 0.0f;             // world yaw of the body
	QAngle offAngWorld = { 0.0f, 0.0f, 0.0f };
	MagRenderable hipMag;
	MagRenderable handMag;
	// The weapon wheel's guns (render/weapon_wheel.h), drawn with the body.
	BonesRenderable wheelGun[3];
	bool wheelGunOn[3] = { false, false, false };
	// The pistol in its hip holster while another weapon is in hand.
	BonesRenderable holsterGun;
	bool holsterGunOn = false;
	// The tool's magazine pose for this gun (mag_<gun>) and its bone.
	const GripSection* magGrip = nullptr;
	int magGripBone = -1;
	bool magHandValid = false;
	Matrix3x4 magHandWorld = {};

	// Two-handed grip from the pose tool (input/two_handed.h). dllmain sets the
	// weapon controller's world frame each frame before the draw; the gun draw
	// puts the tool's support palm on the gun and measures it in that frame.
	Matrix3x4 weaponCtrlWorld = {};
	bool weaponCtrlValid = false;
	float roomScale = 1.0f;            // world units per room unit
	float supportWorld[3] = {};        // the support palm on the gun, world
	bool supportWorldValid = false;
	float supportLocal[3] = {};        // ... in the weapon controller's frame:
	bool supportLocalValid = false;    //     forward, RIGHT, up, room units
	char supportModel[64] = "";        // the grip section it was measured for
	// The dropped magazine, in flight or on the floor.
	MagRenderable fallMag;
	bool fallActive = false;
	DWORD fallStartMs = 0;
	Matrix3x4 fallMat = {};
	float fallVel[3] = {};
	float fallAxis[3] = { 0.0f, 0.0f, 1.0f };
	const void* fallModel = nullptr;
	int fallBones = 0;
	int fallBone = -1;
	float floorZ = -100000.0f;          // the player's feet, world z
	unsigned int magFaults = 0;
	void* modelInfo = nullptr;
};

// Bone names from a studio v44 .mdl on disk (numbones 0x9C, boneindex 0xA0,
// mstudiobone_t 216 bytes, name offset at +0). Returns the count, 0 on failure.
inline int ReadMdlBoneNames( const char* path, char ( *names )[64], int maxNames )
{
	FILE* f = nullptr;
	if ( fopen_s( &f, path, "rb" ) != 0 || !f )
		return 0;
	fseek( f, 0, SEEK_END );
	const long size = ftell( f );
	fseek( f, 0, SEEK_SET );
	if ( size < 0x200 || size > 64 * 1024 * 1024 )
	{
		fclose( f );
		return 0;
	}
	unsigned char* data = (unsigned char*)malloc( (size_t)size );
	const bool ok = data && fread( data, 1, (size_t)size, f ) == (size_t)size;
	fclose( f );
	int count = 0;
	if ( ok && memcmp( data, "IDST", 4 ) == 0 && *(int*)( data + 4 ) == 44 )
	{
		const int nb = *(int*)( data + 0x9C );
		const int bi = *(int*)( data + 0xA0 );
		if ( nb > 0 && nb <= maxNames && bi > 0 && bi + nb * 216 <= size )
		{
			for ( int i = 0; i < nb; ++i )
			{
				const long at = (long)( bi + i * 216 ) + *(const int*)( data + bi + i * 216 );
				names[i][0] = 0;
				if ( at > 0 && at < size )
					strncpy_s( names[i], 64, (const char*)data + at,
							   (size_t)( size - at < 63 ? size - at : 63 ) );
			}
			count = nb;
		}
	}
	free( data );
	return count;
}

inline BodyProof& Body()
{
	static BodyProof b;
	return b;
}

constexpr unsigned int kStudioRender = 0x00000001;
constexpr unsigned int kStudioTransparency = 0x80000000u;

using ModelDrawFn = int( __fastcall* )( void* thisptr, void* edx, int flags, void* renderable,
										unsigned short instance, int entIndex, const void* model,
										const Vector& origin, const QAngle& angles, int skin,
										int body, int hitboxSet, const Matrix3x4* modelToWorld,
										const Matrix3x4* lightingOffset );
inline ModelDrawFn g_originalModelDraw = nullptr;

// The eye target and a plain face, for the draw that follows. VEngineModel012 slot 2 is
// SetViewTarget( const Vector& ), slot 4 SetFlexWeights( count, weights ) (read out of
// client.dll's own calls); the count is the model's, at 0x104.
inline void BodyFaceGuarded( void* modelRender, BodyProof& b )
{
	if ( !b.eyes.valid || b.eyes.faults )
		return;
	__try
	{
		void** const vt = *reinterpret_cast<void***>( modelRender );
		reinterpret_cast<void( __thiscall* )( void*, const Vector* )>( vt[2] )( modelRender, &b.eyes.at );
		const int n = b.renderable.FlexCount();
		static const float s_plain[kBodyMaxFlex] = {};
		if ( n > 0 && n <= kBodyMaxFlex )
			reinterpret_cast<void( __thiscall* )( void*, int, const float* )>( vt[4] )( modelRender, n, s_plain );
	}
	__except ( EXCEPTION_EXECUTE_HANDLER )
	{
		++b.eyes.faults;
	}
}

inline int BodyDrawGuarded( void* thisptr, void* edx )
{
	BodyProof& b = Body();
	BodyFaceGuarded( thisptr, b );
	__try
	{
		return g_originalModelDraw( thisptr, edx, kStudioRender,
									static_cast<BodyClientRenderable*>( &b.renderable ),
									0xFFFF, -1, b.renderable.Model(), b.renderable.Origin(),
									b.renderable.Angles(), 0, 0, 0, nullptr, nullptr );
	}
	__except ( EXCEPTION_EXECUTE_HANDLER )
	{
		return -1;
	}
}

// The gun's bones this frame. Already set up by the draw that just ran, so
// this returns the engine's cached matrices. Slot 15 is SetupBones in the
// IClientRenderable layout this file already proved (BodyClientRenderable).
inline bool GunSetupBonesGuarded( void* renderable, Matrix3x4* out, float time )
{
	using Fn = bool( __thiscall* )( void*, Matrix3x4*, int, int, float );
	__try
	{
		Fn fn = ( *reinterpret_cast<Fn**>( renderable ) )[15];
		return fn( renderable, out, kBodyMaxBones, 0x0007FF00 /* BONE_USED_BY_ANYTHING */,
				   time );
	}
	__except ( EXCEPTION_EXECUTE_HANDLER )
	{
		return false;
	}
}

// The grip's scale pivot in GUN FRAME space, as authored (right-handed): the
// middle of Blade's right palm placed by `hand`.
inline bool GripPivot( const BodyProof& b, const GripSection& g, float out[3] )
{
	float palm[3];
	if ( !b.renderable.PalmLocal( 1, palm ) )
		return false;
	Matrix3x4 hm;
	const QAngle ang = { g.hand.pose[3], g.hand.pose[4], g.hand.pose[5] };
	const Vector pos = { g.hand.pose[0], g.hand.pose[1], g.hand.pose[2] };
	BodyAngleMatrix( ang, pos, hm );
	for ( int r = 0; r < 3; ++r )
		out[r] = hm.m[r][0] * palm[0] + hm.m[r][1] * palm[1] + hm.m[r][2] * palm[2] + hm.m[r][3];
	return true;
}

// Where and how much the gun is grown (grip `scale`): the pivot in world
// space from the gun's own bones. False when the gun is drawn at its own size.
inline bool GunScalePivot( const BodyProof& b, const Matrix3x4* bones, int max, float p[3],
						   float& s )
{
	const GripSection* g = b.grip;
	if ( !g || !g->Valid() || g->scale == 1.0f || b.gripFrameBone < 0 ||
		 b.gripFrameBone >= max )
		return false;
	float piv[3];
	if ( !GripPivot( b, *g, piv ) )
		return false;
	if ( b.gunMirror )
		piv[1] = -piv[1];   // the mirrored hand sits across the frame's y = 0
	Matrix3x4 frame, frameWorld;
	memcpy( &frame, g->frame, sizeof( frame ) );
	BodyConcat( bones[b.gripFrameBone], frame, frameWorld );
	for ( int r = 0; r < 3; ++r )
		p[r] = frameWorld.m[r][0] * piv[0] + frameWorld.m[r][1] * piv[1] +
			   frameWorld.m[r][2] * piv[2] + frameWorld.m[r][3];
	s = g->scale;
	return true;
}

// The middle of Blade's GUN palm, world space, as last posed.
inline bool GunPalmWorld( const BodyProof& b, float out[3] )
{
	const int side = ( b.renderable.KeepSide() == 'R' ) ? 0 : 1;
	float palmLocal[3];
	const int hb = b.renderable.HandBone( side );
	if ( hb < 0 || !b.renderable.PalmLocal( side, palmLocal ) )
		return false;
	const Matrix3x4& h = b.renderable.BoneWorld( hb );
	for ( int r = 0; r < 3; ++r )
		out[r] = h.m[r][0] * palmLocal[0] + h.m[r][1] * palmLocal[1] +
				 h.m[r][2] * palmLocal[2] + h.m[r][3];
	return true;
}

// The middle of Blade's off palm, world space, as last posed.
inline bool OffPalmWorld( const BodyProof& b, float out[3] )
{
	const int side = ( b.renderable.KeepSide() == 'R' ) ? 1 : 0;
	float palmLocal[3];
	const int hb = b.renderable.HandBone( side );
	if ( hb < 0 || !b.renderable.PalmLocal( side, palmLocal ) )
		return false;
	const Matrix3x4& h = b.renderable.BoneWorld( hb );
	for ( int r = 0; r < 3; ++r )
		out[r] = h.m[r][0] * palmLocal[0] + h.m[r][1] * palmLocal[1] +
				 h.m[r][2] * palmLocal[2] + h.m[r][3];
	return true;
}

// The middle of the support palm where the pose tool puts it on the gun, world
// space -- the same placement the gun draw gives Blade's off hand when the
// grip is held: the support pose on the gun frame, grown with the gun's scale
// about the gun hand, and mirrored for left-handed play through the frame's
// y = 0 plane (which in frame coordinates is just y negated).
inline bool SupportPalmWorld( const BodyProof& b, const GripSection& g,
							  const Matrix3x4& frameWorld, float out[3] )
{
	if ( !g.support.valid )
		return false;
	float pl[3];
	if ( !b.renderable.PalmLocal( 0, pl ) )
		return false;
	GripHand sup = g.support;
	float piv[3];
	if ( g.scale != 1.0f && GripPivot( b, g, piv ) )
		for ( int k = 0; k < 3; ++k )
			sup.pose[k] = piv[k] + g.scale * ( sup.pose[k] - piv[k] );
	Matrix3x4 L;
	BodyAngleMatrix( QAngle{ sup.pose[3], sup.pose[4], sup.pose[5] },
					 Vector{ sup.pose[0], sup.pose[1], sup.pose[2] }, L );
	float q[3];
	for ( int r = 0; r < 3; ++r )
		q[r] = L.m[r][0] * pl[0] + L.m[r][1] * pl[1] + L.m[r][2] * pl[2] + L.m[r][3];
	if ( b.gunMirror )
		q[1] = -q[1];
	for ( int r = 0; r < 3; ++r )
		out[r] = frameWorld.m[r][0] * q[0] + frameWorld.m[r][1] * q[1] +
				 frameWorld.m[r][2] * q[2] + frameWorld.m[r][3];
	return true;
}

// A world point in a controller's frame, as (forward, RIGHT, up) room units --
// the convention input/two_handed.h keeps its grip offsets in.
inline void BodyCtrlLocal( const Matrix3x4& ctrl, const float* p, float scale, float out[3] )
{
	const float d[3] = { p[0] - ctrl.m[0][3], p[1] - ctrl.m[1][3], p[2] - ctrl.m[2][3] };
	const float inv = ( scale > 0.0001f ) ? 1.0f / scale : 1.0f;
	float l[3];
	for ( int c = 0; c < 3; ++c )
		l[c] = ( ctrl.m[0][c] * d[0] + ctrl.m[1][c] * d[1] + ctrl.m[2][c] * d[2] ) * inv;
	out[0] = l[0];
	out[1] = -l[1];     // Source's y is left
	out[2] = l[2];
}

// Manual reload's view of the world this frame (manual_reload.h): the off
// palm, and the gun's magazine well AS DRAWN (grown with the
// gun's scale). From the last draw -- the reload runs before this frame's.
inline ManualReloadGeometry ReloadGeometry( const BodyProof& b )
{
	ManualReloadGeometry g;
	if ( !b.enabled || b.failed || !b.renderable.HandsOnly() || !b.gunMapped ||
		 !b.gunEntityValid || b.gunMagBone < 0 || b.gunMagBone >= b.gunBoneCount )
		return g;
	if ( !OffPalmWorld( b, g.palm ) )
		return g;
	for ( int r = 0; r < 3; ++r )
	{
		g.well[r] = b.gunBones[b.gunMagBone].m[r][3];
	}
	float p[3], s;
	const bool grown = GunScalePivot( b, b.gunBones, kBodyMaxBones, p, s );
	if ( grown )
		for ( int r = 0; r < 3; ++r )
		{
			g.well[r] = p[r] + s * ( g.well[r] - p[r] );
		}
	if ( !grown )
		s = 1.0f;
	// The magazine in the off hand, as last drawn: seating measures it.
	if ( b.magInHand && b.magHandValid )
	{
		for ( int r = 0; r < 3; ++r )
			g.held[r] = b.magHandWorld.m[r][3];
		g.heldValid = true;
	}
	// Where the off palm sits holding the SEATED magazine: the mag_<gun> pose
	// put on the magazine as drawn in the gun. The inverse of PoseReloadHands'
	// placement: F = [Rg Rf | well + s Rg tf], palm = F (L_s palm), with the
	// palm reflected in the frame's y for a mirrored (right-hand-authored) pose.
	const GripSection* mg = b.magGrip;
	float pl[3];
	if ( mg && mg->Valid() && b.magGripBone >= 0 && b.magGripBone < b.gunBoneCount &&
		 b.renderable.PalmLocal( 1, pl ) )
	{
		const Matrix3x4& M = b.gunBones[b.magGripBone];
		float mp[3];
		for ( int r = 0; r < 3; ++r )
			mp[r] = grown ? p[r] + s * ( M.m[r][3] - p[r] ) : M.m[r][3];
		Matrix3x4 frame, F;
		memcpy( &frame, mg->frame, sizeof( frame ) );
		Matrix3x4 Mr = M;
		for ( int r = 0; r < 3; ++r )
			Mr.m[r][3] = 0.0f;
		BodyConcat( Mr, frame, F );   // rotation Rg Rf, translation Rg tf
		for ( int r = 0; r < 3; ++r )
			F.m[r][3] = mp[r] + s * F.m[r][3];
		Matrix3x4 L;
		BodyAngleMatrix( QAngle{ mg->hand.pose[3], mg->hand.pose[4], mg->hand.pose[5] },
						 Vector{ mg->hand.pose[0] * s, mg->hand.pose[1] * s,
								 mg->hand.pose[2] * s }, L );
		float q[3];
		for ( int r = 0; r < 3; ++r )
			q[r] = L.m[r][0] * pl[0] + L.m[r][1] * pl[1] + L.m[r][2] * pl[2] + L.m[r][3];
		if ( !b.gunMirror )      // the off hand is the mirrored side of a right-hand pose
			q[1] = -q[1];
		for ( int r = 0; r < 3; ++r )
			g.pull[r] = F.m[r][0] * q[0] + F.m[r][1] * q[1] + F.m[r][2] * q[2] + F.m[r][3];
		g.pullValid = true;
	}
	g.valid = true;
	return g;
}

// Draw one loose magazine, guarded like the body.
inline int MagDrawGuarded( void* thisptr, void* edx, MagRenderable& mag )
{
	__try
	{
		return g_originalModelDraw( thisptr, edx, kStudioRender,
									static_cast<BodyClientRenderable*>( &mag ), 0xFFFF, -1,
									mag.Model(), mag.Origin(), mag.Angles(), 0, 0, 0, nullptr,
									nullptr );
	}
	__except ( EXCEPTION_EXECUTE_HANDLER )
	{
		return -1;
	}
}

// The magazine as it sits in the gun, relative to the gun's draw frame --
// rotation only, grown by the grip's gun scale.
inline bool MagInGun( const BodyProof& b, Matrix3x4& rel )
{
	if ( !b.gunEntityValid || b.gunMagBone < 0 || b.gunMagBone >= b.gunBoneCount )
		return false;
	Matrix3x4 inv;
	BodyInvertRigid( b.gunEntity, inv );
	BodyConcat( inv, b.gunBones[b.gunMagBone], rel );
	float p[3], s;
	if ( !GunScalePivot( b, b.gunBones, kBodyMaxBones, p, s ) )
		s = 1.0f;
	for ( int r = 0; r < 3; ++r )
	{
		rel.m[r][0] *= s;
		rel.m[r][1] *= s;
		rel.m[r][2] *= s;
		rel.m[r][3] = 0.0f;
	}
	return true;
}

// Rotate a matrix's 3x3 by `deg` about a world axis (unit), in place.
inline void BodyRotateAbout( Matrix3x4& m, const float axis[3], float deg )
{
	const float a = deg * 0.01745329252f, c = cosf( a ), s = sinf( a ), t = 1.0f - c;
	const float x = axis[0], y = axis[1], z = axis[2];
	const float R[3][3] = { { t * x * x + c, t * x * y - s * z, t * x * z + s * y },
							{ t * x * y + s * z, t * y * y + c, t * y * z - s * x },
							{ t * x * z - s * y, t * y * z + s * x, t * z * z + c } };
	Matrix3x4 o = m;
	for ( int r = 0; r < 3; ++r )
		for ( int k = 0; k < 3; ++k )
			o.m[r][k] = R[r][0] * m.m[0][k] + R[r][1] * m.m[1][k] + R[r][2] * m.m[2][k];
	m = o;
}

// The magazine drops out of the gun: it starts exactly where the gun's
// magazine was drawn, is pushed out of the well, tumbles, falls under gravity
// and lies on the floor for a moment before it goes.
inline void StartMagFall( BodyProof& b )
{
	Matrix3x4 rel;
	const ManualReloadGeometry g = ReloadGeometry( b );
	if ( !g.valid || !MagInGun( b, rel ) )
		return;
	Matrix3x4 rot = b.gunEntity;
	for ( int r = 0; r < 3; ++r )
		rot.m[r][3] = 0.0f;
	BodyConcat( rot, rel, b.fallMat );
	for ( int r = 0; r < 3; ++r )
	{
		b.fallMat.m[r][3] = g.well[r];
		// Out of the bottom of the well, a little toward the player.
		b.fallVel[r] = -b.gunEntity.m[r][2] * 45.0f - b.gunEntity.m[r][0] * 10.0f;
		b.fallAxis[r] = b.gunEntity.m[r][1];   // tumbles end over end
	}
	b.fallModel = b.gunModel;
	b.fallBones = b.gunBoneCount;
	b.fallBone = b.gunMagBone;
	b.fallStartMs = GetTickCount();
	b.fallActive = true;
}

inline void DrawFallingMag( void* thisptr, void* edx, BodyProof& b )
{
	const float kGravity = 600.0f;      // sv_gravity, units / s^2
	const float kLie = 2.5f;            // seconds before it goes
	const float t = (float)( GetTickCount() - b.fallStartMs ) * 0.001f;
	if ( t > kLie || b.fallModel != b.gunModel )
	{
		b.fallActive = false;
		return;
	}
	// Time it reaches the floor: z0 + vz t - g t^2 / 2 = floor + 1.
	const float z0 = b.fallMat.m[2][3], vz = b.fallVel[2];
	const float drop = z0 - ( b.floorZ + 1.0f );
	float tLand = kLie;
	if ( drop > 0.0f )
		tLand = ( vz + sqrtf( vz * vz + 2.0f * kGravity * drop ) ) / kGravity;
	else
		tLand = 0.0f;
	const float te = t < tLand ? t : tLand;
	Matrix3x4 m = b.fallMat;
	BodyRotateAbout( m, b.fallAxis, 540.0f * te );
	m.m[0][3] += b.fallVel[0] * te;
	m.m[1][3] += b.fallVel[1] * te;
	m.m[2][3] += vz * te - 0.5f * kGravity * te * te;
	b.fallMag.Place( b.fallModel, b.fallBones, b.fallBone, m );
	if ( MagDrawGuarded( thisptr, edx, b.fallMag ) < 0 )
		++b.magFaults;
}

// The gun's own magazine where the gun draws it (scaled like the gun).
inline bool SeatedMagWorld( const BodyProof& b, Matrix3x4& out )
{
	if ( b.gunMagBone < 0 || b.gunMagBone >= b.gunBoneCount || b.gunMagBone >= kBodyMaxBones )
		return false;
	float p[3] = { 0.0f, 0.0f, 0.0f }, s = 1.0f;
	if ( !GunScalePivot( b, b.gunBones, kBodyMaxBones, p, s ) )
		s = 1.0f;
	out = b.gunBones[b.gunMagBone];
	for ( int r = 0; r < 3; ++r )
	{
		for ( int c = 0; c < 3; ++c )
			out.m[r][c] *= s;
		out.m[r][3] = p[r] + s * ( out.m[r][3] - p[r] );
	}
	return true;
}

// The loose magazines: one on the hip pouch, one in the off hand while held.
// Drawn after the body, in the same pass.
inline void DrawLooseMags( void* thisptr, void* edx )
{
	BodyProof& b = Body();
	if ( b.magFaults > 3 )
		return;
	for ( int i = 0; i < 3; ++i )
		if ( b.wheelGunOn[i] && b.wheelGun[i].Model() &&
			 MagDrawGuarded( thisptr, edx, b.wheelGun[i] ) < 0 )
			++b.magFaults;
	if ( b.holsterGunOn && b.holsterGun.Model() &&
		 MagDrawGuarded( thisptr, edx, b.holsterGun ) < 0 )
		++b.magFaults;
	// The grenades' glow is a huge sprite meant for one in flight.
	Probe().SetScopedHide( "grenade_glow" );
	for ( int i = 0; i < 5; ++i )
		if ( b.beltNadeOn[i] && b.beltNade[i].Model() &&
			 MagDrawGuarded( thisptr, edx, b.beltNade[i] ) < 0 )
			++b.magFaults;
	if ( b.handNadeOn && b.handNade.Model() && MagDrawGuarded( thisptr, edx, b.handNade ) < 0 )
		++b.magFaults;
	Probe().SetScopedHide( nullptr );
	if ( !b.gunModel )
		return;
	if ( b.fallActive )
		DrawFallingMag( thisptr, edx, b );
	if ( !b.magOnHip && !b.magInHand )
		return;
	Matrix3x4 rel;
	if ( !MagInGun( b, rel ) )
		return;
	if ( b.magOnHip && b.pouchValid )
	{
		// Upright, facing the way the body faces, as it would sit in a level gun.
		Matrix3x4 frame, world;
		const QAngle a = { 0.0f, b.pouchYaw, 0.0f };
		BodyAngleMatrix( a, b.pouchWorld, frame );
		BodyConcat( frame, rel, world );
		b.hipMag.Place( b.gunModel, b.gunBoneCount, b.gunMagBone, world );
		if ( MagDrawGuarded( thisptr, edx, b.hipMag ) < 0 )
			++b.magFaults;
	}
	if ( b.magInHand && b.magHandValid )
	{
		// Posed in the tool (mag_<gun>): placed from the hand by PoseReloadHands.
		// The magnum's well: near the gun the magazine runs on a rail along the
		// gun's up axis -- in the well, sliding out, or sliding in -- and only
		// follows the hand once it is clear.
		Matrix3x4 place = b.magHandWorld;
		Matrix3x4 seated;
		if ( b.magRail > 0.0f && b.gunEntityValid && SeatedMagWorld( b, seated ) )
		{
			float up[3] = { b.gunEntity.m[0][2], b.gunEntity.m[1][2], b.gunEntity.m[2][2] };
			const float ul = sqrtf( up[0] * up[0] + up[1] * up[1] + up[2] * up[2] );
			if ( ul > 0.001f )
			{
				float d[3], along = 0.0f;
				for ( int r = 0; r < 3; ++r )
				{
					up[r] /= ul;
					d[r] = b.magHandWorld.m[r][3] - seated.m[r][3];
					along -= d[r] * up[r];   // + = pulled down, out of the well
				}
				float lat2 = 0.0f;
				for ( int r = 0; r < 3; ++r )
				{
					const float p = d[r] + up[r] * along;
					lat2 += p * p;
				}
				if ( along < b.magRail && lat2 < 3.5f * 3.5f )
				{
					const float out = along > 0.0f ? along : 0.0f;
					place = seated;
					for ( int r = 0; r < 3; ++r )
						place.m[r][3] -= up[r] * out;
					++b.magOnRail;
				}
			}
		}
		b.handMag.Place( b.gunModel, b.gunBoneCount, b.gunMagBone, place );
		if ( MagDrawGuarded( thisptr, edx, b.handMag ) < 0 )
			++b.magFaults;
	}
	else if ( b.magInHand )
	{
		// Not posed yet: in the palm, turned as the off controller is turned --
		// as if the controller were the gun.
		float palm[3];
		if ( OffPalmWorld( b, palm ) )
		{
			Matrix3x4 frame, world;
			BodyAngleMatrix( b.offAngWorld, Vector{ palm[0], palm[1], palm[2] }, frame );
			BodyConcat( frame, rel, world );
			b.handMag.Place( b.gunModel, b.gunBoneCount, b.gunMagBone, world );
			if ( MagDrawGuarded( thisptr, edx, b.handMag ) < 0 )
				++b.magFaults;
		}
	}
	if ( b.magFaults > 3 )
		LogError( "manual reload: drawing the loose magazine faulted -- not drawn again" );
}

// Manual reload's off-hand pose (tool item mag_<gun>, authored on Blade's RIGHT
// hand like every grip; the off hand is the other side from the gun hand, so
// the mirror is the gun's flipped). The hand stays where the controller put it
// and the MAGAZINE is placed from it through the pose. With L the pose and
//         H the hand as placed, the frame is F = H L^-1, or mirrored
//         F = H Dz L^-1 Dy (Reflect is S M Dz across the frame's y = 0 plane).
inline void PoseReloadHands( BodyProof& b )
{
	b.magHandValid = false;
	const bool mirror = !b.gunMirror;
	const int offSide = b.gunMirror ? 1 : 0;
	float p[3] = { 0.0f, 0.0f, 0.0f }, s = 1.0f;
	if ( !GunScalePivot( b, b.gunBones, kBodyMaxBones, p, s ) )
		s = 1.0f;

	const GripSection* mg = b.magGrip;
	if ( b.magInHand && mg && mg->Valid() && b.magGripBone >= 0 &&
		 b.magGripBone < b.gunBoneCount )
	{
		const int hb = b.renderable.HandBone( offSide );
		if ( hb < 0 )
			return;
		const Matrix3x4 H = b.renderable.BoneWorld( hb );
		GripHand h = mg->hand;
		for ( int k = 0; k < 3; ++k )
			h.pose[k] *= s;
		Matrix3x4 L, Linv, F;
		BodyAngleMatrix( QAngle{ h.pose[3], h.pose[4], h.pose[5] },
						 Vector{ h.pose[0], h.pose[1], h.pose[2] }, L );
		BodyInvertRigid( L, Linv );
		if ( !mirror )
			BodyConcat( H, Linv, F );
		else
		{
			Matrix3x4 Dz = {}, Dy = {}, t1, t2;
			Dz.m[0][0] = 1.0f; Dz.m[1][1] = 1.0f; Dz.m[2][2] = -1.0f;
			Dy.m[0][0] = 1.0f; Dy.m[1][1] = -1.0f; Dy.m[2][2] = 1.0f;
			BodyConcat( H, Dz, t1 );
			BodyConcat( t1, Linv, t2 );
			BodyConcat( t2, Dy, F );
		}
		b.renderable.PoseFromGrip( 1, h, F, mirror );
		// The magazine bone: F * scale(s) * inverse(frame).
		Matrix3x4 frame, finv;
		memcpy( &frame, mg->frame, sizeof( frame ) );
		BodyInvertRigid( frame, finv );
		for ( int r = 0; r < 3; ++r )
			for ( int c = 0; c < 4; ++c )
				finv.m[r][c] *= s;
		BodyConcat( F, finv, b.magHandWorld );
		// The gun frame's up, as held: the way the magazine's top points.
		{
			const float ux = F.m[0][2], uy = F.m[1][2], uz = F.m[2][2];
			const float l = sqrtf( ux * ux + uy * uy + uz * uz );
			b.magHandUpValid = l > 0.001f;
			if ( b.magHandUpValid )
			{
				b.magHandUp[0] = ux / l;
				b.magHandUp[1] = uy / l;
				b.magHandUp[2] = uz / l;
			}
		}
		b.magHandValid = true;
	}
}

// The grenade in the off hand: posed in the tool as `frag_grenade` (Blade's
// RIGHT hand), applied to the off hand exactly as the magazine pose is -- the
// hand stays on the controller and the grenade is placed from it. The model is
// one bone (static_prop), so its world is F * scale * inverse(frame).
inline void PoseGrenadeHand( BodyProof& b )
{
	if ( !b.nadeInHand || !b.nadeModel )
		return;
	const GripSection* g = Grips().Find( "frag_grenade" );
	if ( !g || !g->Valid() )
		return;
	const bool mirror = !b.gunMirror;
	const int offSide = b.gunMirror ? 1 : 0;
	const int hb = b.renderable.HandBone( offSide );
	if ( hb < 0 )
		return;
	const float s = g->scale > 0.0f ? g->scale : 1.0f;
	const Matrix3x4 H = b.renderable.BoneWorld( hb );
	GripHand h = g->hand;
	for ( int k = 0; k < 3; ++k )
		h.pose[k] *= s;
	Matrix3x4 L, Linv, F;
	BodyAngleMatrix( QAngle{ h.pose[3], h.pose[4], h.pose[5] },
					 Vector{ h.pose[0], h.pose[1], h.pose[2] }, L );
	BodyInvertRigid( L, Linv );
	if ( !mirror )
		BodyConcat( H, Linv, F );
	else
	{
		Matrix3x4 Dz = {}, Dy = {}, t1, t2;
		Dz.m[0][0] = 1.0f; Dz.m[1][1] = 1.0f; Dz.m[2][2] = -1.0f;
		Dy.m[0][0] = 1.0f; Dy.m[1][1] = -1.0f; Dy.m[2][2] = 1.0f;
		BodyConcat( H, Dz, t1 );
		BodyConcat( t1, Linv, t2 );
		BodyConcat( t2, Dy, F );
	}
	b.renderable.PoseFromGrip( 1, h, F, mirror );
	Matrix3x4 frame, finv, world;
	memcpy( &frame, g->frame, sizeof( frame ) );
	BodyInvertRigid( frame, finv );
	for ( int r = 0; r < 3; ++r )
		for ( int c = 0; c < 4; ++c )
			finv.m[r][c] *= s;
	BodyConcat( F, finv, world );
	b.handNade.Place( b.nadeModel, 1, 0, world );
	b.handNadeOn = true;
	++b.nadePosed;
}

// The viewmodel's SetupBones: the game's bones, then -- for a gun with a
// `scale` in sinvr_grips.ini -- every bone grown about the gun hand's palm,
// which is where the engine skins the gun from. The game's own copy (muzzle
// flash, shells) is not touched, and nor is our read for the hand pose.
using SetupBonesFn = bool( __fastcall* )( void* thisptr, void* edx, Matrix3x4* out, int max,
										  int mask, float time );
inline SetupBonesFn g_originalVmSetupBones = nullptr;

inline bool __fastcall Detour_VmSetupBones( void* thisptr, void* edx, Matrix3x4* out, int max,
											 int mask, float time )
{
	const bool ok = g_originalVmSetupBones( thisptr, edx, out, max, mask, time );
	BodyProof& b = Body();
	if ( !ok || !out || b.inGunRead || !b.enabled || !b.viewModel ||
		 thisptr != (void*)( (unsigned char*)b.viewModel + 4 ) || b.gunBoneCount <= 0 ||
		 !b.renderable.HandsOnly() )
		return ok;
	const int n = ( b.gunBoneCount < max ) ? b.gunBoneCount : max;

	// Manual reload (manual_reload.h): the magazine out of the gun is its bone
	// shrunk to a point; the magnum's slide locks back.
	if ( b.magHidden && b.gunMagBone >= 0 && b.gunMagBone < n )
		for ( int r = 0; r < 3; ++r )
			out[b.gunMagBone].m[r][0] = out[b.gunMagBone].m[r][1] = out[b.gunMagBone].m[r][2] = 0.0f;
	// The loose round shows only while it is at the gun -- the moment a reload
	// puts it in -- and is folded away everywhere else.
	if ( b.gunPropAlways && b.gunPropBone >= 0 && b.gunPropBone < n )
	{
		for ( int r = 0; r < 3; ++r )
			out[b.gunPropBone].m[r][0] = out[b.gunPropBone].m[r][1] = out[b.gunPropBone].m[r][2] = 0.0f;
		++b.propHidden;
	}
	else if ( b.gunPropBone >= 0 && b.gunPropBone < n && b.gunMagBone >= 0 && b.gunMagBone < n )
	{
		float d2 = 0.0f;
		for ( int r = 0; r < 3; ++r )
		{
			const float d = out[b.gunPropBone].m[r][3] - out[b.gunMagBone].m[r][3];
			d2 += d * d;
		}
		if ( d2 > 8.0f * 8.0f )
		{
			for ( int r = 0; r < 3; ++r )
				out[b.gunPropBone].m[r][0] = out[b.gunPropBone].m[r][1] = out[b.gunPropBone].m[r][2] = 0.0f;
			++b.propHidden;
		}
	}
	if ( b.slideBack > 0.0f && b.gunSlideBone >= 0 && b.gunSlideBone < n && b.gunEntityValid )
		for ( int r = 0; r < 3; ++r )
			out[b.gunSlideBone].m[r][3] -= b.gunEntity.m[r][0] * b.slideBack;

	float p[3], s;
	if ( !GunScalePivot( b, out, max, p, s ) )
		return ok;
	for ( int i = 0; i < n; ++i )
		for ( int r = 0; r < 3; ++r )
		{
			out[i].m[r][0] *= s;
			out[i].m[r][1] *= s;
			out[i].m[r][2] *= s;
			out[i].m[r][3] = p[r] + s * ( out[i].m[r][3] - p[r] );
		}
	++b.gunScaled;
	return ok;
}

// Someone else's model, with every bone moved by one matrix.
class MovedRenderable : public BodyClientRenderable
{
public:
	MovedRenderable( void* inner, const Matrix3x4& by, const Matrix3x4& at )
		: m_in( static_cast<BodyClientRenderable*>( inner ) ), m_by( by ), m_origin( GrabOrigin( at ) ),
		  m_angles( GrabAngles( at ) )
	{
	}
	void* GetIClientUnknown() override { return m_in->GetIClientUnknown(); }
	const Vector& GetRenderOrigin() override { return m_origin; }
	const QAngle& GetRenderAngles() override { return m_angles; }
	bool ShouldDraw() override { return m_in->ShouldDraw(); }
	bool IsTransparent() override { return m_in->IsTransparent(); }
	bool UsesFrameBufferTexture() override { return m_in->UsesFrameBufferTexture(); }
	unsigned short GetShadowHandle() const override { return m_in->GetShadowHandle(); }
	unsigned short& RenderHandle() override { return m_in->RenderHandle(); }
	const void* GetModel() const override { return m_in->GetModel(); }
	int DrawModel( int f ) override { return m_in->DrawModel( f ); }
	int GetBody() override { return m_in->GetBody(); }
	void ComputeFxBlend() override { m_in->ComputeFxBlend(); }
	int GetFxBlend() override { return m_in->GetFxBlend(); }
	void GetColorModulation( float* c ) override { m_in->GetColorModulation( c ); }
	bool LODTest() override { return m_in->LODTest(); }
	bool SetupBones( Matrix3x4* out, int maxBones, int mask, float time ) override
	{
		// Only as many as the model has are written; the rest is left alone.
		static Matrix3x4 bones[kBodyMaxBones];
		const int room = maxBones < kBodyMaxBones ? maxBones : kBodyMaxBones;
		for ( int i = 0; i < room; ++i )
			bones[i].m[0][0] = kUnset;
		if ( !m_in->SetupBones( out ? bones : nullptr, room, mask, time ) )
			return false;
		for ( int i = 0; out && i < room; ++i )
			if ( bones[i].m[0][0] != kUnset )
				out[i] = GrabMul( m_by, bones[i] );
		return true;
	}
	void SetupWeights() override { m_in->SetupWeights(); }
	void DoAnimationEvents() override { m_in->DoAnimationEvents(); }
	void* GetPVSNotifyInterface() override { return m_in->GetPVSNotifyInterface(); }
	void GetRenderBounds( Vector& a, Vector& b ) override { m_in->GetRenderBounds( a, b ); }
	void GetRenderBoundsWorldspace( Vector& a, Vector& b ) override { m_in->GetRenderBoundsWorldspace( a, b ); }
	void GetShadowRenderBounds( Vector& a, Vector& b, int t ) override { m_in->GetShadowRenderBounds( a, b, t ); }
	bool ShouldReceiveProjectedTextures( int f ) override { return m_in->ShouldReceiveProjectedTextures( f ); }
	bool GetShadowCastDistance( float* d, int t ) const override { return m_in->GetShadowCastDistance( d, t ); }
	bool GetShadowCastDirection( Vector* d, int t ) const override { return m_in->GetShadowCastDirection( d, t ); }

private:
	static constexpr float kUnset = -7.25e30f;
	BodyClientRenderable* m_in;
	Matrix3x4 m_by;
	Vector m_origin;
	QAngle m_angles;
};

// The off hand's pick-up (sdk/hand_grab.h): its target glows, and what it carries
// is drawn at this frame's hand.
inline int GrabModelDraw( void* thisptr, void* edx, int flags, void* renderable, unsigned short instance,
						  int entIndex, const void* model, const Vector& origin, const QAngle& angles, int skin,
						  int body, int hitboxSet, const Matrix3x4* modelToWorld, const Matrix3x4* lightingOffset )
{
	if ( renderable && Grab().Moves( entIndex ) )
	{
		const Matrix3x4 at = Grab().DrawnAt( origin, angles );
		const Matrix3x4 by = GrabMul( at, GrabInverse( GrabMatrix( angles, origin ) ) );
		MovedRenderable moved( renderable, by, at );
		const Vector o = GrabOrigin( at );
		const QAngle a = GrabAngles( at );
		Matrix3x4 world;
		if ( modelToWorld )
			world = GrabMul( by, *modelToWorld );
		return g_originalModelDraw( thisptr, edx, flags, static_cast<BodyClientRenderable*>( &moved ), instance,
									entIndex, model, o, a, skin, body, hitboxSet, modelToWorld ? &world : nullptr,
									lightingOffset );
	}
	const float glow = renderable ? Grab().GlowFor( entIndex ) : 0.0f;
	if ( glow > 0.0f )
	{
		Vector lo = { -8, -8, -8 }, hi = { 8, 8, 8 };
		static_cast<BodyClientRenderable*>( renderable )->GetRenderBounds( lo, hi );
		const Matrix3x4 m = GrabMatrix( angles, origin );
		float box[8][3];
		for ( int i = 0; i < 8; ++i )
		{
			const Vector c = GrabRotate( m, Vector{ i & 1 ? hi.x : lo.x, i & 2 ? hi.y : lo.y, i & 4 ? hi.z : lo.z } );
			box[i][0] = origin.x + c.x;
			box[i][1] = origin.y + c.y;
			box[i][2] = origin.z + c.z;
		}
		const CViewSetup* vs = Stereo().ViewSetup();
		const Vector e = vs ? vs->origin : Vector{ origin.x - 50.0f, origin.y, origin.z };
		const float eye[3] = { e.x, e.y, e.z };
		Glow().Aim( glow, entIndex, Grab().Latched( entIndex ), box, eye );
	}
	const int r = g_originalModelDraw( thisptr, edx, flags, renderable, instance, entIndex, model, origin, angles,
									   skin, body, hitboxSet, modelToWorld, lightingOffset );
	Glow().Done();
	return r;
}

inline int __fastcall Detour_ModelDraw( void* thisptr, void* edx, int flags, void* renderable,
										unsigned short instance, int entIndex, const void* model,
										const Vector& origin, const QAngle& angles, int skin,
										int body, int hitboxSet, const Matrix3x4* modelToWorld,
										const Matrix3x4* lightingOffset )
{
	const int result =
		entIndex > 0 && Stereo().InEyePass() && !Body().inOurDraw
			? GrabModelDraw( thisptr, edx, flags, renderable, instance, entIndex, model, origin, angles, skin,
							 body, hitboxSet, modelToWorld, lightingOffset )
			: g_originalModelDraw( thisptr, edx, flags, renderable, instance, entIndex, model, origin, angles, skin,
								   body, hitboxSet, modelToWorld, lightingOffset );

	BodyProof& b = Body();
	if ( !b.enabled || b.failed || b.inOurDraw || !b.renderable.Placed() ||
		 !Stereo().InEyePass() )
		return result;

	const int pass = Stereo().CurrentEye() + 2 * (int)( Stereo().EyeFrameCount() & 0x3FFFFFFF );
	if ( pass != b.lastPassDrawn )
	{
		b.lastPassDrawn = pass;
		b.drawnTargetCount = 0;
	}

	const CViewSetup* vs = Stereo().ViewSetup();
	Vector cam = { 0.0f, 0.0f, 0.0f };
	const bool haveCam = Stereo().LastViewCamera( cam );
	float gap = -1.0f, modelDist = -1.0f;
	if ( vs && haveCam )
	{
		const float dx = cam.x - vs->origin.x, dy = cam.y - vs->origin.y, dz = cam.z - vs->origin.z;
		gap = sqrtf( dx * dx + dy * dy + dz * dz );
		b.lastCamGap = gap;
	}
	if ( vs )
	{
		const float mx = origin.x - vs->origin.x, my = origin.y - vs->origin.y,
					mz = origin.z - vs->origin.z;
		modelDist = sqrtf( mx * mx + my * my + mz * mz );
	}

	// The viewmodel's renderable is the entity plus 4: C_BaseEntity's
	// IClientRenderable base follows IClientUnknown in IClientEntity.
	const bool isViewModel =
		b.viewModel && renderable == (void*)( (unsigned char*)b.viewModel + 4 );
	if ( isViewModel )
		b.lastVmPass = pass;
	const bool armed = b.viewModel && ( pass - b.lastVmPass ) <= 4;

	constexpr float kNearModel = 4096.0f;
	int drawn = 0;
	bool drewHere = false;
	void* target = g_currentRt0;
	bool wantDraw = false;
	if ( armed )
	{
		// Straight after the gun, once per eye.
		if ( isViewModel && b.vmDrawnPass != pass )
		{
			b.vmDrawnPass = pass;
			wantDraw = true;
			++b.afterGun;

			// The gun hand: Blade's right hand from the game's, right here,
			// once per eye -- the same frame the gun was drawn with.
			if ( b.renderable.HandsOnly() && b.gunMapped && model == b.gunModel )
			{
				b.inGunRead = true;
				const bool gunRead =
					GunSetupBonesGuarded( renderable, b.gunBones, b.renderable.m_lastTime );
				b.inGunRead = false;
				if ( gunRead )
				{
					++b.gunReads;
					// The mirror plane: through the gun's centre-line bone (else
					// the game's hand), facing the gun's own left.
					Matrix3x4 gunFrame;
					BodyAngleMatrix( angles, origin, gunFrame );
					const float nrm[3] = { gunFrame.m[0][1], gunFrame.m[1][1], gunFrame.m[2][1] };
					int cb = b.renderable.GunCentre();
					if ( cb < 0 || cb >= kBodyMaxBones )
						cb = b.gunHandBone;
					float ctr[3] = { 0.0f, 0.0f, 0.0f };
					if ( cb >= 0 && cb < kBodyMaxBones )
						for ( int k = 0; k < 3; ++k )
							ctr[k] = b.gunBones[cb].m[k][3];
					b.gunEntity = gunFrame;
					b.gunEntityValid = true;
					const int gunSide = b.gunMirror ? 0 : 1;
					const GripSection* g = b.grip;
					if ( g && g->Valid() && b.gripFrameBone >= 0 &&
						 b.gripFrameBone < kBodyMaxBones )
					{
						// The tool's pose, on the gun frame (grip_pose.h).
						Matrix3x4 frame, frameWorld;
						memcpy( &frame, g->frame, sizeof( frame ) );
						BodyConcat( b.gunBones[b.gripFrameBone], frame, frameWorld );
						b.renderable.PoseFromGrip( 1, g->hand, frameWorld, b.gunMirror );
						// Where the support hand goes, for the two-handed grab.
						// Measured in the weapon controller's frame only while
						// one-handed: held, the gun turns to the two-hand aim and
						// the pose no longer sits where the controller alone puts it.
						b.supportWorldValid = SupportPalmWorld( b, *g, frameWorld, b.supportWorld );
						if ( b.supportWorldValid && b.weaponCtrlValid && !b.gunOffHand )
						{
							BodyCtrlLocal( b.weaponCtrlWorld, b.supportWorld, b.roomScale,
										   b.supportLocal );
							b.supportLocalValid = true;
							strncpy_s( b.supportModel, g->name, _TRUNCATE );
						}
						if ( b.gunOffHand && g->support.valid )
						{
							// A scaled gun: the support hand's spot grows with it.
							GripHand sup = g->support;
							float piv[3];
							if ( g->scale != 1.0f && GripPivot( b, *g, piv ) )
								for ( int k = 0; k < 3; ++k )
									sup.pose[k] = piv[k] + g->scale * ( sup.pose[k] - piv[k] );
							b.renderable.PoseFromGrip( 0, sup, frameWorld, b.gunMirror );
						}
						else if ( b.gunOffHand )
							b.renderable.PoseFromGun( 1 - gunSide, b.gunBones, kBodyMaxBones,
													  b.gunMirror, ctr, nrm, 8.0f );
					}
					else
					{
						b.supportWorldValid = false;
						b.renderable.PoseFromGun( gunSide, b.gunBones, kBodyMaxBones, b.gunMirror,
												  ctr, nrm );
						if ( b.gunOffHand )
							b.renderable.PoseFromGun( 1 - gunSide, b.gunBones, kBodyMaxBones,
													  b.gunMirror, ctr, nrm, 8.0f );
					}
					PoseReloadHands( b );
					PoseGrenadeHand( b );
					b.renderable.LetGo( b.gunMirror ? 1 : 0, b.letGo );
				}
				else
				{
					++b.gunReadFails;
				}
			}
		}
	}
	else if ( !( flags & kStudioTransparency ) && modelDist >= 0.0f &&
			  modelDist < kNearModel && b.drawnTargetCount < 4 )
	{
		// Unarmed: once per colour target per eye, after the first near model.
		bool seen = false;
		for ( int i = 0; i < b.drawnTargetCount; ++i )
			if ( b.drawnTargets[i] == target )
				seen = true;
		if ( !seen )
		{
			b.drawnTargets[b.drawnTargetCount++] = target;
			wantDraw = true;
			++b.afterNear;
		}
	}
	{
		if ( wantDraw )
		{
			b.inOurDraw = true;
			drawn = BodyDrawGuarded( thisptr, edx );
			if ( drawn >= 0 )
				DrawLooseMags( thisptr, edx );
			b.inOurDraw = false;
			drewHere = true;
			if ( drawn < 0 )
			{
				++b.drawFaults;
				b.failed = true;
				_snprintf_s( b.failReason, sizeof( b.failReason ), _TRUNCATE,
							 "faulted inside DrawModel -- the renderable layout does not "
							 "match this engine" );
				LogError( "body proof: %s. OFF for this session.", b.failReason );
			}
			else
			{
				++b.draws;
				b.lastResult = drawn;
				if ( drawn == 0 )
					++b.drewNothing;
			}
		}
	}

	// ---- the dump: every model draw of one left-eye pass, twice a session ----
	if ( b.dumpsLeft > 0 && b.framesPlaced > 300 && b.dumpPass < 0 && Stereo().CurrentEye() == 0 )
	{
		b.dumpPass = pass;
		b.dumpLines = 0;
		Log( "body proof: --- DUMP of every model draw in one left-eye pass --- eye at "
			 "(%.0f %.0f %.0f)", vs ? vs->origin.x : 0.0f, vs ? vs->origin.y : 0.0f,
			 vs ? vs->origin.z : 0.0f );
	}
	if ( b.dumpPass == pass && b.dumpLines < 120 )
	{
		const char* name = nullptr;
		if ( b.modelInfo && model )
		{
			__try
			{
				name = VCall<3, const char*, const void*>( b.modelInfo, model );
			}
			__except ( EXCEPTION_EXECUTE_HANDLER )
			{
				name = nullptr;
			}
		}
		Log( "body proof:   [%3d] flags=0x%08X ent=%4d %-48s model %6.0f from eye | "
			 "target %p%s%s",
			 b.dumpLines, (unsigned)flags, entIndex, name ? name : "?", modelDist,
			 target, isViewModel ? "  (THE GUN)" : "",
			 drewHere ? ( drawn > 0 ? "  <== BLADE DRAWN HERE (engine drew it)"
									: "  <== BLADE DRAWN HERE (engine returned 0)" ) : "" );
		++b.dumpLines;
	}
	else if ( b.dumpPass >= 0 && b.dumpPass != pass )
	{
		Log( "body proof: --- END DUMP (%d draw(s) listed) ---", b.dumpLines );
		b.dumpPass = -1;
		--b.dumpsLeft;
		b.framesPlaced = 0;    // the second dump comes another 300 frames later
	}
	return result;
}

} // namespace sinvr
