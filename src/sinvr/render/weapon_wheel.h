// The weapon wheel -- hold the off hand's upper button (B / Y), point the off
// hand at a weapon, let go to switch to it. Released in the middle, nothing
// changes.
//
// ---- WHAT IS DRAWN ---------------------------------------------------------------
//
// Two layers, because the engine and the overlay can each do one half well:
//
//   * the GUNS are the game's own viewmodels, drawn through the same
//     DrawModel path as Blade's body (body_model.h, BonesRenderable) -- lit,
//     textured, in the world. Their pose is the gun as the game draws it at
//     idle, relative to the gun's draw frame: taken live whenever a gun is held,
//     and otherwise from the tool snapshot the mod already writes
//     (sinvr_gamepose\<gun>.txt). The bind pose is no use here -- the idle
//     animation is what lines the parts up.
//   * the DISCS are drops of golden syrup, a shader on a quad (syrup.h), and the
//     AMMO numbers pre-transformed triangles, both drawn over each eye after the
//     scene, like the comfort vignette. No font: the digits are seven-segment
//     quads, which is all two numbers need. Without the shader, plain discs.
//
// The overlay has no depth, so the discs are translucent and the guns show
// through them.
//
// ---- WHERE IT IS -------------------------------------------------------------------
//
// It opens where the off hand is, facing the head, and stays put in the world
// while it is open -- the hand moves over it rather than carrying it along.
// Magnum at the top, rifle to the left, scattergun to the right, as their
// slots 1 2 3. A weapon not owned is a dim disc and cannot be picked.
#pragma once

#include <windows.h>
#include <d3d9.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "stereo.h"
#include "d3d9_present_hook.h"
#include "draw_probe.h"
#include "body_model.h"
#include "syrup.h"
#include "../vr/vr_backend.h"
#include "../sdk/netprops.h"
#include "../sdk/client_entity_list.h"
#include "../sdk/model_info.h"
#include "../../common/log.h"

namespace sinvr {

// The player's state for the VR HUD (render/hud_panel.h). -1: not known.
struct HudReading
{
	bool haveWeapon = false;   // something with ammo in hand
	int clip = -1;             // in the gun
	int reserve = -1;          // carried for it
	int alt = -1;              // secondary ammo (the rifle's grenades), -1 none
	int grenades = -1;
	int health = -1;
	float flashlight = -1.0f;  // 0..100
	// Raw, units unknown until seen in the log: the game's breath and poison
	// (mutagen) timers. -1e9: not found.
	float breath = -1e9f;
	float poison = -1e9f;
	int poisoned = -1;         // 0 / 1, -1 not found
};

struct WheelItem
{
	bool owned = false;
	bool active = false;            // the one in hand
	int clip = -1;                  // -1: not known
	int reserve = -1;
	const void* model = nullptr;    // the viewmodel, for the icon
};

// The gun as the game draws it at idle, relative to its draw frame.
struct WheelGunPose
{
	bool valid = false;
	int numBones = 0;
	const void* model = nullptr;
	Matrix3x4 rel[kBodyMaxBones];
	bool hidden[kBodyMaxBones];     // arm bones: collapsed in the icon
};

class WeaponWheel
{
public:
	static constexpr int kItems = 3;

private:
	bool m_showAmmo = true;

public:

	// Slot order and what each is called in the models' names.
	static const char* Key( int i )
	{
		static const char* k[kItems] = { "v_magnum", "v_assault_rifle", "v_scattergun" };
		return ( i >= 0 && i < kItems ) ? k[i] : "";
	}
	static int ItemForModelName( const char* name )
	{
		if ( !name )
			return -1;
		if ( strstr( name, "magnum" ) )
			return 0;
		if ( strstr( name, "assault" ) || strstr( name, "rifle" ) )
			return 1;
		if ( strstr( name, "scatter" ) )
			return 2;
		return -1;
	}

	void SetEnabled( bool on ) { m_enabled = on; }
	bool Enabled() const { return m_enabled; }
	bool Open() const { return m_open; }

	// A held gun, as drawn this frame (unscaled bones and the draw frame).
	void NoteHeldGun( const char* stem, const void* model, const Matrix3x4* bones, int n,
					  const Matrix3x4& entity, const char ( *names )[64] )
	{
		const int i = ItemForModelName( stem );
		if ( i < 0 || !model || n <= 0 || n > kBodyMaxBones )
			return;
		WheelGunPose& p = m_pose[i];
		Matrix3x4 inv;
		BodyInvertRigid( entity, inv );
		for ( int b = 0; b < n; ++b )
		{
			BodyConcat( inv, bones[b], p.rel[b] );
			p.hidden[b] = IsArmBone( names[b] );
		}
		p.numBones = n;
		p.model = model;
		p.valid = true;
	}

	// The gun at idle, relative to its draw frame (the holstered pistol uses it).
	const WheelGunPose& Pose( int i ) const { return m_pose[i < 0 ? 0 : ( i >= kItems ? kItems - 1 : i )]; }

	bool NeedsSnapshot( int i ) const
	{
		return i >= 0 && i < kItems && !m_pose[i].valid && !m_snapTried[i];
	}

