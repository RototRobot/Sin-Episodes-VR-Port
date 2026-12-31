// Use and carrying, from the OFF hand.
//
// The game resolves both from one stored angle on the server's player, the
// engine's aim. With aim_source = controller that is the GUN, so a carried
// antigen canister followed the gun hand, and Use had to be sent along the gaze
// (use_aim_head) -- while the button for both is the off hand's grip. Reported
// 2026-12-23 at the first health station in se1_docks01, which starts EMPTY and
// wants the canister lying beside it.
//
// Three calls are lent the off hand's direction, and only for their duration:
//
//   CHL2_Player::FindUseEntity   what is being used. Asked with the off hand
//                                first; if nothing usable is there, asked again
//                                with the aim as it was (the gaze).
//   CHL2_Player::PickupObject    the reach check when something is grabbed.
//   CPlayerHand::Simulate        every physics step while something is carried:
//                                it is held at eye + direction * distance.
//
// With grab_in_hand (the default) hand_grab.h takes over what can be carried: it
// decides what is picked up, and holds it in the hand. These three stay as the way
// to everything else, and to carrying when that is off.
//
// Nothing else sees the change: shots, movement and the camera keep their aim.
//
// Read from this game's server.dll (2026-12-23). Every offset is checked against
// the code it came from before anything is hooked; on a mismatch the feature
// stays off and Use follows the gaze as before.
#pragma once

#include <windows.h>
#include <math.h>
#include <string.h>
#include "source_interfaces.h"
#include "hand_grab.h"
#include "../hooks/vtable_hook.h"
#include "../../common/log.h"

namespace sinvr {

class OffHandUse
{
public:
	void SetEnabled( bool on ) { m_enabled = on; }

	// Each frame: the palm, the way the hand points, and the point it is
	// pointing at (or touching), all world space.
	void SetHand( const Vector& palm, const Vector& dir, const Vector& target )
	{
		m_palm = palm;
		m_dir = dir;
		m_target = target;
		m_handMs = GetTickCount();
		m_haveHand = true;
	}
	void ClearHand()
	{
		m_haveHand = false;
		Grab().ClearHand();
	}
	// Each frame: where the head looks, in the world. Lent like the hand's, for
	// what the hand does not find.
	void SetGaze( const QAngle& gaze )
	{
		m_gaze = gaze;
		m_haveGaze = true;
	}
	// Use needs nothing from the engine's aim, so the gun may keep it. When not
	// (a pad, a vehicle, a refusal), use_aim_head turns the whole aim instead.
	bool OwnsUse() const { return s_find && m_haveGaze && HandLive(); }

	// From ProcessMovement, with the server's player. Cheap once installed.
	void OnTick( void* player )
	{
		if ( !m_enabled || m_refused || !player )
			return;
		__try
		{
			void** vt = *reinterpret_cast<void***>( player );
			if ( vt[kSlotFindUse] != (void*)&Detour_FindUse && !InstallPlayer( player, vt ) )
				return;
			unsigned char* hand = *At<unsigned char*>( player, kPlayerHand );
			if ( !hand || *At<void*>( hand, kHandPlayer ) != player )
				return;
			void** hvt = *At<void**>( hand, kHandMotion );
			if ( hvt[0] != (void*)&Detour_Simulate )
				InstallHand( hand, hvt );
			Grab().ServerTick( player, hand );
		}
		__except ( EXCEPTION_EXECUTE_HANDLER )
		{
			Refuse( "faulted reading the player" );
		}
	}

	void LogState() const
	{
		Log( "off-hand use: %s | found something %u tick(s) by the off hand, %u by the gaze instead | "
			 "%u grab(s) | carried %u step(s) from the off hand",
			 !m_enabled ? "off (use_from_hand = 0)"
						: m_refused ? "REFUSED, Use follows the gaze"
									: ( s_find ? ( s_simulate ? "on" : "on, nothing carried yet" )
											   : "waiting for a level" ),
			 m_byHand, m_byGaze, m_grabs, m_carrySteps );
		Grab().LogState();
	}

private:
	enum
	{
		kSlotEyePosition = 0x1C4 / 4,
		kSlotEyeAngles = 0x1C8 / 4,
		kSlotFindUse = 0x4FC / 4,
		kSlotPickup = 0x508 / 4,
		kPlayerEye = 0x1354,       // where EyePosition() reads
		kPlayerAngles = 0x1360,    // where EyeAngles() points
		kPlayerHand = 0x1508,      // CPlayerHand*
		kHandMotion = 0x394,       // CPlayerHand's IMotionEvent
		kHandDistance = 0x3A0,     // eye to the carried object
		kHandPlayer = 0x3AC,
	};

