// Manual reloading -- the player's design (2026-12-20):
//
//   1. a button drops the magazine out of the gun,
//   2. the off hand grips at the hip to take a fresh one,
//   3. bringing it to the gun seats it, and the gun is ready.
//
// There is no rack step: the flat game has none. The magnum's slide locks back
// when the magazine drops and snaps forward when the new one seats, as its own
// reload does; the rifle and scattergun have nothing that moves.
//
// ---- WHO REFILLS THE AMMO ----------------------------------------------------
//
// The GAME does. Pressing the button sends "+reload" exactly as the stock button
// would; the reload animation is already suppressed (viewmodel_anim.h) and the
// weapon's own reload state machine runs to completion underneath it, so the
// clip and reserve counts change the game's way -- nothing here writes ammo.
//
// Whether the game actually started a reload is read back from the viewmodel:
// a reload sequence starting within a short window means it did. If none
// starts (clip already full, or no spare ammo) the magazine stays in and
// nothing else happens -- so this never needs to read ammo counts. The game can
// also start a reload by itself (firing on an empty clip); that is treated the
// same as the button: the magazine drops out and waits for the player.
//
// From the drop until the magazine seats, +attack is held off and the reload button
// stays ours, so the gun is "empty" in the player's hands even though the game
// may finish its reload timer sooner.
//
// ---- WHERE THINGS ARE ----------------------------------------------------------
//
// The hip pouch is a ZoneBox in the head-relative frame every body zone uses
// (zone_box.h), on the OFF hand's side. The magazine well is the gun's own
// magazine bone (Magazine / Clip), read from the gun as drawn, and the
// off hand's position is the middle of Blade's off palm -- so this needs the
// body in hands mode (body_proof = 2). Without it the button is left alone.
//
// Step A: the loop, the zones, haptics, hiding the magazine part and moving
// the handle. Step B (the magazine drawn in the off hand) and C (a pose-tool
// item for holding it) come later.
#pragma once

#include <windows.h>
#include <math.h>
#include "../sdk/source_interfaces.h"
#include "../vr/vr_backend.h"
#include "zone_box.h"
#include "../../common/log.h"

namespace sinvr {

struct ManualReloadSettings
{
	bool enabled = false;          // manual_reload
	// The pouch: head-relative, lateral measured TO THE OFF-HAND SIDE (it is
	// flipped for the side the off hand is on, so one set of numbers works
	// for both handednesses).
	ZoneBox pouch = { 0.0f, 8.0f, -24.0f, 22.0f, 16.0f, 24.0f };
	// Seating measures the MAGAZINE as drawn in the off hand against the well,
	// so how the hand holds it does not matter; without a mag_ pose it falls
	// back to the off palm against the well.
	float seatRadius = 4.0f;       // held magazine to the magazine well, units
	// Pulling the seated magazine measures the off palm against where the palm
	// sits when it holds that magazine (the pose tool's mag_<gun> item placed
	// on the magazine in the gun); without one, against the well.
	float inspectRadius = 5.0f;
	float slideLock = 2.0f;        // how far the magnum's slide locks back
	float requestWindow = 0.6f;    // seconds to see the game start a reload
};

// What the body knows this frame, all in world space.
struct ManualReloadGeometry
{
	bool valid = false;            // a gun with a magazine bone, body posed
	float palm[3] = {};            // middle of the off palm
	float well[3] = {};            // the magazine bone
	bool heldValid = false;        // the magazine drawn in the off hand
	float held[3] = {};            // its magazine bone, world
	bool pullValid = false;        // a mag_ pose for this gun
	float pull[3] = {};            // the off palm holding the SEATED magazine
};

class ManualReload
{
public:
	enum State { kReady, kRequested, kMagOut, kHolding, kInspect };

	void SetSettings( const ManualReloadSettings& s ) { m_settings = s; }
	const ManualReloadSettings& Settings() const { return m_settings; }