	// The tool snapshot, for a gun not held yet this session.
	void LoadSnapshot( int i, const char* path )
	{
		if ( i < 0 || i >= kItems || m_pose[i].valid || m_snapTried[i] )
			return;
		m_snapTried[i] = true;
		FILE* f = nullptr;
		if ( fopen_s( &f, path, "r" ) != 0 || !f )
			return;
		WheelGunPose& p = m_pose[i];
		Matrix3x4 entity = {};
		bool haveEntity = false;
		int n = 0;
		static Matrix3x4 world[kBodyMaxBones];
		char line[1024];
		while ( fgets( line, sizeof( line ), f ) )
		{
			float v[12];
			int idx = -1;
			char name[64] = "";
			if ( !strncmp( line, "entity ", 7 ) &&
				 sscanf_s( line + 7, "%f %f %f %f %f %f %f %f %f %f %f %f", &v[0], &v[1], &v[2],
						   &v[3], &v[4], &v[5], &v[6], &v[7], &v[8], &v[9], &v[10], &v[11] ) == 12 )
			{
				memcpy( &entity, v, sizeof( v ) );
				haveEntity = true;
			}
			else if ( !strncmp( line, "bone ", 5 ) &&
					  sscanf_s( line + 5, "%d %63s %f %f %f %f %f %f %f %f %f %f %f %f", &idx,
								name, (unsigned)sizeof( name ), &v[0], &v[1], &v[2], &v[3], &v[4],
								&v[5], &v[6], &v[7], &v[8], &v[9], &v[10], &v[11] ) == 14 &&
					  idx >= 0 && idx < kBodyMaxBones )
			{
				memcpy( &world[idx], v, sizeof( v ) );
				p.hidden[idx] = IsArmBone( name );
				if ( idx + 1 > n )
					n = idx + 1;
			}
		}
		fclose( f );
		if ( !haveEntity || n <= 0 )
			return;
		Matrix3x4 inv;
		BodyInvertRigid( entity, inv );
		for ( int b = 0; b < n; ++b )
			BodyConcat( inv, world[b], p.rel[b] );
		p.numBones = n;
		p.valid = true;   // the model pointer comes from the inventory
		Log( "weapon wheel: %s icon from the snapshot (%d bones)", Key( i ), n );
	}

	// Once per frame in gameplay, with world-space poses. Returns the item
	// (1..3, magnum / rifle / scattergun) to switch to on the frame the button
	// is let go, else 0.
	int Update( IVRBackend& vr, bool held, const Vector& offWorld, const Vector& headWorld,
				const QAngle& headWorldAng, const WheelItem* items )
	{
		for ( int i = 0; i < kItems; ++i )
			m_items[i] = items[i];
		m_headWorld = headWorld;
		BodyAngleMatrix( headWorldAng, Vector{ 0.0f, 0.0f, 0.0f }, m_head );
		const int offHand = vr.IsLeftHanded() ? kHandRight : kHandLeft;
		int pick = 0;

		if ( !m_enabled )
			held = false;
		if ( held && !m_open )
		{
			// Open at the hand, facing the head (level: the wheel does not tilt
			// with a nod).
			m_open = true;
			m_openMs = GetTickCount();
			m_centre = offWorld;
			Vector f = { offWorld.x - headWorld.x, offWorld.y - headWorld.y, 0.0f };
			float len = sqrtf( f.x * f.x + f.y * f.y );
			if ( len < 0.01f )
			{
				f = { m_head.m[0][0], m_head.m[1][0], 0.0f };
				len = sqrtf( f.x * f.x + f.y * f.y );
			}
			f.x /= len;
			f.y /= len;
			m_fwd = f;
			m_right = { f.y, -f.x, 0.0f };   // forward x up
			m_up = { 0.0f, 0.0f, 1.0f };
			m_hover = -1;
			++m_opens;
			vr.Vibrate( offHand, 0.02f, 120.0f, 0.3f );
		}
		if ( m_open )
		{
			const Vector d = { offWorld.x - m_centre.x, offWorld.y - m_centre.y,
							   offWorld.z - m_centre.z };
			const float x = d.x * m_right.x + d.y * m_right.y + d.z * m_right.z;
			const float y = d.x * m_up.x + d.y * m_up.y + d.z * m_up.z;
			int hover = -1;
			if ( x * x + y * y > kDeadRadius * kDeadRadius )
			{
				float best = -2.0f;
				const float l = sqrtf( x * x + y * y );
				for ( int i = 0; i < kItems; ++i )
				{
					const float a = SlotAngle( i );
					const float c = ( x * cosf( a ) + y * sinf( a ) ) / l;
					if ( c > best )
					{
						best = c;
						hover = i;
					}
				}
				if ( best < 0.5f || !m_items[hover].owned )
					hover = -1;   // more than 60 degrees off, or nothing there
			}
			if ( hover != m_hover && hover >= 0 )
				vr.Vibrate( offHand, 0.015f, 200.0f, 0.25f );
			m_hover = hover;
			if ( !held )
			{
				m_open = false;
				if ( m_hover >= 0 && !m_items[m_hover].active )
				{
					pick = m_hover + 1;
					++m_switches;
					vr.Vibrate( offHand, 0.04f, 160.0f, 0.6f );
				}
				m_hover = -1;
			}
		}
		PlaceIcons();
		return pick;
	}

	// Off in the Hardcore HUD style: no counts under the guns.
	void SetShowAmmo( bool on ) { m_showAmmo = on; }

	void Close()
	{
		m_open = false;
		m_hover = -1;
		PlaceIcons();
	}

