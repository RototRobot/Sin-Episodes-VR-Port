// A working scope on the assault rifle.
//
// ---- WHAT ---------------------------------------------------------------------
//
// The rifle's scope has a lens, but on a flat screen it was only ever a
// painted purple disc: zooming narrowed the whole camera instead. Reported
// 2026-12-21 -- in VR you look into the scope, so the scope should show a
// magnified view, like a real one.
//
// ---- HOW ----------------------------------------------------------------------
//
// The stereo renderer runs a third, narrow pass from the front of the scope
// along the shot's line (StereoRenderer::RequestScope), before the two eyes,
// and keeps it in a square texture. Each eye then draws that texture on the
// eyepiece, with a reticle over it.
//
// The pass is only requested while an eye is behind the eyepiece and close to
// it, so a rifle at the hip costs nothing. Its field of view is set from how
// big the lens looks from the eye right now, divided by the magnification, so
// "4x" really is four times bigger than the world around the scope.
//
// Lens geometry measured 2026-12-21 from v_assault_rifle.mdl, in bone "gun"'s
// frame (x across, -y forward along the barrel, z up): the eyepiece is the
// ring of rear-facing vertices at y 4.85, x -0.89..0.82, z 4.22..5.90 --
// centre (-0.03, 4.85, 5.06), radius 0.84. The objective is at y ~0.6.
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

struct ScopeSettings
{
	bool enabled = true;          // scope
	float magnification = 4.0f;   // scope_magnification
};

class ScopeSight
{
public:
	void SetSettings( const ScopeSettings& s ) { m_settings = s; }
	const ScopeSettings& Settings() const { return m_settings; }
	void SetSightBone( int bone ) { m_bone = bone; }
	// Once per frame: the shot's direction, so the reticle shows where it goes.
	void SetShotForward( const Vector& f ) { m_shot = f; m_haveShot = true; }

