// A working red dot in the scattergun's ring sight.
//
// ---- WHAT ---------------------------------------------------------------------
//
// The scattergun has a hooded ring front sight (models/weapons/v_scattergun,
// on bone "ValveBiped.scattergun"), but nothing in it: on a flat screen the
// game's 2D crosshair did the aiming. In VR you look down the gun, so the
// sight should work -- requested 2026-12-21 with a mock-up: a small red dot
// floating in the ring, just above the post.
//
// ---- HOW --------------------------------------------------------------------
//
// A real red dot is a point at infinity seen through a window. Here:
//
//   * the dot sits on the SHOT's ray, far out (or where the laser dot's trace
//     hit, when that runs) -- so it shows where the pellets go, and, being far
//     away, it barely moves when the eye shifts: no parallax, like the real
//     thing;
//   * each eye sees it only if its line of sight to that point passes through
//     the ring's opening, measured on the ring's own plane, from the gun's
//     bones as the game drew them this eye. Look down the sight and it appears
//     in the ring; look past the gun and there is nothing.
//
// Usually only the eye behind the sight sees it, which is how a red dot
// behaves with both eyes open.
//
// Ring geometry measured 2026-12-21 from v_scattergun.mdl's vertices, in the
// bone's frame (x up, y forward along the barrel, z across): the hoop spans
// y -3.55..-3.14, its opening is z +-0.44 wide and runs from the rib at x 1.57
// to the top of the hoop at x 2.56. The window is the circle centred x 2.12,
// radius 0.42.
#pragma once

#include <windows.h>
#include <d3d9.h>
#include <math.h>
#include "stereo.h"
#include "d3d9_present_hook.h"
#include "draw_probe.h"
#include "body_model.h"
#include "../../common/log.h"

namespace sinvr {

struct RedDotSettings
{
	bool enabled = true;     // red_dot
	float size = 0.25f;      // red_dot_size: degrees (radius)
	float brightness = 1.0f; // red_dot_brightness: 0.2 .. 1
};

class RedDot
{
public:
	void SetSettings( const RedDotSettings& s ) { m_settings = s; }
	const RedDotSettings& Settings() const { return m_settings; }

	// Once per frame: where the shot goes.
	void SetAim( const Vector& point ) { m_aim = point; m_haveAim = true; }
	void ClearAim() { m_haveAim = false; }

	// Which bone carries the sight, when a gun model is loaded. -1 = no sight.
	void SetSightBone( int bone ) { m_bone = bone; }

	void Draw( int eye )
	{
		BodyProof& b = Body();
		const unsigned int reads = b.gunReads;
		const bool fresh = reads != m_lastReads[eye & 1];
		m_lastReads[eye & 1] = reads;
		if ( !m_settings.enabled || !m_haveAim || m_bone < 0 || m_bone >= b.gunBoneCount || !fresh )
			return;
		const CViewSetup* vs = Stereo().OwnsViewSetup() ? Stereo().ViewSetup() : nullptr;
		if ( !vs )
			return;
		const Vector E = vs->origin;

		// The ring's window in the world, from this eye's bones.
		const Matrix3x4& m = b.gunBones[m_bone];
		const float local[3] = { 2.12f, -3.35f, 0.0f };
		float C[3], n[3];
		for ( int r = 0; r < 3; ++r )
		{
			C[r] = m.m[r][0] * local[0] + m.m[r][1] * local[1] + m.m[r][2] * local[2] + m.m[r][3];
			n[r] = m.m[r][1];
		}
		float scale = sqrtf( n[0] * n[0] + n[1] * n[1] + n[2] * n[2] );
		if ( scale < 1e-4f )
			return;
		// The gun is DRAWN scaled about a pivot (grip_pose.h `scale`), after
		// these bones were read -- so the ring moves with it.
		{
			float piv[3], s;
			if ( GunScalePivot( b, b.gunBones, kBodyMaxBones, piv, s ) )
			{
				for ( int r = 0; r < 3; ++r )
					C[r] = piv[r] + s * ( C[r] - piv[r] );
				scale *= s;
			}
		}
		++m_tests;
		for ( int r = 0; r < 3; ++r )
			n[r] /= scale;
		const float radius = 0.42f * scale;

		// This eye's line to the aim point, met with the ring's plane.
		const float d[3] = { m_aim.x - E.x, m_aim.y - E.y, m_aim.z - E.z };
		const float dn = d[0] * n[0] + d[1] * n[1] + d[2] * n[2];
		if ( fabsf( dn ) < 1e-4f )
			return;
		const float t = ( ( C[0] - E.x ) * n[0] + ( C[1] - E.y ) * n[1] + ( C[2] - E.z ) * n[2] ) / dn;
		if ( t <= 0.0f || t >= 1.0f )
		{
			++m_behind;
			return;   // the ring is not between the eye and the target
		}
		const float e[3] = { E.x, E.y, E.z };
		float off2 = 0.0f;
		for ( int r = 0; r < 3; ++r )
		{
			const float x = e[r] + d[r] * t - C[r];
			off2 += x * x;
		}
		const float off = sqrtf( off2 );
		if ( off / radius < m_closest )
			m_closest = off / radius;
		if ( off > radius )
			return;
		// Fade over the last fifth, so the dot slides behind the hood rather than
		// blinking out.
		float vis = ( radius - off ) / ( 0.2f * radius );
		vis = vis > 1.0f ? 1.0f : vis;

		// Screen position and size, from the tangents off this eye's axes.
		Matrix3x4 ax;
		BodyAngleMatrix( vs->angles, Vector{ 0.0f, 0.0f, 0.0f }, ax );
		const float fwd = d[0] * ax.m[0][0] + d[1] * ax.m[1][0] + d[2] * ax.m[2][0];
		const float left = d[0] * ax.m[0][1] + d[1] * ax.m[1][1] + d[2] * ax.m[2][1];
		const float up = d[0] * ax.m[0][2] + d[1] * ax.m[1][2] + d[2] * ax.m[2][2];
		if ( fwd < 1.0f )
			return;
		const float tx = -left / fwd, ty = up / fwd;
		const float rad = tanf( m_settings.size * 0.01745329252f );
		float cx, cy, ex, ey;
		if ( !Stereo().ProjectTangentToBackbuffer( tx, ty, eye, cx, cy ) ||
			 !Stereo().ProjectTangentToBackbuffer( tx + rad, ty, eye, ex, ey ) )
			return;
		const float pr = fabsf( ex - cx );
		if ( pr < 0.5f )
			return;

		const float br = m_settings.brightness < 0.2f ? 0.2f : ( m_settings.brightness > 1.0f ? 1.0f : m_settings.brightness );
		const DWORD core = Argb( vis, 255.0f * br, 40.0f * br, 30.0f * br );
		const DWORD glow = Argb( vis * 0.35f, 255.0f * br, 20.0f * br, 10.0f * br );
		m_n = 0;
		Disc( cx, cy, pr * 2.2f, glow, Argb( 0.0f, 255.0f, 0.0f, 0.0f ) );   // soft bloom
		Disc( cx, cy, pr, core, core );
		Submit();
		++m_draws;
	}