	// Once per eye pass, after the scene (with the vignette).
	void Draw( int eye )
	{
		if ( !m_open )
			return;
		// This eye's view as the engine just drew it: the stereo renderer
		// writes each eye into the view setup and leaves it there until both
		// passes are done.
		const CViewSetup* vs = Stereo().OwnsViewSetup() ? Stereo().ViewSetup() : nullptr;
		if ( !vs )
			return;
		m_eyeOrigin = Stereo().LifeEye( vs->origin );
		BodyAngleMatrix( vs->angles, Vector{ 0.0f, 0.0f, 0.0f }, m_eyeAxes );
		m_n = 0;
		m_blobs = 0;
		m_eye = eye;
		m_ok = true;
		// The centre: where "cancel" is.
		Plate( m_centre, 1.4f, 0x40FFFFFF, 9.0f, 0.0f, 1.0f, 0.5f );
		for ( int i = 0; i < kItems; ++i )
		{
			const Vector c = SlotCentre( i );
			const WheelItem& it = m_items[i];
			D3DCOLOR col = !it.owned          ? 0x30808080
						 : ( i == m_hover )   ? 0x90FFD040
						 : it.active          ? 0x60FFFFFF
											  : 0x55E0B020;
			Plate( c, ( i == m_hover ) ? kDisc * 1.12f : kDisc, col, i * 2.3f, i == m_hover ? 1.0f : 0.0f,
				   it.owned ? 1.0f : 0.0f, it.active ? 1.0f : 0.0f );
			if ( m_showAmmo && it.owned && it.clip >= 0 )
			{
				char text[16];
				if ( it.reserve >= 0 )
					_snprintf_s( text, sizeof( text ), _TRUNCATE, "%d/%d", it.clip, it.reserve );
				else
					_snprintf_s( text, sizeof( text ), _TRUNCATE, "%d", it.clip );
				// Under the disc, clear of the gun.
				const float below = kDisc + 0.8f;
				const Vector at = { c.x - m_up.x * below, c.y - m_up.y * below,
									c.z - m_up.z * below };
				Text( at, text, 1.0f, ( i == m_hover ) ? 0xFFFFE070 : 0xF0FFFFFF );
			}
		}
		if ( !m_ok || ( m_n == 0 && m_blobs == 0 ) )
			return;
		Submit();
	}

	void LogState() const
	{
		Log( "weapon wheel: %s | opened %u time(s), %u switch(es), %u eye draw(s), %u failed | "
			 "icons: magnum %s, rifle %s, scattergun %s",
			 m_enabled ? "on (hold the off hand's upper button)" : "off (weapon_wheel = 0)",
			 m_opens, m_switches, m_draws, m_failed, m_pose[0].valid ? "yes" : "no",
			 m_pose[1].valid ? "yes" : "no", m_pose[2].valid ? "yes" : "no" );
	}

private:
	static constexpr float kRadius = 7.0f;       // centre to each weapon, units
	static constexpr float kDisc = 3.0f;         // disc radius
	static constexpr float kDeadRadius = 2.0f;   // the middle: cancel
	static constexpr float kIconLength = 5.2f;   // a gun's length on the wheel

	static float SlotAngle( int i )
	{
		static const float deg[kItems] = { 90.0f, 210.0f, 330.0f };
		return deg[i] * 0.01745329252f;
	}
	Vector SlotCentre( int i ) const
	{
		const float a = SlotAngle( i ), c = cosf( a ) * kRadius, s = sinf( a ) * kRadius;
		return { m_centre.x + m_right.x * c + m_up.x * s, m_centre.y + m_right.y * c + m_up.y * s,
				 m_centre.z + m_right.z * c + m_up.z * s };
	}

	static bool IsArmBone( const char* n )
	{
		return strstr( n, "Bip01" ) || strstr( n, "strap" ) || strstr( n, "Anim_" ) ||
			   strstr( n, "Finger" ) || strstr( n, "Hand" ) || strstr( n, "Arm" ) ||
			   strstr( n, "Clavicle" ) || strstr( n, "Forearm" );
	}

public:
	// Each gun's centre and length in its draw frame (x along the barrel),
	// measured from the game's idle pose.
	static void IconFit( int i, float centre[3], float& length )
	{
		static const float c[kItems][3] = { { 28.54f, -9.49f, -7.22f },
											{ 26.6f, -7.82f, -8.91f },
											{ 13.5f, -2.45f, -9.91f } };
		static const float len[kItems] = { 14.2f, 25.7f, 31.2f };
		memcpy( centre, c[i], sizeof( float ) * 3 );
		length = len[i];
	}