	void Draw( int eye )
	{
		BodyProof& b = Body();
		const unsigned int reads = b.gunReads;
		const bool fresh = reads != m_lastReads[eye & 1];
		m_lastReads[eye & 1] = reads;
		if ( !m_settings.enabled || m_bone < 0 || m_bone >= b.gunBoneCount || !fresh )
			return;
		const CViewSetup* vs = Stereo().OwnsViewSetup() ? Stereo().ViewSetup() : nullptr;
		if ( !vs )
			return;

		// The lens, from this eye's gun bones, scaled the way the gun is drawn.
		const Matrix3x4& m = b.gunBones[m_bone];
		float C[3], O[3], F[3], U[3];
		const float lens[3] = { -0.03f, 4.85f, 5.06f };
		const float obj[3] = { -0.03f, 0.0f, 5.06f };
		for ( int r = 0; r < 3; ++r )
		{
			C[r] = m.m[r][0] * lens[0] + m.m[r][1] * lens[1] + m.m[r][2] * lens[2] + m.m[r][3];
			O[r] = m.m[r][0] * obj[0] + m.m[r][1] * obj[1] + m.m[r][2] * obj[2] + m.m[r][3];
			F[r] = -m.m[r][1];
			U[r] = m.m[r][2];
		}
		float scale = Len( F );
		if ( scale < 1e-4f || !Norm( F ) )
			return;
		float piv[3], s;
		if ( GunScalePivot( b, b.gunBones, kBodyMaxBones, piv, s ) )
		{
			for ( int r = 0; r < 3; ++r )
			{
				C[r] = piv[r] + s * ( C[r] - piv[r] );
				O[r] = piv[r] + s * ( O[r] - piv[r] );
			}
			scale *= s;
		}
		const float R = 0.84f * scale;

		// The view axis: the shot's line where we have it, so the reticle's
		// centre is where the round goes; the gun's own up for the roll.
		if ( m_haveShot )
		{
			float f[3] = { m_shot.x, m_shot.y, m_shot.z };
			if ( Norm( f ) && Dot( f, F ) > 0.95f )
				for ( int r = 0; r < 3; ++r )
					F[r] = f[r];
		}
		const float fu = Dot( U, F );
		for ( int r = 0; r < 3; ++r )
			U[r] -= F[r] * fu;
		if ( !Norm( U ) )
			return;
		float Rt[3];   // right = forward x up
		Rt[0] = F[1] * U[2] - F[2] * U[1];
		Rt[1] = F[2] * U[0] - F[0] * U[2];
		Rt[2] = F[0] * U[1] - F[1] * U[0];

		// Is this eye behind the eyepiece, close, and roughly on its axis?
		const float e[3] = { vs->origin.x, vs->origin.y, vs->origin.z };
		float v[3] = { e[0] - C[0], e[1] - C[1], e[2] - C[2] };
		const float behind = -Dot( v, F );
		const float side = sqrtf( fabsf( Dot( v, v ) - behind * behind ) );
		const bool looking = behind > 0.3f && behind < 24.0f && side < R * 6.0f;
		if ( !looking )
			return;
		++m_looks;

		// The next frame's scope pass: as wide as the lens looks from here,
		// over the magnification.
		if ( eye == 0 )
		{
			const float dist = sqrtf( Dot( v, v ) );
			const float mag = m_settings.magnification > 1.0f ? m_settings.magnification : 1.0f;
			const float tanHalf = ( R / ( dist > 0.5f ? dist : 0.5f ) ) / mag;
			Stereo().RequestScope( Vector{ O[0], O[1], O[2] }, BasisAngles( F, U ), tanHalf );
		}

		IDirect3DTexture9* tex = Stereo().ScopeTexture();
		const bool haveView = tex && Stereo().ScopeRenders() != 0 &&
							  Stereo().ScopeRenders() - m_seenRenders <= 3;
		if ( eye == 1 )
			m_seenRenders = Stereo().ScopeRenders();

		// Eye axes for projecting.
		BodyAngleMatrix( vs->angles, Vector{ 0.0f, 0.0f, 0.0f }, m_axes );
		m_eyeOrigin = vs->origin;
		m_eye = eye;

		// The picture, on the lens: a fan of textured triangles.
		m_n = 0;
		const int kSeg = 40;
		TVertex centre;
		const float cpt[3] = { C[0], C[1], C[2] };
		if ( !ProjectT( cpt, 0.5f, 0.5f, 0xFFFFFFFF, centre ) )
			return;
		for ( int i = 0; i < kSeg; ++i )
		{
			const float a0 = 6.2831853f * i / kSeg, a1 = 6.2831853f * ( i + 1 ) / kSeg;
			TVertex p0, p1;
			float w0[3], w1[3];
			for ( int r = 0; r < 3; ++r )
			{
				w0[r] = C[r] + ( Rt[r] * cosf( a0 ) + U[r] * sinf( a0 ) ) * R;
				w1[r] = C[r] + ( Rt[r] * cosf( a1 ) + U[r] * sinf( a1 ) ) * R;
			}
			if ( !ProjectT( w0, 0.5f + 0.5f * cosf( a0 ), 0.5f - 0.5f * sinf( a0 ), 0xFFFFFFFF, p0 ) ||
				 !ProjectT( w1, 0.5f + 0.5f * cosf( a1 ), 0.5f - 0.5f * sinf( a1 ), 0xFFFFFFFF, p1 ) )
				return;
			m_t[m_n++] = centre;
			m_t[m_n++] = p0;
			m_t[m_n++] = p1;
		}
		const int texTris = m_n / 3;

		// The reticle and the rim, untextured, in the lens plane. Off-axis the
		// dark rim closes in, as an eyepiece's exit pupil does -- the cue to
		// line your eye up.
		m_c = 0;
		const float off = side / ( R * 6.0f );   // 0 on axis .. 1 at the edge of "looking"
		const float rimIn = 0.80f - 0.55f * off;
		Ring( C, Rt, U, R * ( rimIn > 0.1f ? rimIn : 0.1f ), R, 0x00000000, 0xFF000000 );
		const float lw = R * 0.012f;
		Bar( C, Rt, U, -R, -R * 0.08f, -lw, lw, 0xE0000000 );
		Bar( C, Rt, U, R * 0.08f, R, -lw, lw, 0xE0000000 );
		Bar( C, Rt, U, -lw, lw, -R, -R * 0.08f, 0xE0000000 );
		Bar( C, Rt, U, -lw, lw, R * 0.08f, R, 0xE0000000 );
		// Thicker posts at the edges, and a small red centre.
		Bar( C, Rt, U, -R, -R * 0.55f, -lw * 3, lw * 3, 0xF0000000 );
		Bar( C, Rt, U, R * 0.55f, R, -lw * 3, lw * 3, 0xF0000000 );
		Bar( C, Rt, U, -lw * 3, lw * 3, -R, -R * 0.55f, 0xF0000000 );
		Disc( C, Rt, U, R * 0.018f, 0xFFFF2010 );

		Submit( haveView ? tex : nullptr, texTris );
		++m_draws;
	}

