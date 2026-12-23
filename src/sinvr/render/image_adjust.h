// Image settings: brightness, contrast, gamma, saturation, sharpening, fake HDR.
//
// ---- HOW --------------------------------------------------------------------
//
// One full-screen pass per eye, at PostEyePass -- after the engine has drawn
// the eye and before CaptureEye copies it for the headset, and BEFORE the mod's
// own overlays (wheel, VR menu, cursor), so they are not tinted by it.
//
// The finished eye is copied out of the backbuffer into a texture
// (StretchRect, which also resolves MSAA), then drawn back over it with a
// pixel shader. Nothing runs when every value is neutral, so the default costs
// nothing.
//
// The shader is compiled at runtime by d3dcompiler_47.dll, which ships with
// Windows 10 and 11. It is loaded with LoadLibrary rather than linked, so a PC
// without it loses only this feature, and says so in the log.
//
// ---- THE EFFECTS ----------------------------------------------------------------
//
//   sharpening  contrast-adaptive: each pixel is pushed away from its four
//               neighbours by an amount that shrinks where the area is already
//               high-contrast, so edges sharpen without bright halos.
//   fake HDR    local contrast ("clarity") from a wide blur, a lift in the
//               shadows, a gentle S-curve in the mid-tones and a touch of
//               saturation -- the flat 2004 lighting gets depth without the
//               highlights clipping.
//   then brightness, contrast, saturation and gamma, in that order.
#pragma once

#include <windows.h>
#include <d3d9.h>
#include <d3dcompiler.h>
#include <string.h>
#include "stereo.h"
#include "d3d9_present_hook.h"
#include "draw_probe.h"
#include "../../common/log.h"

namespace sinvr {

struct ImageAdjustSettings
{
	bool enabled = true;      // image_adjust
	float brightness = 0.0f;  // image_brightness: -0.5 .. 0.5, added
	float contrast = 1.0f;    // image_contrast: 0.5 .. 2
	float gamma = 1.0f;       // image_gamma: 0.5 .. 2.5, higher = brighter mid-tones
	float saturation = 1.0f;  // image_saturation: 0 .. 2
	float sharpen = 0.0f;     // image_sharpen: 0 .. 1
	float hdr = 0.0f;         // image_fake_hdr: 0 .. 1
};

class ImageAdjust
{
public:

	void SetSettings( const ImageAdjustSettings& s ) { m_settings = s; }
	const ImageAdjustSettings& Settings() const { return m_settings; }

	bool Neutral() const
	{
		const ImageAdjustSettings& s = m_settings;
		return fabsf( s.brightness ) < 0.002f && fabsf( s.contrast - 1.0f ) < 0.002f &&
			   fabsf( s.gamma - 1.0f ) < 0.002f && fabsf( s.saturation - 1.0f ) < 0.002f &&
			   s.sharpen < 0.002f && s.hdr < 0.002f;
	}