	// The 3D guns, handed to the body's draw (BodyProof::wheelGun). The engine draws
	// them, so in the board view they have to be placed in its scale: called again
	// once this frame's is known.
	void PlaceIcons()
	{
		BodyProof& b = Body();
		for ( int i = 0; i < kItems; ++i )
		{
			const WheelGunPose& p = m_pose[i];
			const void* model = m_items[i].model ? m_items[i].model : p.model;
			b.wheelGunOn[i] = m_open && p.valid && model && m_items[i].owned;
			if ( !b.wheelGunOn[i] )
				continue;
			float ctr[3], len;
			IconFit( i, ctr, len );
			const float s = kIconLength / len * ( i == m_hover ? 1.12f : 1.0f ) * Stereo().LifeScale();
			// Barrel to the left, top up, the gun's left side toward the player.
			const Vector at = Stereo().LifeToWorld( SlotCentre( i ) );
			Matrix3x4 place = {};
			const Vector ax[3] = { { -m_right.x, -m_right.y, -m_right.z },
								   { -m_fwd.x, -m_fwd.y, -m_fwd.z },
								   { m_up.x, m_up.y, m_up.z } };
			for ( int r = 0; r < 3; ++r )
			{
				const float col[3] = { r == 0 ? ax[0].x : r == 1 ? ax[0].y : ax[0].z,
									   r == 0 ? ax[1].x : r == 1 ? ax[1].y : ax[1].z,
									   r == 0 ? ax[2].x : r == 1 ? ax[2].y : ax[2].z };
				place.m[r][0] = col[0] * s;
				place.m[r][1] = col[1] * s;
				place.m[r][2] = col[2] * s;
				place.m[r][3] = ( r == 0 ? at.x : r == 1 ? at.y : at.z ) -
								( place.m[r][0] * ctr[0] + place.m[r][1] * ctr[1] +
								  place.m[r][2] * ctr[2] );
			}
			b.wheelGun[i].Place( model, p.numBones, place, p.rel, p.hidden, at );
			// In the board view that is up by the player's giant head, often above
			// the ceiling, where it is black: lit as the character is.
			if ( Stereo().LifeScale() > 1.01f )
				b.wheelGun[i].LightAt( b.renderable.Origin() );
		}
	}

private:
	// ---- the overlay --------------------------------------------------------------
	struct Vertex
	{
		float x, y, z, rhw;
		D3DCOLOR color;
	};

	bool Project( const Vector& w, Vertex& out )
	{
		const Vector c = { w.x - m_eyeOrigin.x, w.y - m_eyeOrigin.y, w.z - m_eyeOrigin.z };
		// Axes: column 0 forward, 1 left, 2 up.
		const Matrix3x4& m = m_eyeAxes;
		const float fwd = c.x * m.m[0][0] + c.y * m.m[1][0] + c.z * m.m[2][0];
		const float left = c.x * m.m[0][1] + c.y * m.m[1][1] + c.z * m.m[2][1];
		const float up = c.x * m.m[0][2] + c.y * m.m[1][2] + c.z * m.m[2][2];
		if ( fwd < 0.5f )
			return false;
		float px, py;
		if ( !Stereo().ProjectTangentToBackbuffer( -left / fwd, up / fwd, m_eye, px, py ) )
			return false;
		out = { px - 0.5f, py - 0.5f, 0.0f, 1.0f, 0 };
		return true;
	}

	void Tri( const Vector& a, const Vector& b, const Vector& c, D3DCOLOR col )
	{
		if ( m_n + 3 > kMaxVerts )
			return;
		Vertex va, vb, vc;
		if ( !Project( a, va ) || !Project( b, vb ) || !Project( c, vc ) )
			return;
		va.color = vb.color = vc.color = col;
		m_v[m_n++] = va;
		m_v[m_n++] = vb;
		m_v[m_n++] = vc;
	}

	Vector OnPlane( const Vector& o, float x, float y ) const
	{
		return { o.x + m_right.x * x + m_up.x * y, o.y + m_right.y * x + m_up.y * y,
				 o.z + m_right.z * x + m_up.z * y };
	}

	void Disc( const Vector& c, float r, D3DCOLOR col )
	{
		const int seg = 32;
		for ( int i = 0; i < seg; ++i )
		{
			const float a0 = 6.2831853f * i / seg, a1 = 6.2831853f * ( i + 1 ) / seg;
			Tri( c, OnPlane( c, cosf( a0 ) * r, sinf( a0 ) * r ),
				 OnPlane( c, cosf( a1 ) * r, sinf( a1 ) * r ), col );
		}
	}

	// One plate of the wheel. The drops round it reach a little past the disc.
	void Plate( const Vector& c, float r, D3DCOLOR plain, float seed, float glow, float colour, float light )
	{
		Blob& b = m_blob[m_blobs < kMaxBlobs ? m_blobs : kMaxBlobs - 1];
		const float e = SyrupShader::kEdge, s = r * 0.93f * e;
		unsigned int bbW = 0, bbH = 0;
		Stereo().BackbufferSize( bbW, bbH );
		if ( !bbW || !bbH || m_blobs >= kMaxBlobs )
			return;
		static const float cx[4] = { -1, 1, -1, 1 }, cy[4] = { 1, 1, -1, -1 };
		for ( int i = 0; i < 4; ++i )
		{
			Vertex v;
			const Vector w = OnPlane( c, cx[i] * s, cy[i] * s );
			if ( !Project( w, v ) )
				return;
			const float d = ( w.x - m_eyeOrigin.x ) * m_eyeAxes.m[0][0] + ( w.y - m_eyeOrigin.y ) * m_eyeAxes.m[1][0] +
							( w.z - m_eyeOrigin.z ) * m_eyeAxes.m[2][0];
			b.v[i] = { ( v.x / bbW * 2.0f - 1.0f ) * d, ( 1.0f - v.y / bbH * 2.0f ) * d, 0.0f, d, cx[i] * e, cy[i] * e };
		}
		const Vector to = { m_eyeOrigin.x - c.x, m_eyeOrigin.y - c.y, m_eyeOrigin.z - c.z };
		const float l = sqrtf( to.x * to.x + to.y * to.y + to.z * to.z ) + 1e-4f;
		b.look.view[0] = ( to.x * m_right.x + to.y * m_right.y + to.z * m_right.z ) / l;
		b.look.view[1] = ( to.x * m_up.x + to.y * m_up.y + to.z * m_up.z ) / l;
		b.look.view[2] = -( to.x * m_fwd.x + to.y * m_fwd.y + to.z * m_fwd.z ) / l;
		b.look.time = (float)( ( GetTickCount() - m_openMs ) * 0.001 ) + 20.0f;
		b.look.seed = seed;
		b.look.glow = glow;
		b.look.colour = colour;
		b.look.light = light;
		b.centre = c;
		b.radius = r;
		b.plain = plain;
		++m_blobs;
	}