	void LogState() const
	{
		Log( "scope: %s, %.1fx | sight bone %d | looked through in %u eye pass(es), drawn %u",
			 m_settings.enabled ? "ON" : "off (scope = 0)", m_settings.magnification, m_bone,
			 m_looks, m_draws );
		Stereo().LogScope();
	}

private:
	struct TVertex
	{
		float x, y, z, rhw;
		D3DCOLOR color;
		float u, v;
	};
	struct CVertex
	{
		float x, y, z, rhw;
		D3DCOLOR color;
	};
	enum { kMaxT = 40 * 3, kMaxC = 600 };

	static float Dot( const float* a, const float* b ) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
	static float Len( const float* a ) { return sqrtf( Dot( a, a ) ); }
	static bool Norm( float* a )
	{
		const float l = Len( a );
		if ( l < 1e-6f )
			return false;
		a[0] /= l; a[1] /= l; a[2] /= l;
		return true;
	}

	// Source angles for a forward and an up vector (MatrixAngles).
	static QAngle BasisAngles( const float* f, const float* u )
	{
		const float d = 57.2957795f;
		const float xy = sqrtf( f[0] * f[0] + f[1] * f[1] );
		QAngle a;
		if ( xy > 0.001f )
		{
			a.y = atan2f( f[1], f[0] ) * d;
			a.x = atan2f( -f[2], xy ) * d;
			// left = up x forward; roll from left.z and up.z.
			const float l2 = u[0] * f[1] - u[1] * f[0];
			const float l[3] = { u[1] * f[2] - u[2] * f[1], u[2] * f[0] - u[0] * f[2], l2 };
			a.z = atan2f( l[2], u[2] ) * d;
		}
		else
		{
			a.y = atan2f( -u[0], u[1] ) * d;   // degenerate, straight up or down
			a.x = atan2f( -f[2], xy ) * d;
			a.z = 0.0f;
		}
		return a;
	}

	bool Project( const float* w, float& px, float& py ) const
	{
		const float c[3] = { w[0] - m_eyeOrigin.x, w[1] - m_eyeOrigin.y, w[2] - m_eyeOrigin.z };
		const Matrix3x4& m = m_axes;
		const float fwd = c[0] * m.m[0][0] + c[1] * m.m[1][0] + c[2] * m.m[2][0];
		const float left = c[0] * m.m[0][1] + c[1] * m.m[1][1] + c[2] * m.m[2][1];
		const float up = c[0] * m.m[0][2] + c[1] * m.m[1][2] + c[2] * m.m[2][2];
		if ( fwd < 0.2f )
			return false;
		if ( !Stereo().ProjectTangentToBackbuffer( -left / fwd, up / fwd, m_eye, px, py ) )
			return false;
		px -= 0.5f;
		py -= 0.5f;
		return true;
	}
	bool ProjectT( const float* w, float u, float v, D3DCOLOR col, TVertex& out ) const
	{
		float x, y;
		if ( !Project( w, x, y ) )
			return false;
		out = { x, y, 0.0f, 1.0f, col, u, v };
		return true;
	}
	void Tri( const float* a, const float* b, const float* c, D3DCOLOR ca, D3DCOLOR cb, D3DCOLOR cc )
	{
		if ( m_c + 3 > kMaxC )
			return;
		float ax, ay, bx, by, cx, cy;
		if ( !Project( a, ax, ay ) || !Project( b, bx, by ) || !Project( c, cx, cy ) )
			return;
		m_cv[m_c++] = { ax, ay, 0.0f, 1.0f, ca };
		m_cv[m_c++] = { bx, by, 0.0f, 1.0f, cb };
		m_cv[m_c++] = { cx, cy, 0.0f, 1.0f, cc };
	}
	static void At( const float* C, const float* Rt, const float* U, float x, float y, float* out )
	{
		for ( int r = 0; r < 3; ++r )
			out[r] = C[r] + Rt[r] * x + U[r] * y;
	}
	void Bar( const float* C, const float* Rt, const float* U, float x0, float x1, float y0, float y1,
			  D3DCOLOR col )
	{
		float a[3], b[3], c[3], d[3];
		At( C, Rt, U, x0, y0, a );
		At( C, Rt, U, x1, y0, b );
		At( C, Rt, U, x1, y1, c );
		At( C, Rt, U, x0, y1, d );
		Tri( a, b, c, col, col, col );
		Tri( a, c, d, col, col, col );
	}
	void Disc( const float* C, const float* Rt, const float* U, float r, D3DCOLOR col )
	{
		const int n = 12;
		for ( int i = 0; i < n; ++i )
		{
			float p0[3], p1[3];
			const float a0 = 6.2831853f * i / n, a1 = 6.2831853f * ( i + 1 ) / n;
			At( C, Rt, U, cosf( a0 ) * r, sinf( a0 ) * r, p0 );
			At( C, Rt, U, cosf( a1 ) * r, sinf( a1 ) * r, p1 );
			Tri( C, p0, p1, col, col, col );
		}
	}
	// A ring from r0 (colour c0) to r1 (colour c1) -- the soft dark rim.
	void Ring( const float* C, const float* Rt, const float* U, float r0, float r1, D3DCOLOR c0,
			   D3DCOLOR c1 )
	{
		const int n = 40;
		for ( int i = 0; i < n; ++i )
		{
			const float a0 = 6.2831853f * i / n, a1 = 6.2831853f * ( i + 1 ) / n;
			float i0[3], i1[3], o0[3], o1[3];
			At( C, Rt, U, cosf( a0 ) * r0, sinf( a0 ) * r0, i0 );
			At( C, Rt, U, cosf( a1 ) * r0, sinf( a1 ) * r0, i1 );
			At( C, Rt, U, cosf( a0 ) * r1, sinf( a0 ) * r1, o0 );
			At( C, Rt, U, cosf( a1 ) * r1, sinf( a1 ) * r1, o1 );
			Tri( i0, o0, i1, c0, c1, c0 );
			Tri( i1, o0, o1, c0, c1, c1 );
		}
	}