	void Draw( int eye )
	{
		( void )eye;
		if ( !m_settings.enabled || Neutral() || m_failed )
			return;
		IDirect3DDevice9* device = D3D9Device();
		if ( !device )
			return;
		if ( !m_vs && !Compile( device ) )
			return;

		IDirect3DSurface9* backBuffer = nullptr;
		if ( FAILED( device->GetBackBuffer( 0, 0, D3DBACKBUFFER_TYPE_MONO, &backBuffer ) ) ||
			 !backBuffer )
			return;
		D3DSURFACE_DESC bd;
		backBuffer->GetDesc( &bd );
		if ( !EnsureCopy( device, bd ) )
		{
			backBuffer->Release();
			return;
		}
		IDirect3DSurface9* copySurf = nullptr;
		m_copy->GetSurfaceLevel( 0, &copySurf );
		const bool copied =
			copySurf && SUCCEEDED( device->StretchRect( backBuffer, nullptr, copySurf, nullptr,
														D3DTEXF_NONE ) );
		if ( copySurf )
			copySurf->Release();
		if ( !copied )
		{
			if ( !m_copyLogged )
			{
				m_copyLogged = true;
				LogWarn( "image: could not copy the eye image (format %d) -- not drawing",
						 (int)bd.Format );
			}
			backBuffer->Release();
			return;
		}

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
			D3DVIEWPORT9 full = { 0, 0, bd.Width, bd.Height, 0.0f, 1.0f };
			device->SetViewport( &full );
			device->SetVertexShader( m_vs );
			device->SetPixelShader( m_ps );
			device->SetFVF( D3DFVF_XYZ | D3DFVF_TEX1 );
			device->SetTexture( 0, m_copy );
			for ( int s = 1; s < 4; ++s )
				device->SetTexture( s, nullptr );
			device->SetSamplerState( 0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR );
			device->SetSamplerState( 0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR );
			device->SetSamplerState( 0, D3DSAMP_MIPFILTER, D3DTEXF_NONE );
			device->SetSamplerState( 0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP );
			device->SetSamplerState( 0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP );
			device->SetSamplerState( 0, D3DSAMP_SRGBTEXTURE, FALSE );
			device->SetRenderState( D3DRS_ZENABLE, D3DZB_FALSE );
			device->SetRenderState( D3DRS_ZWRITEENABLE, FALSE );
			device->SetRenderState( D3DRS_STENCILENABLE, FALSE );
			device->SetRenderState( D3DRS_ALPHATESTENABLE, FALSE );
			device->SetRenderState( D3DRS_ALPHABLENDENABLE, FALSE );
			device->SetRenderState( D3DRS_CULLMODE, D3DCULL_NONE );
			device->SetRenderState( D3DRS_FOGENABLE, FALSE );
			device->SetRenderState( D3DRS_SCISSORTESTENABLE, FALSE );
			device->SetRenderState( D3DRS_COLORWRITEENABLE, 0xF );
			device->SetRenderState( D3DRS_SRGBWRITEENABLE, FALSE );
			device->SetRenderState( D3DRS_FILLMODE, D3DFILL_SOLID );
			device->SetRenderState( D3DRS_CLIPPING, FALSE );

			const ImageAdjustSettings& s = m_settings;
			const float g = s.gamma < 0.1f ? 0.1f : s.gamma;
			const float tw = 1.0f / (float)bd.Width, th = 1.0f / (float)bd.Height;
			// The HDR blur's radius: ~1.2% of the height, square in pixels.
			const float ry = 0.012f, rx = ry * (float)bd.Height / (float)bd.Width;
			const float c[12] = { s.brightness, s.contrast, 1.0f / g, s.saturation,
								  s.sharpen, s.hdr, tw, th,
								  rx, ry, 0.0f, 0.0f };
			device->SetPixelShaderConstantF( 0, c, 3 );



			// A full-screen quad in clip space, moved half a pixel so texels
			// land on pixels (D3D9's pixel-centre convention).
			const float hx = tw, hy = th;
			struct V { float x, y, z, u, v; };
			const V q[4] = { { -1.0f - hx, 1.0f + hy, 0.5f, 0.0f, 0.0f },
							 { 1.0f - hx, 1.0f + hy, 0.5f, 1.0f, 0.0f },
							 { -1.0f - hx, -1.0f + hy, 0.5f, 0.0f, 1.0f },
							 { 1.0f - hx, -1.0f + hy, 0.5f, 1.0f, 1.0f } };
			const HRESULT hr = g_originalDrawPrimUP
								 ? g_originalDrawPrimUP( device, D3DPT_TRIANGLESTRIP, 2, q, sizeof( V ) )
								 : device->DrawPrimitiveUP( D3DPT_TRIANGLESTRIP, 2, q, sizeof( V ) );
			if ( SUCCEEDED( hr ) )
				++m_draws;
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

	// Before a device reset: the copy is in D3DPOOL_DEFAULT.
	void DeviceLost()
	{
		if ( m_copy )
		{
			m_copy->Release();
			m_copy = nullptr;
		}
	}

	void LogState() const
	{
		const ImageAdjustSettings& s = m_settings;
		Log( "image: %s | brightness %.2f contrast %.2f gamma %.2f saturation %.2f sharpen "
			 "%.2f fake HDR %.2f | %u pass(es) drawn",
			 m_failed ? "UNAVAILABLE (see the shader error above)"
			 : !s.enabled ? "off (image_adjust = 0)"
			 : Neutral() ? "on, all neutral -- no pass"
						 : "on",
			 s.brightness, s.contrast, s.gamma, s.saturation, s.sharpen, s.hdr, m_draws );

	}

private:
	bool EnsureCopy( IDirect3DDevice9* device, const D3DSURFACE_DESC& bd )
	{
		if ( m_copy && m_w == bd.Width && m_h == bd.Height && m_fmt == bd.Format )
			return true;
		DeviceLost();
		if ( FAILED( device->CreateTexture( bd.Width, bd.Height, 1, D3DUSAGE_RENDERTARGET, bd.Format,
											D3DPOOL_DEFAULT, &m_copy, nullptr ) ) )
		{
			m_copy = nullptr;
			if ( !m_copyLogged )
			{
				m_copyLogged = true;
				LogWarn( "image: could not create a %ux%u copy texture (format %d) -- off",
						 bd.Width, bd.Height, (int)bd.Format );
			}
			return false;
		}
		m_w = bd.Width;
		m_h = bd.Height;
		m_fmt = bd.Format;
		return true;
	}

	bool Compile( IDirect3DDevice9* device )
	{
		typedef HRESULT( WINAPI * CompileFn )( LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*,
											   ID3DInclude*, LPCSTR, LPCSTR, UINT, UINT,
											   ID3DBlob**, ID3DBlob** );
		HMODULE dll = LoadLibraryA( "d3dcompiler_47.dll" );
		CompileFn compile = dll ? (CompileFn)GetProcAddress( dll, "D3DCompile" ) : nullptr;
		if ( !compile )
		{
			m_failed = true;
			LogWarn( "image: d3dcompiler_47.dll not found -- image settings unavailable" );
			return false;
		}
		ID3DBlob* vsCode = nullptr;
		ID3DBlob* psCode = nullptr;
		ID3DBlob* err = nullptr;
		bool ok = SUCCEEDED( compile( kVS, strlen( kVS ), "sinvr_image_vs", nullptr, nullptr, "main",
									  "vs_3_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &vsCode, &err ) );
		if ( !ok && err )
			LogError( "image: vertex shader: %s", (const char*)err->GetBufferPointer() );
		if ( err )
		{
			err->Release();
			err = nullptr;
		}
		if ( ok )
		{
			ok = SUCCEEDED( compile( kPS, strlen( kPS ), "sinvr_image_ps", nullptr, nullptr, "main",
									 "ps_3_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &psCode, &err ) );
			if ( !ok && err )
				LogError( "image: pixel shader: %s", (const char*)err->GetBufferPointer() );
			if ( err )
				err->Release();
		}
		if ( ok )
			ok = SUCCEEDED( device->CreateVertexShader( (const DWORD*)vsCode->GetBufferPointer(), &m_vs ) ) &&
				 SUCCEEDED( device->CreatePixelShader( (const DWORD*)psCode->GetBufferPointer(), &m_ps ) );
		if ( vsCode )
			vsCode->Release();
		if ( psCode )
			psCode->Release();
		if ( !ok )
		{
			m_failed = true;
			if ( m_vs ) { m_vs->Release(); m_vs = nullptr; }
			if ( m_ps ) { m_ps->Release(); m_ps = nullptr; }
			LogError( "image: shader setup failed -- image settings unavailable" );
			return false;
		}
		Log( "image: shaders compiled" );
		return true;
	}

	static constexpr const char* kVS =
		"struct O { float4 p : POSITION; float2 t : TEXCOORD0; };\n"
		"O main( float3 p : POSITION, float2 t : TEXCOORD0 )\n"
		"{ O o; o.p = float4( p.xy, 0.5, 1.0 ); o.t = t; return o; }\n";

	static constexpr const char* kPS =
		"sampler2D S : register( s0 );\n"
		"float4 P0 : register( c0 ); // brightness, contrast, 1/gamma, saturation\n"
		"float4 P1 : register( c1 ); // sharpen, hdr, texel w, texel h\n"
		"float4 P2 : register( c2 ); // hdr blur radius (uv)\n"

		"float Luma( float3 c ) { return dot( c, float3( 0.2126, 0.7152, 0.0722 ) ); }\n"
		"float3 T( float2 p ) { return tex2Dlod( S, float4( p, 0, 0 ) ).rgb; }\n"
		"float4 main( float2 uv : TEXCOORD0 ) : COLOR0\n"
		"{\n"
		"  float4 src = tex2Dlod( S, float4( uv, 0, 0 ) );\n"
		"  float3 c = src.rgb;\n"
		"  [branch] if ( P1.x > 0.001 )\n"
		"  {\n"
		"    float3 n = T( uv + float2( 0, -P1.w ) );\n"
		"    float3 s = T( uv + float2( 0,  P1.w ) );\n"
		"    float3 e = T( uv + float2(  P1.z, 0 ) );\n"
		"    float3 w = T( uv + float2( -P1.z, 0 ) );\n"
		"    float3 mn = min( c, min( min( n, s ), min( e, w ) ) );\n"
		"    float3 mx = max( c, max( max( n, s ), max( e, w ) ) );\n"
		"    float3 amp = sqrt( saturate( min( mn, 1.0 - mx ) / max( mx, 0.0001 ) ) );\n"
		"    float3 wt = -amp / lerp( 8.0, 5.0, P1.x );\n"
		"    c = saturate( ( c + ( n + s + e + w ) * wt ) / ( 1.0 + 4.0 * wt ) );\n"
		"  }\n"
		"  [branch] if ( P1.y > 0.001 )\n"
		"  {\n"
		"    const float2 d[8] = { float2( 1, 0 ), float2( -1, 0 ), float2( 0, 1 ), float2( 0, -1 ),\n"
		"                          float2( 0.707, 0.707 ), float2( -0.707, 0.707 ),\n"
		"                          float2( 0.707, -0.707 ), float2( -0.707, -0.707 ) };\n"
		"    float3 blur = 0;\n"
		"    [unroll] for ( int i = 0; i < 8; ++i )\n"
		"    {\n"
		"      blur += T( uv + d[i] * P2.xy );\n"
		"      blur += T( uv + d[i] * P2.xy * 0.45 );\n"
		"    }\n"
		"    blur /= 16.0;\n"
		"    float h = P1.y;\n"
		"    c = saturate( c + ( c - blur ) * h );\n"
		"    float l = Luma( c );\n"
		"    float3 lifted = pow( max( c, 0.00001 ), lerp( 1.0, 0.72, h ) );\n"
		"    c = lerp( c, lifted, 1.0 - l );\n"
		"    float3 curve = c * c * ( 3.0 - 2.0 * c );\n"
		"    c = lerp( c, curve, h * 0.45 );\n"
		"    float l2 = Luma( c );\n"
		"    c = l2 + ( c - l2 ) * ( 1.0 + 0.2 * h );\n"
		"  }\n"
		"  c = c + P0.x;\n"
		"  c = ( c - 0.5 ) * P0.y + 0.5;\n"
		"  float l3 = Luma( c );\n"
		"  c = l3 + ( c - l3 ) * P0.w;\n"
		"  c = pow( max( saturate( c ), 0.00001 ), P0.z );\n"
		"  return float4( c, src.a );\n"
		"}\n";

	ImageAdjustSettings m_settings;

	IDirect3DVertexShader9* m_vs = nullptr;
	IDirect3DPixelShader9* m_ps = nullptr;
	IDirect3DTexture9* m_copy = nullptr;
	UINT m_w = 0, m_h = 0;
	D3DFORMAT m_fmt = D3DFMT_UNKNOWN;
	bool m_failed = false;
	bool m_copyLogged = false;
	unsigned int m_draws = 0;
};

} // namespace sinvr