	void Bar( const Vector& o, float x0, float y0, float x1, float y1, float w, D3DCOLOR col )
	{
		float dx = x1 - x0, dy = y1 - y0;
		const float l = sqrtf( dx * dx + dy * dy );
		if ( l <= 0.0f )
			return;
		const float nx = -dy / l * w * 0.5f, ny = dx / l * w * 0.5f;
		const Vector a = OnPlane( o, x0 + nx, y0 + ny ), b = OnPlane( o, x1 + nx, y1 + ny );
		const Vector c = OnPlane( o, x1 - nx, y1 - ny ), d = OnPlane( o, x0 - nx, y0 - ny );
		Tri( a, b, c, col );
		Tri( a, c, d, col );
	}

	// Seven-segment text, centred on `at`, `h` units tall.
	void Text( const Vector& at, const char* s, float h, D3DCOLOR col )
	{
		//  segments: 0 top, 1 top-right, 2 bottom-right, 3 bottom, 4 bottom-left,
		//  5 top-left, 6 middle
		static const unsigned char seg[10] = { 0x3F, 0x06, 0x5B, 0x4F, 0x66,
											   0x6D, 0x7D, 0x07, 0x7F, 0x6F };
		const float w = h * 0.5f, adv = h * 0.75f, t = h * 0.13f;
		const int n = (int)strlen( s );
		float x = -adv * n * 0.5f + ( adv - w ) * 0.5f;
		for ( int i = 0; i < n; ++i, x += adv )
		{
			const float y0 = -h * 0.5f, y1 = 0.0f, y2 = h * 0.5f;
			if ( s[i] == '/' )
			{
				Bar( at, x, y0, x + w, y2, t, col );
				continue;
			}
			if ( s[i] < '0' || s[i] > '9' )
				continue;
			const unsigned char m = seg[s[i] - '0'];
			if ( m & 0x01 ) Bar( at, x, y2, x + w, y2, t, col );
			if ( m & 0x02 ) Bar( at, x + w, y2, x + w, y1, t, col );
			if ( m & 0x04 ) Bar( at, x + w, y1, x + w, y0, t, col );
			if ( m & 0x08 ) Bar( at, x, y0, x + w, y0, t, col );
			if ( m & 0x10 ) Bar( at, x, y1, x, y0, t, col );
			if ( m & 0x20 ) Bar( at, x, y2, x, y1, t, col );
			if ( m & 0x40 ) Bar( at, x, y1, x + w, y1, t, col );
		}
	}

