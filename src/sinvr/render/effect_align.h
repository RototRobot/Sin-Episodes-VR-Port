// Muzzle flash and tracers, put back on the gun.
//
// ---- THE FLASH ----------------------------------------------------------------
//
// viewmodel_fov_match makes FormatViewModelAttachment the identity, but only
// while ApplyEyeToViewSetup's values are in the view setup: during the eye
// passes. That function also runs when the viewmodel's attachments are computed,
// and the flash's emitter reads its attachment in the frame's simulation step --
// after the engine has reset the view (world fov, viewmodel 54) and before our
// passes. There it multiplied the muzzle's distance from the eye axis by 2 or
// more. So the two fovs are matched as soon as the engine has written them:
// CViewRender::OnRenderStart (slot 3), which does nothing but SetUpView.
//
// ---- THE TRACERS ----------------------------------------------------------------
//
// client.dll's "Tracer" and "AR2Tracer" effects treat the local player's shots
// specially: no attachment, just
//
//     start = data.m_vStart + 4 * right(engine view angles), z - 0.5
//
// with m_vStart computed by the server beside the player's EYE. Fine on a
// monitor, a streak from nowhere in VR. The registrations are {name, function,
// next} records in client.dll's data, so the function pointers are swapped and
// m_vStart is replaced by the point the bullet left from, minus what the
// callback is about to add.
//
// All checked in SiN's client.dll: vtable 242A8CA4, callbacks 24134300 / 2422DBD0.
#pragma once

#include <windows.h>
#include <math.h>
#include <string.h>

#include "../../common/log.h"
#include "../hooks/vtable_hook.h"
#include "../sdk/source_interfaces.h"
#include "../sdk/view_render.h"
#include "../sdk/shot_probe.h"

