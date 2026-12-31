#pragma once
//-----------------------------------------------------------------------------
// Draw distance -- props that fade out while you can still see them.
//
// The game's own far plane is out past 28000 units; what fades is single props.
// The maps give many of them a fade distance of their own, some as near as 600
// units (se1_docks02: 377 of 915 static props, and 43 loose ones). Two places
// in the game turn distance into a fade, and both first multiply the distance
// by a factor for the field of view, so both take ours as well:
//
//   static props   engine.dll, StaticPropMgrClient004 slot 5: the view origin and
//                  the factor, once a view. A negative factor is the engine's own
//                  "never fade".
//   other models   client.dll, the entity fade: its one call for the factor.
//
// The factor function has other callers (glows are SIZED by it), so it is left
// alone and only that one call is redirected.
//-----------------------------------------------------------------------------

#include <windows.h>
#include <string.h>

#include "../hooks/vtable_hook.h"
#include "../sdk/source_interfaces.h"
#include "../../common/log.h"

namespace sinvr {

// draw_distance: times the maps' own fade distances. 0: never fade.
inline float g_drawDistance = 1.5f;

using PropViewFn = void( __fastcall* )( void*, void*, const Vector*, float );
using FovFactorFn = float( __fastcall* )( void*, void* );
inline PropViewFn g_originalPropView = nullptr;
inline FovFactorFn g_originalFovFactor = nullptr;

inline void __fastcall Detour_PropView( void* self, void* edx, const Vector* origin, float factor )
{
	const float k = g_drawDistance;
	if ( factor > 0.0f )
		factor = k <= 0.0f ? -1.0f : factor / k;
	g_originalPropView( self, edx, origin, factor );
}

inline float __fastcall Detour_FadeFactor( void* player, void* edx )
{
	const float f = g_originalFovFactor( player, edx ), k = g_drawDistance;
	return k <= 0.0f ? 0.0f : f / k;
}

class DrawDistanceHooks
{
public:
	// Once, after engine.dll and client.dll are in.
	void Install()
	{
		if ( m_tried )
			return;
		m_tried = true;
		m_props = HookProps();
		m_models = HookModels();
		Log( "draw distance: static props %s, other models %s | %.1f times the maps' own (0: no limit)",
			 m_props ? "yes" : "NOT FOUND", m_models ? "yes" : "NOT FOUND", g_drawDistance );
	}

private:
	bool HookProps()
	{
		constexpr int kSlot = 5;
		// mov eax,[esp+4]; mov edx,[eax]; mov [ecx+5Ch],edx
		static const unsigned char kStart[] = { 0x8B, 0x44, 0x24, 0x04, 0x8B, 0x10, 0x89, 0x51, 0x5C };
		void* mgr = GetInterface( "engine.dll", "StaticPropMgrClient004" );
		if ( !mgr )
			return false;
		__try
		{
			void* fn = VTableOf( mgr )[kSlot];
			if ( memcmp( fn, kStart, sizeof( kStart ) ) != 0 )
				return false;
			g_originalPropView = (PropViewFn)fn;
		}
		__except ( EXCEPTION_EXECUTE_HANDLER )
		{
			return false;
		}
		return m_hook.Install( mgr, kSlot, (void*)&Detour_PropView ) != nullptr;
	}

	bool HookModels()
	{
		// je; call factor; dist2 *= factor * factor; compare with the near distance
		static const unsigned char kCall[] = { 0x74, 0x11, 0xE8 };
		static const unsigned char kAfter[] = { 0xD9, 0xC0, 0xD8, 0xC9, 0xD8, 0x0C, 0x24, 0xD9, 0x1C,
												0x24, 0xDD, 0xD8, 0xD9, 0x04, 0x24, 0xD8, 0x5C, 0x24,
												0x08 };
		unsigned char* base = (unsigned char*)GetModuleHandleA( "client.dll" );
		if ( !base )
			return false;
		__try
		{
			const IMAGE_NT_HEADERS* nt =
				(const IMAGE_NT_HEADERS*)( base + ( (const IMAGE_DOS_HEADER*)base )->e_lfanew );
			unsigned char* p = base + nt->OptionalHeader.BaseOfCode;
			unsigned char* end = p + nt->OptionalHeader.SizeOfCode - 32;
			unsigned char* found = nullptr;
			for ( ; p < end; ++p )
				if ( p[0] == kCall[0] && memcmp( p, kCall, 3 ) == 0 &&
					 memcmp( p + 7, kAfter, sizeof( kAfter ) ) == 0 )
				{
					if ( found )
						return false;
					found = p;
				}
			if ( !found )
				return false;
			int rel;
			memcpy( &rel, found + 3, 4 );
			g_originalFovFactor = (FovFactorFn)( found + 7 + rel );
			rel = (int)( (unsigned char*)&Detour_FadeFactor - ( found + 7 ) );
			DWORD old = 0;
			if ( !VirtualProtect( found + 3, 4, PAGE_EXECUTE_READWRITE, &old ) )
				return false;
			memcpy( found + 3, &rel, 4 );
			VirtualProtect( found + 3, 4, old, &old );
			FlushInstructionCache( GetCurrentProcess(), found, 8 );
			return true;
		}
		__except ( EXCEPTION_EXECUTE_HANDLER )
		{
			return false;
		}
	}

	bool m_tried = false, m_props = false, m_models = false;
	VTableHook m_hook;
};

inline DrawDistanceHooks& DrawDistance()
{
	static DrawDistanceHooks d;
	return d;
}

} // namespace sinvr