	void LogState() const
	{
		Log( "red dot: %s, %.2f deg, brightness %.2f | sight bone %d | %u eye test(s), %u with "
			 "the ring not between eye and target, closest line of sight %.1f ring radii from "
			 "the centre | %u eye draw(s)",
			 m_settings.enabled ? "ON" : "off (red_dot = 0)", m_settings.size,
			 m_settings.brightness, m_bone, m_tests, m_behind, m_closest, m_draws );
	}

private:
	struct Vertex
	{
		float x, y, z, rhw;
		D3DCOLOR color;
	};
	enum { kSeg = 24, kMax = kSeg * 3 * 2 };

	static DWORD Argb( float a, float r, float g, float b )
	{
		auto c = []( float v ) -> DWORD { return (DWORD)( v < 0 ? 0 : ( v > 255 ? 255 : v ) ); };
		return ( c( a * 255.0f ) << 24 ) | ( c( r ) << 16 ) | ( c( g ) << 8 ) | c( b );
	}

	void Disc( float cx, float cy, float r, DWORD inner, DWORD outer )
	{
		for ( int i = 0; i < kSeg && m_n + 3 <= kMax; ++i )
		{
			const float a0 = 6.2831853f * i / kSeg, a1 = 6.2831853f * ( i + 1 ) / kSeg;
			m_v[m_n++] = { cx - 0.5f, cy - 0.5f, 0.0f, 1.0f, inner };
			m_v[m_n++] = { cx + cosf( a0 ) * r - 0.5f, cy + sinf( a0 ) * r - 0.5f, 0.0f, 1.0f, outer };
			m_v[m_n++] = { cx + cosf( a1 ) * r - 0.5f, cy + sinf( a1 ) * r - 0.5f, 0.0f, 1.0f, outer };
		}
	}

	void Submit()
	{
		IDirect3DDevice9* device = D3D9Device();
		if ( !device || m_n == 0 )
			return;
		unsigned int bbW = 0, bbH = 0;
		Stereo().BackbufferSize( bbW, bbH );
		IDirect3DSurface9* backBuffer = nullptr;
		if ( FAILED( device->GetBackBuffer( 0, 0, D3DBACKBUFFER_TYPE_MONO, &backBuffer ) ) || !backBuffer )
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
			return;
		}
		bool bound = !needRebind;
		if ( needRebind )
			bound = SUCCEEDED( device->SetRenderTarget( 0, backBuffer ) );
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
			const UINT tris = (UINT)( m_n / 3 );
			if ( g_originalDrawPrimUP )
				g_originalDrawPrimUP( device, D3DPT_TRIANGLELIST, tris, m_v, sizeof( Vertex ) );
			else
				device->DrawPrimitiveUP( D3DPT_TRIANGLELIST, tris, m_v, sizeof( Vertex ) );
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
	}

	RedDotSettings m_settings;
	Vector m_aim = { 0.0f, 0.0f, 0.0f };
	bool m_haveAim = false;
	int m_bone = -1;
	unsigned int m_lastReads[2] = { 0, 0 };
	unsigned int m_draws = 0;
	unsigned int m_tests = 0;
	unsigned int m_behind = 0;
	float m_closest = 1e9f;
	Vertex m_v[kMax];
	int m_n = 0;
};

} // namespace sinvr