	using FindUseFn = bool( __fastcall* )( void*, void*, void**, Vector* );
	using PickupFn = int( __fastcall* )( void*, void*, void*, void* );
	using SimulateFn = int( __fastcall* )( void*, void*, void*, void*, float, void*, void* );
	static inline FindUseFn s_find = nullptr;
	static inline PickupFn s_pickup = nullptr;
	static inline SimulateFn s_simulate = nullptr;

	template <class T> static T* At( void* p, int off )
	{
		return reinterpret_cast<T*>( reinterpret_cast<unsigned char*>( p ) + off );
	}
	static bool Is( const void* fn, const char* bytes, int n )
	{
		return fn && !IsBadReadPtr( fn, n ) && memcmp( fn, bytes, n ) == 0;
	}

	void Refuse( const char* why )
	{
		m_refused = true;
		LogWarn( "off-hand use: %s -- OFF, Use follows the gaze", why );
	}

	bool InstallPlayer( void* player, void** vt )
	{
		if ( !Is( vt[kSlotEyeAngles], "\x8D\x81\x60\x13\x00\x00\xC3", 7 ) ||
			 !Is( vt[kSlotEyePosition], "\x8B\x44\x24\x04\x81\xC1\x54\x13\x00\x00", 10 ) ||
			 !Is( vt[kSlotFindUse], "\x81\xEC\x0C\x09\x00\x00\x53\x55\x56\x57", 10 ) ||
			 !Is( vt[kSlotPickup], "\x83\xEC\x08\xA1", 4 ) )
		{
			Refuse( "this server.dll's player is not the one this was written for" );
			return false;
		}
		Grab().Bind( vt );      // its own checks: without it, carrying is as below
		// The originals before the detours can be reached.
		s_find = reinterpret_cast<FindUseFn>( vt[kSlotFindUse] );
		s_pickup = reinterpret_cast<PickupFn>( vt[kSlotPickup] );
		if ( !m_findHook.Install( player, kSlotFindUse, (void*)&Detour_FindUse ) ||
			 !m_pickupHook.Install( player, kSlotPickup, (void*)&Detour_Pickup ) )
		{
			Refuse( "could not hook the player" );
			return false;
		}
		Log( "off-hand use: hooked -- Use looks where the off hand points, then along the gaze" );
		return true;
	}

	void InstallHand( unsigned char* hand, void** hvt )
	{
		if ( !Is( hvt[0], "\x83\xEC\x30\x53\x55\x56\x8B\xF1\x8B\x46\x1C", 11 ) )
		{
			Refuse( "this server.dll's carry code is not the one this was written for" );
			return;
		}
		s_simulate = reinterpret_cast<SimulateFn>( hvt[0] );
		if ( !m_handHook.Install( hand + kHandMotion, 0, (void*)&Detour_Simulate ) )
			Refuse( "could not hook the carry code" );
	}

	bool HandLive() const
	{
		return m_enabled && !m_refused && m_haveHand &&
			   (DWORD)( GetTickCount() - m_handMs ) < 250;
	}

	static bool AnglesTo( const Vector& from, const Vector& to, QAngle& out )
	{
		const float x = to.x - from.x, y = to.y - from.y, z = to.z - from.z;
		const float flat = sqrtf( x * x + y * y );
		if ( flat < 0.01f && fabsf( z ) < 0.01f )
			return false;
		out.x = atan2f( -z, flat ) * 57.2957795f;
		out.y = atan2f( y, x ) * 57.2957795f;
		out.z = 0.0f;
		return true;
	}

public:
	// Where a carried object goes: on the off hand's ray, `dist` from the eye --
	// the game's own distance, so its reach and obstruction rules still hold.
	// A palm already further out than that is simply the direction to the palm.
	static Vector CarryPoint( const Vector& eye, const Vector& palm, const Vector& dir, float dist )
	{
		const float vx = palm.x - eye.x, vy = palm.y - eye.y, vz = palm.z - eye.z;
		const float b = vx * dir.x + vy * dir.y + vz * dir.z;
		const float c = vx * vx + vy * vy + vz * vz - dist * dist;
		const float t = ( c < 0.0f ) ? -b + sqrtf( b * b - c ) : 0.0f;
		return Vector{ palm.x + dir.x * t, palm.y + dir.y * t, palm.z + dir.z * t };
	}

private:
	static bool __fastcall Detour_FindUse( void* player, void* edx, void** ent, Vector* pos );
	static int __fastcall Detour_Pickup( void* player, void* edx, void* ent, void* pos );
	static int __fastcall Detour_Simulate( void* motion, void* edx, void* controller, void* object,
										   float dt, void* linear, void* angular );