	// Same device handling as the comfort vignette: a state block around a
	// fixed-function, blended, depthless draw on the backbuffer.
	void Submit()
	{
		IDirect3DDevice9* device = D3D9Device();
		if ( !device )
			return;
		unsigned int bbW = 0, bbH = 0;
		Stereo().BackbufferSize( bbW, bbH );
		if ( bbW == 0 || bbH == 0 )
			return;
		IDirect3DSurface9* backBuffer = nullptr;
		if ( FAILED( device->GetBackBuffer( 0, 0, D3DBACKBUFFER_TYPE_MONO, &backBuffer ) ) ||
			 !backBuffer )
			return;
		IDirect3DSurface9* savedTarget = nullptr;
		device->GetRenderTarget( 0, &savedTarget );
		const bool needRebind = ( savedTarget != backBuffer );
		IDirect3DStateBlock9* saved = nullptr;
		if ( FAILED( device->CreateStateBlock( D3DSBT_ALL, &saved ) ) || !saved )
		{
			if ( savedTarget )
				savedTarget->Release();
			backBuffer->Release();
			++m_failed;
			return;
		}
		bool bound = !needRebind;
		if ( needRebind )
			bound = SUCCEEDED( device->SetRenderTarget( 0, backBuffer ) );
		bool drew = false;
		if ( bound )
		{
			D3DVIEWPORT9 full = { 0, 0, bbW, bbH, 0.0f, 1.0f };
			device->SetViewport( &full );
			device->SetVertexShader( nullptr );
			device->SetPixelShader( nullptr );
			device->SetFVF( D3DFVF_XYZRHW | D3DFVF_DIFFUSE );
			device->SetTexture( 0, nullptr );
			device->SetTextureStageState( 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1 );
			device->SetTextureStageState( 0, D3DTSS_COLORARG1, D3DTA_DIFFUSE );
			device->SetTextureStageState( 0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1 );
			device->SetTextureStageState( 0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE );
			device->SetTextureStageState( 1, D3DTSS_COLOROP, D3DTOP_DISABLE );
			device->SetTextureStageState( 1, D3DTSS_ALPHAOP, D3DTOP_DISABLE );
			device->SetRenderState( D3DRS_ZENABLE, D3DZB_FALSE );
			device->SetRenderState( D3DRS_ZWRITEENABLE, FALSE );
			device->SetRenderState( D3DRS_STENCILENABLE, FALSE );
			device->SetRenderState( D3DRS_ALPHATESTENABLE, FALSE );
			device->SetRenderState( D3DRS_ALPHABLENDENABLE, TRUE );
			device->SetRenderState( D3DRS_SEPARATEALPHABLENDENABLE, FALSE );
			device->SetRenderState( D3DRS_BLENDOP, D3DBLENDOP_ADD );
			device->SetRenderState( D3DRS_SRCBLEND, D3DBLEND_SRCALPHA );
			device->SetRenderState( D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA );
			device->SetRenderState( D3DRS_CULLMODE, D3DCULL_NONE );
			device->SetRenderState( D3DRS_LIGHTING, FALSE );
			device->SetRenderState( D3DRS_FOGENABLE, FALSE );
			device->SetRenderState( D3DRS_SCISSORTESTENABLE, FALSE );
			device->SetRenderState( D3DRS_COLORWRITEENABLE, 0xF );
			device->SetRenderState( D3DRS_SRGBWRITEENABLE, FALSE );
			device->SetRenderState( D3DRS_FILLMODE, D3DFILL_SOLID );
			device->SetRenderState( D3DRS_SHADEMODE, D3DSHADE_GOURAUD );
			const auto Up = [&]( D3DPRIMITIVETYPE type, UINT n, const void* v, UINT size ) {
				return SUCCEEDED( g_originalDrawPrimUP ? g_originalDrawPrimUP( device, type, n, v, size )
													   : device->DrawPrimitiveUP( type, n, v, size ) );
			};
			if ( m_syrup.Begin( device ) )
			{
				for ( int i = 0; i < m_blobs; ++i )
				{
					SyrupShader::Set( device, m_blob[i].look );
					drew = Up( D3DPT_TRIANGLESTRIP, 2, m_blob[i].v, sizeof( SyrupVertex ) );
				}
				device->SetVertexShader( nullptr );
				device->SetPixelShader( nullptr );
				device->SetFVF( D3DFVF_XYZRHW | D3DFVF_DIFFUSE );
				device->SetRenderState( D3DRS_SRCBLEND, D3DBLEND_SRCALPHA );
			}
			else
				for ( int i = 0; i < m_blobs; ++i )
					Disc( m_blob[i].centre, m_blob[i].radius, m_blob[i].plain );
			if ( m_n )
				drew = Up( D3DPT_TRIANGLELIST, (UINT)( m_n / 3 ), m_v, sizeof( Vertex ) );
		}
		saved->Apply();
		if ( savedTarget )
		{
			if ( needRebind && bound )
			{
				device->SetRenderTarget( 0, savedTarget );
				saved->Apply();
			}
			savedTarget->Release();
		}
		saved->Release();
		backBuffer->Release();
		if ( drew )
			++m_draws;
		else
			++m_failed;
	}

	enum { kMaxVerts = 4096, kMaxBlobs = 4 };
	struct Blob
	{
		SyrupVertex v[4];
		SyrupLook look;
		Vector centre;
		float radius;
		D3DCOLOR plain;
	};
	Blob m_blob[kMaxBlobs];
	int m_blobs = 0;
	SyrupShader m_syrup;
	DWORD m_openMs = 0;

	bool m_enabled = true;
	bool m_open = false;
	int m_hover = -1;
	Vector m_centre = { 0.0f, 0.0f, 0.0f };
	Vector m_fwd = { 1.0f, 0.0f, 0.0f };
	Vector m_right = { 0.0f, -1.0f, 0.0f };
	Vector m_up = { 0.0f, 0.0f, 1.0f };
	Vector m_headWorld = { 0.0f, 0.0f, 0.0f };
	Matrix3x4 m_head = {};
	Vector m_eyeOrigin = { 0.0f, 0.0f, 0.0f };
	Matrix3x4 m_eyeAxes = {};
	int m_eye = 0;
	bool m_ok = true;
	WheelItem m_items[kItems];
	WheelGunPose m_pose[kItems];
	bool m_snapTried[kItems] = {};
	Vertex m_v[kMaxVerts];
	int m_n = 0;
	unsigned int m_opens = 0;
	unsigned int m_switches = 0;
	unsigned int m_draws = 0;
	unsigned int m_failed = 0;
};

// What the player carries, from the netprops. Weapons are told apart by
// network class rather than model: the flare gun and the melee weapon borrow
// the magnum's viewmodel and its bucket.
class WheelInventory
{
public:
	static const char* UseCommand( int item )
	{
		static const char* c[WeaponWheel::kItems] = { "use weapon_magnum\n",
													   "use weapon_assault_rifle\n",
													   "use weapon_scattergun\n" };
		return ( item >= 0 && item < WeaponWheel::kItems ) ? c[item] : "";
	}

