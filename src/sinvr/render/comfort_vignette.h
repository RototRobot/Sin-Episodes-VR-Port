// Comfort vignette: darken the edges of the view while the stick moves you.
//
// ---- WHY ---------------------------------------------------------------------
//
// Smooth locomotion is the classic cause of VR sickness: the eyes report motion
// the inner ear does not feel, and the mismatch is strongest in peripheral
// vision. Narrowing the view while the stick moves or smoothly turns the player
// takes the periphery out of it. Real movement -- walking in the room -- is not
// artificial and is left alone, because it is driven by the head, not by input.
//
// ---- WHAT IT REACTS TO ----------------------------------------------------------
//
// Input, not velocity. The player's velocity would also catch room-scale
// walking (the body chases the head through the server's movement code), which
// is exactly the motion that must NOT be vignetted. So: the movement stick past
// its deadzone, and the turn stick when turning is smooth. Snap turning is
// already the comfortable option and is left alone.
//
// ---- HOW IT IS DRAWN ------------------------------------------------------------
//
// The look arrow and the menu cursor get away with `Clear`, which fills opaque
// rectangles. A vignette needs a soft edge, so this is the one overlay that
// draws real geometry: a ring of pre-transformed triangles, transparent on the
// inside and black on the outside, alpha-blended over the finished eye image.
//
// Everything that draw needs from the device -- shaders off, fixed function,
// blending, no depth -- is set inside a state block captured first and applied
// after, so the engine's next pass gets back exactly the device it left. The
// draw goes to DrawPrimitiveUP's ORIGINAL, past the draw probe, so it is never
// counted or depth-adjusted as if it were the engine's.
//
// ---- WHERE THE CENTRE IS --------------------------------------------------------
//
// Around each lens's optical centre, not the middle of the image. VR frustums
// are asymmetric -- each eye sees further to its own side -- so the image centre
// is off the lens axis, and a vignette centred there would close in unevenly.
// The ring is built in TANGENT space (directions off the eye's axis) and
// projected with the same matrices the scene was drawn with, so it is a true
// circle of view angle, centred where the eye actually looks.
#pragma once

#include <d3d9.h>
#include <math.h>
#include "stereo.h"
#include "d3d9_present_hook.h"
#include "draw_probe.h"
#include "../../common/log.h"

namespace sinvr {

struct ComfortVignetteSettings
{
	bool enabled = false;      // comfort_vignette

	// How far the dark edge closes in at full effect, 0..1. 0 darkens only the
	// corners; 1 leaves a clear circle about a third the size of the view.
	float strength = 0.5f;     // comfort_vignette_strength

	// Smooth turning counts as motion. Off = only the movement stick.
	bool onTurn = true;        // comfort_vignette_on_turn

	// Seconds to close in and to open out. Closing fast matters -- the first
	// fraction of a second of motion is when it is felt -- and opening slower
	// keeps it from flickering between short taps of the stick.
	float closeSeconds = 0.12f;
	float openSeconds = 0.35f;
};

class ComfortVignette
{
public:
	void SetSettings( const ComfortVignetteSettings& s )
	{
		m_settings = s;
		if ( m_settings.strength < 0.0f ) m_settings.strength = 0.0f;
		if ( m_settings.strength > 1.0f ) m_settings.strength = 1.0f;
	}
	const ComfortVignetteSettings& Settings() const { return m_settings; }

	// Once per frame. `moving` = the movement stick is driving the player;
	// `turnRate` = 0..1 of the smooth-turn speed this frame.
	void Update( bool moving, float turnRate, float dt )
	{
		if ( !m_settings.enabled )
		{
			m_level = 0.0f;
			return;
		}

		float want = moving ? 1.0f : 0.0f;
		if ( m_settings.onTurn && turnRate > want )
			want = turnRate > 1.0f ? 1.0f : turnRate;

		if ( dt < 0.0f ) dt = 0.0f;
		if ( dt > 0.1f ) dt = 0.1f;   // a hitch must not snap it fully shut
		const float secs = ( want > m_level ) ? m_settings.closeSeconds
											  : m_settings.openSeconds;
		const float step = ( secs > 0.001f ) ? dt / secs : 1.0f;
		if ( want > m_level )
			m_level = ( m_level + step > want ) ? want : m_level + step;
		else
			m_level = ( m_level - step < want ) ? want : m_level - step;

		if ( m_level > m_peak )
			m_peak = m_level;
		if ( moving || turnRate > 0.0f )
			++m_motionFrames;
	}

	// Menus, cutscenes handled by the caller: no motion there, so it opens out.
	void Reset() { m_level = 0.0f; }

