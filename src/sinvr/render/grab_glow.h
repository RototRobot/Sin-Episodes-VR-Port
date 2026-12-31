// The glow on what the off hand would pick up (sdk/hand_grab.h).
//
// A golden band sweeps across it like a sonar's, with a trail fading behind.
//
// While that model draws, each of its opaque draws is followed by the same draw
// again, adding a flat colour: same vertices, same shader for them, so it lands
// exactly on the first. The band is that draw between two clip planes, a few times
// over with the trail cut shorter each time. Nothing of the game's materials is
// touched, and every state is put back, as the engine keeps its own idea of them.
//
// The planes are given in the world, and D3D9 wants them after the camera: every
// vertex shader of this engine has the camera in c8..c11 (clip = rows . world).
// Single-pass stereo cuts before it moves a vertex to the second eye, so the band is
// in the same place in both.
#pragma once

#include <windows.h>
#include <d3d9.h>
#include <math.h>
#include <string.h>

namespace sinvr {

class GrabGlow
{
public:
	float level = 0.0f;      // 0 = off; set around one model's draw
	unsigned draws = 0;

	// Around one model's draw: how bright, and what the sweep has to cross. `box` is
	// its eight corners in the world, `eye` where it is seen from.
	void Aim( float k, int who, bool taken, const float box[8][3], const float eye[3] )
	{
		level = k;
		m_band = false;
		if ( k <= 0.0f )
			return;
		const DWORD now = GetTickCount();
		float mid[3] = {};
		for ( int i = 0; i < 8; ++i )
			for ( int j = 0; j < 3; ++j )
				mid[j] += box[i][j] * 0.125f;
		if ( who != m_who || (DWORD)( now - m_seen ) > 250 )
		{
			m_who = who;
			m_from = now;
			// Left to right for whoever is looking, a little downhill, and from then on
			// fixed, or it would swim as they walk round it.
			const float dx = mid[0] - eye[0], dy = mid[1] - eye[1], l = sqrtf( dx * dx + dy * dy );
			const float rx = l > 1.0f ? dy / l : 1.0f, ry = l > 1.0f ? -dx / l : 0.0f;
			m_axis[0] = rx * 0.94f;
			m_axis[1] = ry * 0.94f;
			m_axis[2] = -0.34f;
		}
		m_seen = now;
		float lo = 1e9f, hi = -1e9f;
		for ( int i = 0; i < 8; ++i )
		{
			const float d = box[i][0] * m_axis[0] + box[i][1] * m_axis[1] + box[i][2] * m_axis[2];
			lo = d < lo ? d : lo;
			hi = d > hi ? d : hi;
		}
		if ( !( hi - lo > 0.01f && hi - lo < 2000.0f ) )
			return;
		// Across and out, trail and all, then round again: quicker once it is taken.
		const DWORD period = taken ? 900 : 1500;
		const float t = (float)( ( now - m_from ) % period ) / (float)period;
		m_trail = 0.75f * ( hi - lo );
		m_head = lo + ( hi - lo + m_trail ) * t;
		m_edge = 0.05f * ( hi - lo ) + 0.15f;
		m_base = taken ? 0.30f : 0.12f;
		m_band = true;
	}
	void Done() { level = 0.0f; }