	// True when this owns the reload button and may hold off the trigger.
	bool Active() const { return m_settings.enabled && m_geomValid; }
	bool BlockAttack() const { return Active() && m_state != kReady; }
	bool BlockReloadButton() const { return Active(); }
	bool Idle() const { return m_state == kReady; }
	bool MagHidden() const
	{
		return m_state == kMagOut || m_state == kHolding || m_state == kInspect;
	}
	bool Holding() const { return m_state == kHolding || m_state == kInspect; }
	// The magazine pulled out of the gun to look at, not a reload: it goes
	// straight back in when the grip lets go.
	bool Inspecting() const { return m_state == kInspect; }
	bool HoldingFresh() const { return m_state == kHolding; }
	// The off hand may pull the magazine (not while it holds the foregrip or a
	// grenade).
	void SetInspectAllowed( bool on ) { m_inspectAllowed = on; }
	// The off hand is inside the pouch this frame (its grip there is a
	// magazine, never a +use).
	bool OffHandAtPouch() const { return m_offAtPouch; }
	// How far the magnum's slide is back: locked back while the magazine is
	// out, then forward over a tenth of a second when the new one seats.
	float SlideBack() const
	{
		if ( m_state == kInspect )
			return 0.0f;
		if ( MagHidden() )
			return m_settings.slideLock;
		const DWORD dt = GetTickCount() - m_springMs;
		if ( m_springMs && dt < 100 )
			return m_springFrom * ( 1.0f - (float)dt / 100.0f );
		return 0.0f;
	}
	State GetState() const { return m_state; }

	static const char* StateName( State s )
	{
		switch ( s )
		{
			case kReady: return "ready";
			case kRequested: return "asked the game to reload";
			case kMagOut: return "magazine out -- reach to the hip";
			case kHolding: return "holding a magazine -- bring it to the gun";
			case kInspect: return "magazine pulled out to look at";
		}
		return "?";
	}