	void Submit( IDirect3DTexture9* tex, int texTris )
	{
		IDirect3DDevice9* device = D3D9Device();
		if ( !device )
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
			device->SetTextureStageState( 1, D3DTSS_COLOROP, D3DTOP_DISABLE );
			device->SetTextureStageState( 1, D3DTSS_ALPHAOP, D3DTOP_DISABLE );

			// The scope's picture -- or, until the first pass lands, black glass.
			device->SetFVF( D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1 );
			device->SetTexture( 0, tex );
			device->SetSamplerState( 0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR );
			device->SetSamplerState( 0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR );
			device->SetSamplerState( 0, D3DSAMP_MIPFILTER, D3DTEXF_NONE );
			device->SetSamplerState( 0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP );
			device->SetSamplerState( 0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP );
			device->SetSamplerState( 0, D3DSAMP_SRGBTEXTURE, FALSE );
			if ( tex )
			{
				device->SetTextureStageState( 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1 );
				device->SetTextureStageState( 0, D3DTSS_COLORARG1, D3DTA_TEXTURE );
			}
			else
			{
				for ( int i = 0; i < m_n; ++i )
					m_t[i].color = 0xFF050505;
				device->SetTextureStageState( 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1 );
				device->SetTextureStageState( 0, D3DTSS_COLORARG1, D3DTA_DIFFUSE );
			}
			device->SetTextureStageState( 0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1 );
			device->SetTextureStageState( 0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE );
			if ( texTris > 0 )
			{
				if ( g_originalDrawPrimUP )
					g_originalDrawPrimUP( device, D3DPT_TRIANGLELIST, (UINT)texTris, m_t, sizeof( TVertex ) );
				else
					device->DrawPrimitiveUP( D3DPT_TRIANGLELIST, (UINT)texTris, m_t, sizeof( TVertex ) );
			}

			// Rim and reticle.
			device->SetTexture( 0, nullptr );
			device->SetFVF( D3DFVF_XYZRHW | D3DFVF_DIFFUSE );
			device->SetTextureStageState( 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1 );
			device->SetTextureStageState( 0, D3DTSS_COLORARG1, D3DTA_DIFFUSE );
			if ( m_c >= 3 )
			{
				if ( g_originalDrawPrimUP )
					g_originalDrawPrimUP( device, D3DPT_TRIANGLELIST, (UINT)( m_c / 3 ), m_cv, sizeof( CVertex ) );
				else
					device->DrawPrimitiveUP( D3DPT_TRIANGLELIST, (UINT)( m_c / 3 ), m_cv, sizeof( CVertex ) );
			}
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

	ScopeSettings m_settings;
	int m_bone = -1;
	Vector m_shot = { 1.0f, 0.0f, 0.0f };
	bool m_haveShot = false;
	unsigned int m_lastReads[2] = { 0, 0 };
	unsigned int m_seenRenders = 0;
	unsigned int m_looks = 0;
	unsigned int m_draws = 0;
	Matrix3x4 m_axes = {};
	Vector m_eyeOrigin = { 0.0f, 0.0f, 0.0f };
	int m_eye = 0;
	TVertex m_t[kMaxT];
	int m_n = 0;
	CVertex m_cv[kMaxC];
	int m_c = 0;
};

} // namespace sinvr