	template <class F> void Again( IDirect3DDevice9* device, F draw )
	{
		DWORD v = 0;
		// Decals and glass would light up twice; a depth-only pass has no colour.
		if ( FAILED( device->GetRenderState( D3DRS_ALPHABLENDENABLE, &v ) ) || v ||
			 FAILED( device->GetRenderState( D3DRS_COLORWRITEENABLE, &v ) ) || !( v & 7 ) || !Ready( device ) )
			return;
		const float k = level > 1.0f ? 1.0f : level;
		float inv[4][4];
		const bool band = m_band && Camera( device, inv );
		const DWORD tint = Gold( band ? k * m_base : k * 0.5f );
		const DWORD want[][2] = {
			{ D3DRS_ALPHABLENDENABLE, TRUE },
			{ D3DRS_SRCBLEND, D3DBLEND_BLENDFACTOR },
			{ D3DRS_DESTBLEND, D3DBLEND_ONE },
			{ D3DRS_BLENDOP, D3DBLENDOP_ADD },
			{ D3DRS_BLENDFACTOR, tint },
			{ D3DRS_ZWRITEENABLE, FALSE },
			{ D3DRS_ZFUNC, D3DCMP_LESSEQUAL },
			{ D3DRS_ALPHATESTENABLE, FALSE },
			{ D3DRS_FOGENABLE, FALSE },
			{ D3DRS_SRGBWRITEENABLE, FALSE },
			{ D3DRS_COLORWRITEENABLE, 7 },
			// A cut triangle's depth is worked out afresh and comes out a hair different.
			{ D3DRS_DEPTHBIAS, Bits( -2e-6f ) },
			{ D3DRS_SLOPESCALEDEPTHBIAS, Bits( -1.0f ) },
		};
		constexpr int n = sizeof( want ) / sizeof( want[0] );
		DWORD was[n];
		for ( int i = 0; i < n; ++i )
			device->GetRenderState( (D3DRENDERSTATETYPE)want[i][0], &was[i] );
		IDirect3DPixelShader9* ps = nullptr;
		device->GetPixelShader( &ps );
		for ( int i = 0; i < n; ++i )
			device->SetRenderState( (D3DRENDERSTATETYPE)want[i][0], want[i][1] );
		device->SetPixelShader( Vs3( device ) ? m_ps3 : m_ps2 );
		draw();
		if ( band )
		{
			enum { kNear = 4, kFar = 5, kSteps = 14, kFront = 3 };      // the engine's own, if any, come first
			DWORD planes = 0;
			float was4[4], was5[4], p[4];
			device->GetRenderState( D3DRS_CLIPPLANEENABLE, &planes );
			device->GetClipPlane( kNear, was4 );
			device->GetClipPlane( kFar, was5 );
			Plane( inv, -1.0f, m_head, p );                 // nothing ahead of it
			device->SetClipPlane( kFar, p );
			device->SetRenderState( D3DRS_CLIPPLANEENABLE, planes | ( 1u << kNear ) | ( 1u << kFar ) );
			for ( int i = 0; i < kSteps + kFront; ++i )
			{
				// Equal steps of light, each reaching less far back: a trail that falls
				// off quickly at first. The last ones are the front itself.
				const float back = (float)( kSteps - i ) / kSteps;
				Plane( inv, 1.0f, m_head - ( i < kSteps ? m_trail * back * back : m_edge * ( kSteps + kFront - i ) / kFront ), p );
				device->SetClipPlane( kNear, p );
				device->SetRenderState( D3DRS_BLENDFACTOR, i < kSteps ? Gold( k * 1.5f / kSteps ) : Pale( k * 1.2f / kFront ) );
				draw();
			}
			device->SetRenderState( D3DRS_CLIPPLANEENABLE, planes );
			device->SetClipPlane( kNear, was4 );
			device->SetClipPlane( kFar, was5 );
		}
		device->SetPixelShader( ps );
		if ( ps )
			ps->Release();
		for ( int i = 0; i < n; ++i )
			device->SetRenderState( (D3DRENDERSTATETYPE)want[i][0], was[i] );
		++draws;
	}

private:
	static DWORD Bits( float v )
	{
		DWORD d;
		memcpy( &d, &v, 4 );
		return d;
	}
	static DWORD Mix( float k, float r, float g, float b )
	{
		const auto C = [k]( float v ) { const int i = (int)( v * k + 0.5f ); return i > 255 ? 255 : i; };
		return D3DCOLOR_RGBA( C( r ), C( g ), C( b ), 255 );
	}
	static DWORD Gold( float k ) { return Mix( k, 255.0f, 166.0f, 38.0f ); }     // as the wheel's syrup
	static DWORD Pale( float k ) { return Mix( k, 255.0f, 216.0f, 130.0f ); }