	// Once per frame, BEFORE GameInput::Apply so the blocks are this frame's.
	//   gunKey            the held model ("v_magnum"), or nullptr unarmed
	//   reloadAnimStarted the game started a reload sequence this frame
	void Update( const EngineClient& engine, IVRBackend& vr, const char* gunKey,
				 bool reloadAnimStarted, const ManualReloadGeometry& g )
	{
		const DWORD now = GetTickCount();
		ReleaseIfDue( engine, now );
		m_geomValid = g.valid;
		m_geomHeld = g.heldValid;

		// A different gun (or none): whatever was in progress is over. The game
		// cancels its own reload on a switch too.
		if ( !SameKey( gunKey ) )
		{
			if ( m_state != kReady )
				Log( "manual reload: weapon changed during \"%s\" -- reset", StateName( m_state ) );
			SetState( kReady );
			CopyKey( gunKey );
		}
		if ( !m_settings.enabled || !g.valid )
		{
			if ( m_state != kReady )
				SetState( kReady );
			m_buttonWas = vr.Input().reload;
			return;
		}

		const VRInputState& in = vr.Input();
		{
			const ControllerPose& off = vr.OffHand();
			const HmdPose& head = vr.Hmd();
			m_offAtPouch = false;
			if ( off.valid && head.valid )
			{
				float fwd, lat, up;
				ToBodyFrame( off.position, head.position, head.angles.y, fwd, lat, up );
				const float side = vr.IsLeftHanded() ? 1.0f : -1.0f;
				m_offAtPouch = m_settings.pouch.Contains( fwd, lat * side, up );
			}
		}
		const bool pressed = in.reload && !m_buttonWas;
		m_buttonWas = in.reload;
		const bool gripPressed = in.offHandGripPressed;
		const int weaponHand = vr.IsLeftHanded() ? kHandLeft : kHandRight;
		const int offHand = ( weaponHand == kHandLeft ) ? kHandRight : kHandLeft;

		switch ( m_state )
		{
			case kReady:
				if ( reloadAnimStarted && m_requestedAt &&
					 (DWORD)( now - m_requestedAt ) < kGameReloadGraceMs )
				{
					// Still the game's own reload from our request: a quick seat
					// beats the game's timer, and a later sequence of that reload
					// is not an empty-clip reload. Nothing empties a fresh clip
					// this fast. (The latch already skips reload -> reload steps;
					// this covers a reload that passes through idle on the way.)
					++m_graceIgnored;
					Log( "manual reload: a reload sequence %.2f s after the request -- the "
						 "game's own reload still running, magazine stays in",
						 (float)( now - m_requestedAt ) / 1000.0f );
				}
				else if ( reloadAnimStarted )
				{
					Log( "manual reload: the game started a reload by itself (empty clip) -- "
						 "magazine out" );
					DropMag( vr, weaponHand );
				}
				else if ( gripPressed && m_inspectAllowed && g.valid &&
						  Dist( g.palm, g.pullValid ? g.pull : g.well ) <=
							  m_settings.inspectRadius )
				{
					vr.Vibrate( offHand, 0.03f, 120.0f, 0.4f );
					++m_inspects;
					SetState( kInspect );
				}
				else if ( pressed )
				{
					engine.ClientCmd( "+reload\n" );
					m_reloadHeldUntil = now + 120;
					m_requestedAt = now;
					SetState( kRequested );
				}
				break;

			case kInspect:
				if ( !in.offHandGrip || !g.valid )
				{
					vr.Vibrate( offHand, 0.03f, 180.0f, 0.5f );
					SetState( kReady );
				}
				break;

			case kRequested:
				if ( reloadAnimStarted )
					DropMag( vr, weaponHand );
				else if ( (DWORD)( now - m_requestedAt ) >
						  (DWORD)( m_settings.requestWindow * 1000.0f ) )
				{
					++m_refused;
					Log( "manual reload: the game did not start a reload (clip full, or no spare "
						 "ammo) -- magazine stays in" );
					vr.Vibrate( weaponHand, 0.02f, 80.0f, 0.15f );
					SetState( kReady );
				}
				break;

			case kMagOut:
			{
				if ( !gripPressed )
					break;
				const ControllerPose& off = vr.OffHand();
				const HmdPose& head = vr.Hmd();
				if ( !off.valid || !head.valid )
					break;
				float fwd, lat, up;
				ToBodyFrame( off.position, head.position, head.angles.y, fwd, lat, up );
				// lateral is + to the right; the pouch is on the off hand's side.
				const float side = ( offHand == kHandRight ) ? 1.0f : -1.0f;
				if ( m_settings.pouch.Contains( fwd, lat * side, up ) )
				{
					vr.Vibrate( offHand, 0.03f, 120.0f, 0.4f );
					m_closest = 1.0e9f;
					m_tookAt = now;
					SetState( kHolding );
				}
				else
				{
					++m_pouchMisses;
					m_lastMiss[0] = fwd;
					m_lastMiss[1] = lat * side;
					m_lastMiss[2] = up;
				}
				break;
			}

			case kHolding:
			{
				// Sticky: once taken the magazine stays in the hand until it is
				// seated -- the first test showed every grab let go within half a
				// second, because a grip is a button press on most controllers.
				const float d = Dist( g.heldValid ? g.held : g.palm, g.well );
				if ( d < m_closest )
					m_closest = d;
				if ( d <= m_settings.seatRadius )
				{
					Log( "manual reload: seated (%s %.1fu from the well, radius %.1f) %.2f s "
						 "after taking it",
						 g.heldValid ? "magazine" : "palm", d, m_settings.seatRadius,
						 (float)( now - m_tookAt ) / 1000.0f );
					vr.Vibrate( offHand, 0.05f, 180.0f, 0.8f );
					vr.Vibrate( weaponHand, 0.05f, 180.0f, 0.6f );
					++m_completed;
					m_springFrom = m_settings.slideLock;
					m_springMs = GetTickCount();
					SetState( kReady );
				}
				break;
			}

		}
	}