	void Init( const NetProps& np )
	{
		m_myWeapons = Prop( np, "m_hMyWeapons" );
		m_ammo = Prop( np, "m_iAmmo" );
		m_active = Prop( np, "m_hActiveWeapon" );
		m_health = Prop( np, "m_iHealth" );
		m_flashPower = np.FindAnywhere( "m_fFlashlightPower", &m_flashClass, &m_flashType );
		Log( "hud: player m_iHealth %d, m_fFlashlightPower %d type %d (%s)", m_health, m_flashPower,
			 m_flashType, m_flashClass ? m_flashClass : "not found" );
		const char* c1 = nullptr;
		const char* c2 = nullptr;
		const char* c3 = nullptr;
		m_breath = np.FindAnywhere( "m_breathTimer", &c1, &m_breathType );
		m_poison = np.FindAnywhere( "m_poisonTimer", &c2, &m_poisonType );
		m_poisoned = np.FindAnywhere( "m_bPoisoned", &c3, &m_poisonedType );
		Log( "hud: m_breathTimer %d type %d (%s), m_poisonTimer %d type %d (%s), m_bPoisoned %d "
			 "type %d (%s)",
			 m_breath, m_breathType, c1 ? c1 : "not found", m_poison, m_poisonType,
			 c2 ? c2 : "not found", m_poisoned, m_poisonedType, c3 ? c3 : "not found" );
		Log( "weapon wheel: player m_hMyWeapons %d, m_iAmmo %d, m_hActiveWeapon %d%s", m_myWeapons,
			 m_ammo, m_active,
			 ( m_myWeapons < 0 || m_ammo < 0 ) ? " -- MISSING, the wheel will show nothing" : "" );
	}

	bool Ready() const { return m_myWeapons >= 0; }

	void Read( const NetProps& np, const ClientEntityList& ents, ModelInfo* models, void* player,
			   WheelItem* items )
	{
		for ( int i = 0; i < WeaponWheel::kItems; ++i )
			items[i] = WheelItem();
		m_grenades = -1;
		m_hud = HudReading();
		if ( !player || m_myWeapons < 0 )
			return;
		{
			int hp = 0;
			if ( m_health >= 0 && ReadI32( player, m_health, hp ) && hp > -1000 && hp < 10000 )
				m_hud.health = hp;
			float f;
			if ( ReadNumber( player, m_flashPower, m_flashType, f ) && f >= 0.0f && f <= 1000.0f )
				m_hud.flashlight = f;
			if ( ReadNumber( player, m_breath, m_breathType, f ) )
				m_hud.breath = f;
			if ( ReadNumber( player, m_poison, m_poisonType, f ) )
				m_hud.poison = f;
			if ( m_poisoned >= 0 )
			{
				unsigned int raw = 0;
				if ( ReadU32( player, m_poisoned, raw ) )
					m_hud.poisoned = ( raw & 0xFF ) ? 1 : 0;
			}
		}
		// The grenade "weapon" may go when the last one is thrown, so its ammo
		// slot is remembered once seen and read directly.
		{
			int v = 0;
			if ( m_grenadeType >= 0 && m_ammo >= 0 &&
				 ReadI32( player, m_ammo + m_grenadeType * 4, v ) && v >= 0 && v < 100 )
				m_grenades = v;
		}
		unsigned int activeHandle = 0xFFFFFFFF;
		if ( m_active >= 0 )
			ReadU32( player, m_active, activeHandle );
		for ( int w = 0; w < kMaxWeapons; ++w )
		{
			unsigned int h = 0xFFFFFFFF;
			if ( !ReadU32( player, m_myWeapons + w * 4, h ) || h == 0xFFFFFFFF || h == 0 )
				continue;
			void* weapon = ents.GetClientEntityFromHandle( h );
			if ( !weapon )
				continue;
			const char* cls = np.ClassNameOf( weapon );
			const int item = ItemForClass( cls );
			if ( item == kGrenadeItem )
			{
				// The grenades: no wheel slot, just the count, for the belt.
				const ClassOffsets* go = Offsets( np, cls );
				int type = -1, v = 0;
				if ( go && go->ammoType >= 0 && m_ammo >= 0 &&
					 ReadI32( weapon, go->ammoType, type ) && type >= 0 && type < kMaxAmmo &&
					 ReadI32( player, m_ammo + type * 4, v ) && v >= 0 && v < 100 )
				{
					m_grenades = v;
					if ( m_grenadeType != type )
						Log( "grenades: %s uses ammo slot %d -- %d carried", cls, type, v );
					m_grenadeType = type;
				}
				continue;
			}
			if ( item < 0 )
			{
				// Not a wheel gun, but it may be the one in hand.
				if ( h == activeHandle )
				{
					const ClassOffsets* ao = Offsets( np, cls );
					if ( ao )
						ReadActive( ao, weapon, player );
				}
				continue;
			}
			const ClassOffsets* o = Offsets( np, cls );
			if ( h == activeHandle && o )
				ReadActive( o, weapon, player );
			WheelItem& it = items[item];
			it.owned = true;
			it.active = ( h == activeHandle );
			int v = 0;
			if ( o && o->clip >= 0 && ReadI32( weapon, o->clip, v ) && v >= 0 && v < 1000 )
				it.clip = v;
			int type = -1;
			if ( o && o->ammoType >= 0 && m_ammo >= 0 && ReadI32( weapon, o->ammoType, type ) &&
				 type >= 0 && type < kMaxAmmo && ReadI32( player, m_ammo + type * 4, v ) && v >= 0 &&
				 v < 10000 )
				it.reserve = v;
			int vmIndex = 0;
			if ( o && o->vmIndex >= 0 && models && ReadI32( weapon, o->vmIndex, vmIndex ) )
				it.model = models->ModelForIndex( vmIndex );
		}
		if ( !m_loggedRead )
		{
			m_loggedRead = true;
			Log( "weapon wheel: first read -- magnum %s %d/%d, rifle %s %d/%d, scattergun %s %d/%d",
				 items[0].owned ? "owned" : "no", items[0].clip, items[0].reserve,
				 items[1].owned ? "owned" : "no", items[1].clip, items[1].reserve,
				 items[2].owned ? "owned" : "no", items[2].clip, items[2].reserve );
		}
	}

private:
	enum { kMaxWeapons = 48, kMaxAmmo = 32, kMaxClasses = 24, kGrenadeItem = 100 };
	int m_grenades = -1;
	int m_grenadeType = -1;
	// An int or a float prop, as a float.
	static bool ReadNumber( void* ent, int off, int type, float& out )
	{
		if ( off < 0 || ( type != 0 && type != 1 ) )
			return false;
		unsigned int raw = 0;
		if ( !ReadU32( ent, off, raw ) )
			return false;
		if ( type == 0 )
			out = (float)(int)raw;
		else
			memcpy( &out, &raw, 4 );
		return out == out;   // not NaN
	}