	// The camera this draw goes through, undone.
	static bool Camera( IDirect3DDevice9* device, float inv[4][4] )
	{
		float a[4][8] = {};
		if ( FAILED( device->GetVertexShaderConstantF( 8, inv[0], 4 ) ) )
			return false;
		for ( int r = 0; r < 4; ++r )
		{
			memcpy( a[r], inv[r], 16 );
			a[r][4 + r] = 1.0f;
		}
		for ( int c = 0; c < 4; ++c )
		{
			int best = c;
			for ( int r = c + 1; r < 4; ++r )
				if ( fabsf( a[r][c] ) > fabsf( a[best][c] ) )
					best = r;
			if ( !( fabsf( a[best][c] ) > 1e-9f ) )
				return false;
			if ( best != c )
				for ( int k = 0; k < 8; ++k )
				{
					const float t = a[c][k];
					a[c][k] = a[best][k];
					a[best][k] = t;
				}
			const float d = 1.0f / a[c][c];
			for ( int k = 0; k < 8; ++k )
				a[c][k] *= d;
			for ( int r = 0; r < 4; ++r )
				if ( r != c && a[r][c] != 0.0f )
				{
					const float f = a[r][c];
					for ( int k = 0; k < 8; ++k )
						a[r][k] -= f * a[c][k];
				}
		}
		for ( int r = 0; r < 4; ++r )
			memcpy( inv[r], &a[r][4], 16 );
		return true;
	}
	// Keeps what is `side` (1: beyond, -1: before) of `at` along the sweep.
	void Plane( const float inv[4][4], float side, float at, float out[4] ) const
	{
		const float w[4] = { m_axis[0] * side, m_axis[1] * side, m_axis[2] * side, -at * side };
		for ( int c = 0; c < 4; ++c )
			out[c] = w[0] * inv[0][c] + w[1] * inv[1][c] + w[2] * inv[2][c] + w[3] * inv[3][c];
	}

	bool m_band = false;
	int m_who = -1;
	DWORD m_from = 0, m_seen = 0;
	float m_axis[3] = { 1, 0, 0 };
	float m_head = 0.0f, m_trail = 0.0f, m_edge = 0.0f, m_base = 0.0f;

	bool Ready( IDirect3DDevice9* device )
	{
		if ( device == m_device )
			return m_ps2 && m_ps3;
		m_device = device;
		m_ps2 = m_ps3 = nullptr;
		// def c0, 1,1,1,1 / mov oC0, c0
		DWORD code[] = { 0xFFFF0200, 0x05000051, 0xA00F0000, 0x3F800000, 0x3F800000, 0x3F800000,
						 0x3F800000, 0x02000001, 0x800F0800, 0xA0E40000, 0x0000FFFF };
		device->CreatePixelShader( code, &m_ps2 );
		code[0] = 0xFFFF0300;
		device->CreatePixelShader( code, &m_ps3 );
		return m_ps2 && m_ps3;
	}

	// A version 3 vertex shader takes only a version 3 pixel shader.
	bool Vs3( IDirect3DDevice9* device )
	{
		IDirect3DVertexShader9* vs = nullptr;
		device->GetVertexShader( &vs );
		if ( !vs )
			return false;
		if ( vs != m_vs )
		{
			m_vs = vs;
			m_vs3 = false;
			UINT size = 0;
			static DWORD code[16384];
			if ( SUCCEEDED( vs->GetFunction( nullptr, &size ) ) && size >= 4 && size <= sizeof( code ) &&
				 SUCCEEDED( vs->GetFunction( code, &size ) ) )
				m_vs3 = ( ( code[0] >> 8 ) & 0xFF ) == 3;
		}
		vs->Release();
		return m_vs3;
	}

	IDirect3DDevice9* m_device = nullptr;
	IDirect3DPixelShader9* m_ps2 = nullptr;
	IDirect3DPixelShader9* m_ps3 = nullptr;
	IDirect3DVertexShader9* m_vs = nullptr;
	bool m_vs3 = false;
};

inline GrabGlow& Glow()
{
	static GrabGlow g;
	return g;
}

} // namespace sinvr
