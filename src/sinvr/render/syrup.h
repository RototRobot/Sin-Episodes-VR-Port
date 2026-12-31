// A disc of golden syrup: the weapon wheel's plates (render/weapon_wheel.h).
//
// One quad and a pixel shader. The outline is a few drops pulled together (their
// fields added up), so they lean, stretch and run into each other as thick liquid
// does; the same sum gives the height, and that the light: a dark amber rim, a
// bright middle where the light comes through, a sharp highlight that moves with
// each eye, and a few bubbles on their way up.
#pragma once

#include <windows.h>
#include <d3d9.h>
#include <d3dcompiler.h>
#include <string.h>
#include "../../common/log.h"

namespace sinvr {

struct SyrupVertex
{
	float x, y, z, w;      // clip space
	float u, v;            // -kEdge..kEdge, the disc itself is 1
};

struct SyrupLook
{
	float time = 0.0f;
	float seed = 0.0f;
	float glow = 0.0f;         // 0..1: the hand is on it
	float colour = 1.0f;       // 1 golden, 0 grey: not owned
	float opacity = 1.0f;
	float light = 0.0f;        // 0..1: paler, the one in hand
	float view[3] = { 0, 0, 1 };   // to the eye: right, up, out of the disc
};

class SyrupShader
{
public:
	static constexpr float kEdge = 1.35f;      // room round it for the drops

	// The caller has set up plain blended drawing and puts every state back.
	bool Begin( IDirect3DDevice9* device )
	{
		if ( device != m_device )
		{
			m_device = device;
			m_vs = nullptr;
			m_ps = nullptr;
			m_ok = Compile( device );
		}
		if ( !m_ok )
			return false;
		device->SetVertexShader( m_vs );
		device->SetPixelShader( m_ps );
		device->SetFVF( D3DFVF_XYZW | D3DFVF_TEX1 );
		device->SetRenderState( D3DRS_SRCBLEND, D3DBLEND_ONE );      // highlights add, the body covers
		return true;
	}
	static void Set( IDirect3DDevice9* device, const SyrupLook& k )
	{
		const float c[12] = { k.time, k.seed, k.glow, k.colour, k.opacity, k.light, 0, 0, k.view[0], k.view[1], k.view[2], 0 };
		device->SetPixelShaderConstantF( 0, c, 3 );
	}

private:
	bool Compile( IDirect3DDevice9* device )
	{
		typedef HRESULT( WINAPI * CompileFn )( LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR,
											   LPCSTR, UINT, UINT, ID3DBlob**, ID3DBlob** );
		HMODULE dll = LoadLibraryA( "d3dcompiler_47.dll" );
		CompileFn compile = dll ? (CompileFn)GetProcAddress( dll, "D3DCompile" ) : nullptr;
		if ( !compile )
		{
			LogWarn( "weapon wheel: d3dcompiler_47.dll not found -- plain discs" );
			return false;
		}
		const char* src[2] = { kVS, kPS };
		const char* target[2] = { "vs_3_0", "ps_3_0" };
		bool ok = true;
		for ( int i = 0; i < 2 && ok; ++i )
		{
			ID3DBlob *code = nullptr, *err = nullptr;
			ok = SUCCEEDED( compile( src[i], strlen( src[i] ), "sinvr_syrup", nullptr, nullptr, "main", target[i],
									 D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &err ) );
			if ( ok )
				ok = SUCCEEDED( i ? device->CreatePixelShader( (const DWORD*)code->GetBufferPointer(), &m_ps )
								  : device->CreateVertexShader( (const DWORD*)code->GetBufferPointer(), &m_vs ) );
			else if ( err )
				LogError( "weapon wheel: %s", (const char*)err->GetBufferPointer() );
			if ( code )
				code->Release();
			if ( err )
				err->Release();
		}
		Log( "weapon wheel: %s", ok ? "syrup discs ready" : "plain discs, the shader could not be made" );
		return ok;
	}

	static constexpr const char* kVS =
		"struct O { float4 p : POSITION; float2 t : TEXCOORD0; };\n"
		"O main( float4 p : POSITION, float2 t : TEXCOORD0 ) { O o; o.p = p; o.t = t; return o; }\n";