	// Once per EYE PASS, after the engine has drawn and before the eye image is
	// captured -- the same slot as the menu cursor.
	void Draw( int eye )
	{
		if ( !m_settings.enabled || m_level < 0.01f )
			return;

		IDirect3DDevice9* device = D3D9Device();
		if ( !device )
			return;

		unsigned int bbW = 0, bbH = 0;
		Stereo().BackbufferSize( bbW, bbH );
		if ( bbW == 0 || bbH == 0 )
			return;

		float l, r, t, b;
		if ( !Stereo().EyeFrustumExtents( eye, l, r, t, b ) )
			return;

		// The nearest edge of the view, and the farthest corner, in tangent units.
		const float ex = ( fabsf( l ) < fabsf( r ) ) ? fabsf( l ) : fabsf( r );
		const float ey = ( fabsf( t ) < fabsf( b ) ) ? fabsf( t ) : fabsf( b );
		const float rEdge = ( ex < ey ) ? ex : ey;
		const float cx = ( fabsf( l ) > fabsf( r ) ) ? fabsf( l ) : fabsf( r );
		const float cy = ( fabsf( t ) > fabsf( b ) ) ? fabsf( t ) : fabsf( b );
		const float rCorner = sqrtf( cx * cx + cy * cy );
		if ( rEdge < 0.05f )
			return;

		// Full effect: the clear circle shrinks from touching the nearest edge
		// (strength 0) to 30% of that (strength 1). It closes in from beyond the
		// farthest corner, so at a low level nothing is visible yet.
		const float feather = 0.35f * rEdge;
		const float rFull = rEdge * ( 1.0f - 0.7f * m_settings.strength );
		const float rOff = rCorner;
		const float r0 = rOff + ( rFull - rOff ) * m_level;   // transparent edge
		const float r1 = r0 + feather;                         // opaque from here
		const float r2 = rCorner * 2.0f + feather;             // past every corner

		Vertex verts[kSegments * 12];
		int n = 0;
		for ( int i = 0; i < kSegments; ++i )
		{
			const float a0 = 6.2831853f * (float)i / (float)kSegments;
			const float a1 = 6.2831853f * (float)( i + 1 ) / (float)kSegments;
			Vertex p00, p01, p10, p11, q10, q11;
			if ( !Point( eye, a0, r0, 0, p00 ) || !Point( eye, a1, r0, 0, p01 ) ||
				 !Point( eye, a0, r1, 255, p10 ) || !Point( eye, a1, r1, 255, p11 ) ||
				 !Point( eye, a0, r2, 255, q10 ) || !Point( eye, a1, r2, 255, q11 ) )
				return;

			// Feather band, then the solid band beyond it: two quads, four tris.
			verts[n++] = p00; verts[n++] = p10; verts[n++] = p01;
			verts[n++] = p01; verts[n++] = p10; verts[n++] = p11;
			verts[n++] = p10; verts[n++] = q10; verts[n++] = p11;
			verts[n++] = p11; verts[n++] = q10; verts[n++] = q11;
		}

		IDirect3DSurface9* backBuffer = nullptr;
		if ( FAILED( device->GetBackBuffer( 0, 0, D3DBACKBUFFER_TYPE_MONO, &backBuffer ) )
			 || !backBuffer )
			return;

		// Render target is not part of a state block, so it is handled the way
		// the menu cursor handles it: rebind only if the backbuffer is not bound.
		IDirect3DSurface9* savedTarget = nullptr;
		device->GetRenderTarget( 0, &savedTarget );
		const bool needRebind = ( savedTarget != backBuffer );

		IDirect3DStateBlock9* saved = nullptr;
		if ( FAILED( device->CreateStateBlock( D3DSBT_ALL, &saved ) ) || !saved )
		{
			if ( !m_stateLogged )
			{
				m_stateLogged = true;
				LogWarn( "comfort vignette: could not capture device state -- not drawing" );
			}
			if ( savedTarget )
				savedTarget->Release();
			backBuffer->Release();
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

			const UINT tris = (UINT)( n / 3 );
			const HRESULT hr = g_originalDrawPrimUP
				? g_originalDrawPrimUP( device, D3DPT_TRIANGLELIST, tris, verts, sizeof( Vertex ) )
				: device->DrawPrimitiveUP( D3DPT_TRIANGLELIST, tris, verts, sizeof( Vertex ) );
			drew = SUCCEEDED( hr );
		}

		// State block first (it restores the viewport too), then the target. A
		// target change resets the viewport, so the block is applied once more
		// after it to put the engine's viewport back.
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

	void LogState() const
	{
		if ( !m_settings.enabled )
		{
			Log( "comfort vignette: off (comfort_vignette = 0)" );
			return;
		}
		Log( "comfort vignette: on, strength %.2f%s | now %.2f, peak %.2f this session "
			 "| %u motion frame(s), %u eye draw(s), %u failed",
			 m_settings.strength, m_settings.onTurn ? ", smooth turning too" : "",
			 m_level, m_peak, m_motionFrames, m_draws, m_failed );
	}

private:
	enum { kSegments = 48 };

	struct Vertex
	{
		float x, y, z, rhw;
		D3DCOLOR color;
	};

	// One ring point: angle around the lens axis, radius in tangent units.
	static bool Point( int eye, float angle, float radius, int alpha, Vertex& out )
	{
		float px = 0.0f, py = 0.0f;
		if ( !Stereo().ProjectTangentToBackbuffer( cosf( angle ) * radius,
												   sinf( angle ) * radius, eye, px, py ) )
			return false;
		// D3D9 pixel centres sit at integer coordinates; pre-transformed vertices
		// are offset by half a pixel to land on them.
		out.x = px - 0.5f;
		out.y = py - 0.5f;
		out.z = 0.0f;
		out.rhw = 1.0f;
		out.color = D3DCOLOR_ARGB( alpha, 0, 0, 0 );
		return true;
	}

	ComfortVignetteSettings m_settings;
	float m_level = 0.0f;
	float m_peak = 0.0f;
	unsigned int m_motionFrames = 0;
	unsigned int m_draws = 0;
	unsigned int m_failed = 0;
	bool m_stateLogged = false;
};

} // namespace sinvr