	int m_health = -1, m_flashPower = -1, m_flashType = -1;
	int m_breath = -1, m_breathType = -1, m_poison = -1, m_poisonType = -1;
	int m_poisoned = -1, m_poisonedType = -1;
	const char* m_flashClass = nullptr;
	HudReading m_hud;


public:
	// Grenades carried, or -1 before the first read.
	int Grenades() const { return m_grenades; }
	// What the HUD shows, from the last read. Grenades are filled in here too.
	HudReading Hud() const
	{
		HudReading r = m_hud;
		r.grenades = m_grenades;
		return r;
	}

private:

	struct ClassOffsets
	{
		const char* name;
		int clip, ammoType, vmIndex, ammoType2, clip2;
	};

	static int ItemForClass( const char* cls )
	{
		if ( !cls )
			return -1;
		char low[64];
		strncpy_s( low, cls, _TRUNCATE );
		_strlwr_s( low );
		if ( strstr( low, "magnum" ) )
			return 0;
		if ( strstr( low, "assault" ) )
			return 1;
		if ( strstr( low, "scatter" ) )
			return 2;
		if ( strstr( low, "weapongrenade" ) )
			return kGrenadeItem;
		return -1;
	}

	static int Prop( const NetProps& np, const char* name )
	{
		const int o = np.Find( "CBasePlayer", name );
		return o >= 0 ? o : np.FindAnywhere( name, nullptr );
	}

	void ReadActive( const ClassOffsets* o, void* weapon, void* player )
	{
		m_hud.haveWeapon = true;
		int v = 0, type = -1;
		if ( o->clip >= 0 && ReadI32( weapon, o->clip, v ) && v >= 0 && v < 1000 )
			m_hud.clip = v;
		if ( o->ammoType >= 0 && m_ammo >= 0 && ReadI32( weapon, o->ammoType, type ) && type >= 0 &&
			 type < kMaxAmmo && ReadI32( player, m_ammo + type * 4, v ) && v >= 0 && v < 10000 )
			m_hud.reserve = v;
		type = -1;
		if ( o->ammoType2 >= 0 && m_ammo >= 0 && ReadI32( weapon, o->ammoType2, type ) &&
			 type >= 0 && type < kMaxAmmo && ReadI32( player, m_ammo + type * 4, v ) && v >= 0 &&
			 v < 10000 )
		{
			m_hud.alt = v;
			if ( o->clip2 >= 0 && ReadI32( weapon, o->clip2, v ) && v > 0 && v < 1000 )
				m_hud.alt += v;
		}
	}

	const ClassOffsets* Offsets( const NetProps& np, const char* cls )
	{
		for ( int i = 0; i < m_numClasses; ++i )
			if ( m_classes[i].name == cls )
				return &m_classes[i];
		if ( m_numClasses >= kMaxClasses )
			return nullptr;
		ClassOffsets& o = m_classes[m_numClasses++];
		o.name = cls;
		o.clip = np.Find( cls, "m_iClip1" );
		o.ammoType = np.Find( cls, "m_iPrimaryAmmoType" );
		o.vmIndex = np.Find( cls, "m_iViewModelIndex" );
		o.ammoType2 = np.Find( cls, "m_iSecondaryAmmoType" );
		o.clip2 = np.Find( cls, "m_iClip2" );
		Log( "weapon wheel: %s -- m_iClip1 %d, m_iPrimaryAmmoType %d, m_iViewModelIndex %d", cls,
			 o.clip, o.ammoType, o.vmIndex );
		return &o;
	}

	static bool ReadU32( void* base, int off, unsigned int& out )
	{
		__try
		{
			out = *reinterpret_cast<const unsigned int*>( reinterpret_cast<unsigned char*>( base ) + off );
			return true;
		}
		__except ( EXCEPTION_EXECUTE_HANDLER )
		{
			return false;
		}
	}
	static bool ReadI32( void* base, int off, int& out )
	{
		unsigned int u = 0;
		if ( !ReadU32( base, off, u ) )
			return false;
		out = (int)u;
		return true;
	}

	int m_myWeapons = -1;
	int m_ammo = -1;
	int m_active = -1;
	ClassOffsets m_classes[kMaxClasses];
	int m_numClasses = 0;
	bool m_loggedRead = false;
};

} // namespace sinvr