	static constexpr const char* kPS =
		"float4 A : register( c0 ); // time, seed, glow, colour\n"
		"float4 B : register( c1 ); // opacity, light\n"
		"float4 V : register( c2 ); // to the eye\n"
		"static float F; static float2 G;\n"
		"void Drop( float2 p, float2 c, float r )\n"
		"{ float2 d = p - c; float q = 1.0 / max( dot( d, d ), 1e-4 ); float r2 = r * r;\n"
		"  F += r2 * q; G += d * ( r2 * q * q ); }\n"
		"float Bubble( float2 p, float2 c, float r )\n"
		"{ float d = length( p - c ) / r; float2 e = ( p - c ) / r - float2( -0.35, 0.4 );\n"
		"  return smoothstep( 1.0, 0.86, d ) * ( 0.10 + 0.5 * smoothstep( 0.55, 0.95, d ) ) + 0.9 * exp( -14.0 * dot( e, e ) ); }\n"
		"float4 main( float2 p : TEXCOORD0 ) : COLOR0\n"
		"{\n"
		"  float t = A.x, s = A.y;\n"
		// The body, and four drops rolling slowly round inside its edge.
		"  F = 0; G = 0;\n"
		"  Drop( p, float2( 0.03 * sin( t * 0.7 + s ), 0.03 * cos( t * 0.6 + s * 2.0 ) ), 0.82 );\n"
		"  float4 a = float4( 0.31, -0.23, 0.17, -0.37 ) * t + float4( 0.4, 2.1, 3.7, 5.2 ) + s * float4( 1.0, 1.7, 2.3, 0.6 );\n"
		"  float4 o = 0.66 + 0.09 * sin( t * float4( 0.53, 0.41, 0.67, 0.47 ) + s * 3.0 + float4( 0, 1, 2, 3 ) );\n"
		"  float4 x = cos( a ) * o, y = sin( a ) * o;\n"
		"  Drop( p, float2( x.x, y.x ), 0.27 ); Drop( p, float2( x.y, y.y ), 0.23 );\n"
		"  Drop( p, float2( x.z, y.z ), 0.25 ); Drop( p, float2( x.w, y.w ), 0.20 );\n"
		"  float e = 1.0 / F;\n"                            // 0 in the middle, 1 at the edge
		"  float w = max( fwidth( e ), 0.002 );\n"
		"  float mask = saturate( ( 1.0 - e ) / w + 0.5 );\n"
		"  clip( mask - 0.002 );\n"
		"  float h = sqrt( saturate( 1.0 - e * e ) );\n"    // flat on top, round at the edge
		"  float2 out2 = G / max( length( G ), 1e-4 );\n"
		"  float2 ripple = 0.05 * float2( sin( p.y * 4.0 + t * 0.9 + s ), cos( p.x * 3.5 - t * 0.7 + s ) );\n"
		"  float3 n = normalize( float3( out2 * e * e * 1.05 + ripple * h, h + 0.12 ) );\n"
		"  float3 v = normalize( V.xyz ), r = reflect( -v, n );\n"
		"  float3 L = normalize( float3( -0.45, 0.72, 0.62 ) ), L2 = normalize( float3( 0.6, -0.35, 0.75 ) );\n"
		"  float facing = saturate( dot( n, v ) ), thick = h;\n"
		// Light that has come through: strongest on the side away from the lamp.
		"  float through = saturate( 0.5 - 0.62 * dot( p, normalize( L.xy ) ) );\n"
		"  float3 deep = float3( 0.36, 0.13, 0.008 ), amber = float3( 0.98, 0.55, 0.045 ), bright = float3( 1.0, 0.82, 0.30 );\n"
		"  float3 c = lerp( deep, amber, smoothstep( 0.0, 0.62, thick ) );\n"
		"  c = lerp( c, bright, smoothstep( 0.15, 1.0, through ) * smoothstep( 0.15, 0.8, thick ) * 0.85 );\n"
		"  c += bright * 0.35 * through * smoothstep( 0.92, 0.70, e ) * smoothstep( 0.45, 0.72, e );\n"   // a ring of it inside the rim
		"  c *= 0.80 + 0.28 * saturate( dot( n, L ) );\n"
		// Bubbles, each drifting up and starting again.
		"  float4 k = frac( t * float4( 0.045, 0.06, 0.037, 0.052 ) + s * float4( 0.31, 0.57, 0.83, 0.17 ) + float4( 0, 0.3, 0.6, 0.85 ) );\n"
		"  float4 by = lerp( -0.72, 0.72, k ), fade = smoothstep( 0.0, 0.15, k ) * smoothstep( 1.0, 0.85, k );\n"
		"  float4 bx = float4( 0.42, -0.30, 0.10, -0.52 ) + 0.03 * sin( t * 1.3 + float4( 0, 2, 4, 1 ) );\n"
		"  float b = Bubble( p, float2( bx.x, by.x ), 0.060 ) * fade.x + Bubble( p, float2( bx.y, by.y ), 0.042 ) * fade.y\n"
		"          + Bubble( p, float2( bx.z, by.z ), 0.034 ) * fade.z + Bubble( p, float2( bx.w, by.w ), 0.050 ) * fade.w;\n"
		"  c += bright * b * 0.55 * thick;\n"
		"  c = lerp( c, float3( 1.0, 0.90, 0.62 ), B.y * 0.38 );\n"
		"  c *= 1.0 + 0.30 * A.z;\n"
		// The shine: a window, its small echo, and the rim catching the room.
		"  float sp = pow( saturate( dot( r, L ) ), 26.0 );\n"
		"  float shine = smoothstep( 0.25, 0.75, sp ) * 0.85 + 0.25 * pow( saturate( dot( r, L ) ), 5.0 )\n"
		"              + 0.55 * pow( saturate( dot( r, L2 ) ), 60.0 );\n"
		"  float rim = pow( 1.0 - facing, 3.0 ) * 0.35;\n"
		"  float3 add = float3( 1.0, 0.95, 0.80 ) * shine * ( 0.8 + 0.3 * A.z ) + float3( 1.0, 0.70, 0.25 ) * rim\n"
		"             + c * 0.20 * thick;\n"
		// Clearest where it is flat, so that the gun in it can be seen.
		"  float alpha = lerp( 0.94, 0.42, smoothstep( 0.35, 0.95, thick ) ) + 0.10 * A.z;\n"
		"  float grey = dot( c, float3( 0.3, 0.55, 0.15 ) );\n"
		"  c = lerp( grey.xxx * 0.62, c, A.w ); add = lerp( dot( add, 0.18 ).xxx, add, A.w );\n"
		"  alpha *= lerp( 0.6, 1.0, A.w );\n"
		"  return float4( ( c * alpha + add ) * mask * B.x, alpha * mask * B.x );\n"
		"}\n";

	IDirect3DDevice9* m_device = nullptr;
	IDirect3DVertexShader9* m_vs = nullptr;
	IDirect3DPixelShader9* m_ps = nullptr;
	bool m_ok = false;
};

} // namespace sinvr