	void Release( const EngineClient& engine )
	{
		if ( m_reloadHeldUntil )
		{
			engine.ClientCmd( "-reload\n" );
			m_reloadHeldUntil = 0;
		}
	}

	void LogState() const
	{
		Log( "manual reload: %s | %s | %u done, %u refused by the game, %u pouch miss(es)%s",
			 m_settings.enabled ? "ON" : "off (manual_reload = 0)",
			 !m_settings.enabled ? "-"
			 : m_geomValid      ? StateName( m_state )
								: "inactive -- needs body_proof = 2 and a gun with a magazine part",
			 m_completed, m_refused, m_pouchMisses,
			 m_pouchMisses ? "" : "" );
		if ( m_pouchMisses )
			Log( "manual reload: last pouch miss at fwd %.1f, side %.1f, up %.1f (pouch centre "
				 "%.1f, %.1f, %.1f, size %.0f x %.0f x %.0f)",
				 m_lastMiss[0], m_lastMiss[1], m_lastMiss[2], m_settings.pouch.forward,
				 m_settings.pouch.lateral, m_settings.pouch.up, m_settings.pouch.sizeForward,
				 m_settings.pouch.sizeLateral, m_settings.pouch.sizeUp );
		if ( m_state == kHolding && m_closest < 1.0e8f )
			Log( "manual reload: holding -- closest the %s has come to the well is %.1fu "
				 "(seats at %.1f)", m_geomHeld ? "magazine" : "palm", m_closest,
				 m_settings.seatRadius );
		if ( m_graceIgnored )
			Log( "manual reload: %u later sequence(s) of the game's own reload ignored -- "
				 "each would have dropped the magazine again", m_graceIgnored );
	}

private:
	void DropMag( IVRBackend& vr, int weaponHand )
	{
		vr.Vibrate( weaponHand, 0.03f, 90.0f, 0.4f );
		SetState( kMagOut );
	}
	void SetState( State s )
	{
		if ( s != m_state )
			Log( "manual reload: %s -> %s", StateName( m_state ), StateName( s ) );
		m_state = s;
	}
	void ReleaseIfDue( const EngineClient& engine, DWORD now )
	{
		if ( m_reloadHeldUntil && (int)( now - m_reloadHeldUntil ) >= 0 )
		{
			engine.ClientCmd( "-reload\n" );
			m_reloadHeldUntil = 0;
		}
	}
	static float Dist( const float* a, const float* b )
	{
		const float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
		return sqrtf( dx * dx + dy * dy + dz * dz );
	}
	bool SameKey( const char* k ) const
	{
		if ( !k )
			return m_key[0] == 0;
		return strcmp( k, m_key ) == 0;
	}
	void CopyKey( const char* k )
	{
		if ( k )
			strncpy_s( m_key, k, _TRUNCATE );
		else
			m_key[0] = 0;
	}

	ManualReloadSettings m_settings;
	State m_state = kReady;
	bool m_geomValid = false;
	bool m_geomHeld = false;
	static constexpr DWORD kGameReloadGraceMs = 3000;
	unsigned int m_graceIgnored = 0;
	float m_closest = 1.0e9f;
	DWORD m_tookAt = 0;
	bool m_offAtPouch = false;
	bool m_buttonWas = false;
	bool m_inspectAllowed = true;
	unsigned int m_inspects = 0;
	DWORD m_requestedAt = 0;
	DWORD m_reloadHeldUntil = 0;
	float m_springFrom = 0.0f;
	DWORD m_springMs = 0;
	char m_key[32] = "";
	unsigned int m_completed = 0;
	unsigned int m_refused = 0;
	unsigned int m_pouchMisses = 0;
	float m_lastMiss[3] = {};
};

} // namespace sinvr