namespace sinvr {

namespace effect_align {

// CEffectData, the part used here.
struct EffectData
{
	Vector origin;      // +0x00  where the shot ended
	Vector start;       // +0x0C
	Vector normal;      // +0x18
	QAngle angles;      // +0x24
	int flags;          // +0x30
	int entIndex;       // +0x34
};
static_assert( offsetof( EffectData, entIndex ) == 0x34, "CEffectData layout" );

using EffectFn = void( __cdecl* )( const EffectData& );
using RenderStartFn = void( __fastcall* )( void*, void* );

struct State
{
	EngineClient engine{ nullptr };
	VTableHook renderStartHook;
	RenderStartFn originalRenderStart = nullptr;
	EffectFn original[2] = { nullptr, nullptr };    // Tracer, AR2Tracer
	bool tried = false;
	bool matchFov = false;
	// What the engine had written, for the heartbeat.
	float engineFov = 0.0f, engineFovViewmodel = 0.0f;
	unsigned int tracersMoved = 0;
	float lastMove = 0.0f;
};
inline State& S()
{
	static State s;
	return s;
}

inline void __fastcall Detour_OnRenderStart( void* self, void* edx )
{
	State& s = S();
	s.originalRenderStart( self, edx );
	if ( !s.matchFov )
		return;
	CViewSetup& vs = *reinterpret_cast<CViewSetup*>( reinterpret_cast<BYTE*>( self ) + 0x0C );
	s.engineFov = vs.fov;
	s.engineFovViewmodel = vs.fovViewmodel;
	vs.fovViewmodel = vs.fov;
}

template <int kWhich>
void __cdecl Detour_Tracer( const EffectData& data )
{
	State& s = S();
	// WantsRewrite: the bullet itself is being moved to the muzzle. If it is
	// not, a tracer from the gun would show a path the bullet did not take.
	if ( !Shots().WantsRewrite() || !s.engine.Valid() || data.entIndex <= 0 ||
		 data.entIndex != s.engine.GetLocalPlayer() )
	{
		s.original[kWhich]( data );
		return;
	}

	QAngle view = { 0.0f, 0.0f, 0.0f };
	s.engine.GetViewAngles( view );
	// Source's AngleVectors, the right vector only.
	const float d2r = 0.0174532925f;
	const float sp = sinf( view.x * d2r );
	const float sy = sinf( view.y * d2r ), cy = cosf( view.y * d2r );
	const float sr = sinf( view.z * d2r ), cr = cosf( view.z * d2r );
	const Vector right = { -sr * sp * cy + cr * sy, -sr * sp * sy - cr * cy,
						   -sr * cosf( view.x * d2r ) };
	const Vector& m = Shots().Muzzle();

	EffectData& d = const_cast<EffectData&>( data );
	const Vector was = d.start;
	d.start.x = m.x - 4.0f * right.x;
	d.start.y = m.y - 4.0f * right.y;
	d.start.z = m.z - 4.0f * right.z + 0.5f;
	const float dx = d.start.x - was.x, dy = d.start.y - was.y, dz = d.start.z - was.z;
	s.lastMove = sqrtf( dx * dx + dy * dy + dz * dz );
	++s.tracersMoved;
	s.original[kWhich]( data );
	d.start = was;
}

// Swaps the callback in the registration record called `name`.
inline bool HookEffect( const char* name, EffectFn detour, EffectFn& original )
{
	BYTE* base = reinterpret_cast<BYTE*>( GetModuleHandleA( "client.dll" ) );
	if ( !base )
		return false;
	auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(
		base + reinterpret_cast<IMAGE_DOS_HEADER*>( base )->e_lfanew );
	const BYTE* end = base + nt->OptionalHeader.SizeOfImage;
	const BYTE* code = base + nt->OptionalHeader.BaseOfCode;
	const BYTE* codeEnd = code + nt->OptionalHeader.SizeOfCode;
	const size_t length = strlen( name ) + 1;

	__try
	{
		const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION( nt );
		for ( int i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec )
		{
			if ( !( sec->Characteristics & IMAGE_SCN_MEM_WRITE ) )
				continue;
			BYTE** p = reinterpret_cast<BYTE**>( base + sec->VirtualAddress );
			const size_t count = sec->Misc.VirtualSize / sizeof( void* );
			for ( size_t n = 0; n + 2 < count; ++n )
			{
				if ( p[n] < base || p[n] + length > end || p[n + 1] < code ||
					 p[n + 1] >= codeEnd || memcmp( p[n], name, length ) != 0 )
					continue;
				original = reinterpret_cast<EffectFn>( p[n + 1] );
				p[n + 1] = reinterpret_cast<BYTE*>( detour );
				Log( "effects: '%s' callback %p hooked -- your own tracers start at the gun",
					 name, (void*)original );
				return true;
			}
		}
	}
	__except ( EXCEPTION_EXECUTE_HANDLER )
	{
	}
	LogWarn( "effects: no '%s' registration in client.dll -- those tracers stay beside the eye",
			 name );
	return false;
}

// Once, on the render thread, when the client's view has been found.
inline void Install( const EngineClient& engine, CViewSetup* viewSetup, bool matchFov )
{
	State& s = S();
	if ( s.tried || !viewSetup )
		return;
	s.tried = true;
	s.engine = engine;

	void* viewRender = reinterpret_cast<BYTE*>( viewSetup ) - 0x0C;
	// Not swapped in blind: the detour can run as soon as the slot is written.
	s.originalRenderStart = reinterpret_cast<RenderStartFn>(
		( *reinterpret_cast<void***>( viewRender ) )[viewrender_slot::kOnRenderStart] );
	s.matchFov = matchFov;
	if ( !s.renderStartHook.Install( viewRender, viewrender_slot::kOnRenderStart,
									 reinterpret_cast<void*>( &Detour_OnRenderStart ) ) )
		LogWarn( "effects: could not hook OnRenderStart -- the muzzle flash may sit off the gun" );
	else
		Log( "effects: hooked CViewRender::OnRenderStart (slot %d, original=%p), viewmodel fov "
			 "matching %s", viewrender_slot::kOnRenderStart, (void*)s.originalRenderStart,
			 matchFov ? "on" : "off" );

	HookEffect( "Tracer", &Detour_Tracer<0>, s.original[0] );
	HookEffect( "AR2Tracer", &Detour_Tracer<1>, s.original[1] );
}

inline void LogState()
{
	const State& s = S();
	const float vm = tanf( s.engineFovViewmodel * 0.00872665f );
	Log( "effects: engine's own fovs %.1f / viewmodel %.1f -> it would have thrown the flash "
		 "%.2fx as far from the eye axis; matching %s | %u tracer(s) moved to the gun, last by "
		 "%.1f units",
		 s.engineFov, s.engineFovViewmodel,
		 vm > 0.0001f ? tanf( s.engineFov * 0.00872665f ) / vm : 0.0f, s.matchFov ? "on" : "off",
		 s.tracersMoved, s.lastMove );
}

} // namespace effect_align
} // namespace sinvr