	bool m_enabled = false;
	bool m_refused = false;
	bool m_haveHand = false;
	bool m_lastByHand = false;
	bool m_haveGaze = false;
	QAngle m_gaze = { 0, 0, 0 };
	DWORD m_handMs = 0;
	Vector m_palm = { 0, 0, 0 }, m_dir = { 1, 0, 0 }, m_target = { 0, 0, 0 };
	unsigned int m_byHand = 0, m_byGaze = 0, m_grabs = 0, m_carrySteps = 0;
	VTableHook m_findHook, m_pickupHook, m_handHook;
};

inline OffHandUse& OffUse()
{
	static OffHandUse u;
	return u;
}

inline bool __fastcall OffHandUse::Detour_FindUse( void* player, void* edx, void** ent,
												   Vector* pos )
{
	OffHandUse& u = OffUse();
	QAngle hand;
	u.m_lastByHand = false;
	if ( u.HandLive() && AnglesTo( *At<Vector>( player, kPlayerEye ), u.m_target, hand ) )
	{
		QAngle& aim = *At<QAngle>( player, kPlayerAngles );
		const QAngle was = aim;
		aim = hand;
		const bool found = s_find( player, edx, ent, pos );
		aim = was;
		if ( found )
		{
			u.m_lastByHand = true;
			++u.m_byHand;
			if ( ent && pos )
				Grab().NoteUse( player, *ent, *pos );
			return true;
		}
	}
	QAngle& aim = *At<QAngle>( player, kPlayerAngles );
	const QAngle was = aim;
	if ( u.OwnsUse() )
		aim = u.m_gaze;
	const bool found = s_find( player, edx, ent, pos );
	aim = was;
	if ( found )
		++u.m_byGaze;
	return found;
}

inline int __fastcall OffHandUse::Detour_Pickup( void* player, void* edx, void* ent, void* pos )
{
	OffHandUse& u = OffUse();
	++u.m_grabs;
	QAngle lent = u.m_gaze;
	if ( Grab().Live() && ent && pos )
	{
		// Straight at it: the way there was checked when it was chosen.
		QAngle& aim = *At<QAngle>( player, kPlayerAngles );
		const QAngle was = aim;
		if ( AnglesTo( *At<Vector>( player, kPlayerEye ), *(const Vector*)pos, lent ) )
			aim = lent;
		const int r = s_pickup( player, edx, ent, pos );
		aim = was;
		if ( unsigned char* hand = *At<unsigned char*>( player, kPlayerHand ) )
			Grab().PickedUp( player, hand, ent );
		return r;
	}
	if ( u.m_lastByHand ? u.HandLive() &&
							  AnglesTo( *At<Vector>( player, kPlayerEye ), u.m_target, lent )
						: u.OwnsUse() )
	{
		QAngle& aim = *At<QAngle>( player, kPlayerAngles );
		const QAngle was = aim;
		aim = lent;
		const int r = s_pickup( player, edx, ent, pos );
		aim = was;
		return r;
	}
	return s_pickup( player, edx, ent, pos );
}

inline int __fastcall OffHandUse::Detour_Simulate( void* motion, void* edx, void* controller,
												   void* object, float dt, void* linear,
												   void* angular )
{
	OffHandUse& u = OffUse();
	unsigned char* hand = reinterpret_cast<unsigned char*>( motion ) - kHandMotion;
	void* player = *At<void*>( hand, kHandPlayer );
	if ( player && Grab().Holds( hand ) )
		return Grab().Step( player, hand, dt,
							[&] { return s_simulate( motion, edx, controller, object, dt, linear, angular ); } );
	const float dist = *At<float>( hand, kHandDistance );
	if ( player && u.HandLive() && dist > 1.0f && dist < 512.0f )
	{
		const Vector eye = *At<Vector>( player, kPlayerEye );
		QAngle a;
		if ( AnglesTo( eye, CarryPoint( eye, u.m_palm, u.m_dir, dist ), a ) )
		{
			QAngle& aim = *At<QAngle>( player, kPlayerAngles );
			const QAngle was = aim;
			aim = a;
			const int r = s_simulate( motion, edx, controller, object, dt, linear, angular );
			aim = was;
			++u.m_carrySteps;
			return r;
		}
	}
	return s_simulate( motion, edx, controller, object, dt, linear, angular );
}

} // namespace sinvr
